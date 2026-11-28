// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/format.hpp>
#include <irritator/modeling.hpp>

#include "utils.hpp"

#include <boost/ut.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <span>
#include <string>
#include <tuple>
#include <vector>

using namespace std::literals;
using namespace boost::ut;

template<typename Dynamics>
inline auto get_p(irt::simulation& sim, const Dynamics& d) noexcept
  -> irt::parameter&
{
    return sim.parameters[sim.get_id(d)];
}

/// The DEVS-DAMA supervisor of a M/M/1 queue: a generator of exponential
/// arrivals (the factor lambda is their mean period), a single server queue
/// (the factor mu is its rate) and the constant cost of the mode (the factor
/// cost). A simulation wrapper selects the scenario with the weighted sum of
/// the criteria of the queue (the number of clients) and of the cost.
struct supervisor_config {
    std::span<const irt::real> mu;
    std::span<const irt::real> cost;
    irt::u32                   mu_link   = 1u;
    irt::u32                   cost_link = 1u;
    irt::real                  lambda    = 0.4; //!< Injected as 1 / lambda.
    irt::real                  horizon   = 100;
    irt::criteria_type         criteria  = irt::criteria_type::max_last;
    irt::norm_type             norm      = irt::norm_type::min_max;
    irt::real                  w_queue   = 0.6;
    irt::real                  w_cost    = 0.4;
    irt::u32                   replications = 1u;
    irt::u64                   seed = irt::simulation_component::default_seed;
    bool initial_clients = false; //!< A factor n-b: clients at t = 0.
};

/// A sub-simulation: its scenario, its replication and what it observed.
struct supervisor_scenario {
    irt::real mu;
    irt::real cost;
    irt::real queue_criteria;
    irt::real cost_criteria;
    irt::u64  seed;
    irt::i64  arrivals;
    irt::i64  departures;
};

struct supervisor_result {
    irt::error_code                  error;
    irt::real                        selected_mu = 0;
    irt::i64                         messages    = 0;
    std::vector<supervisor_scenario> scenarios; //!< One by sub-simulation.

    /// The results of the wrapper by scenario: the means and standard
    /// deviations of the selections (queue, cost) and of the objective.
    std::vector<irt::embedded_simulation::scenario_result> results;
    std::size_t                                            best_scenario = 0;
    double                                                 decision_ms   = 0;
    double                                                 init_ms       = 0;
    irt::embedded_simulation::statistics                   stats;
};

/// The simulation component of the supervisor and the positions of the
/// factors lambda and mu in the ports of its wrapper.
struct supervisor_model {
    irt::component_id sim_compo  = irt::undefined<irt::component_id>();
    int               lambda_pos = -1;
    int               mu_pos     = -1;
    int               nb_pos     = -1; //!< -1 without initial clients.
};

/// Builds the M/M/1 model projected by the wrapper and its simulation
/// component in the directory @a dir_id.
static supervisor_model build_supervisor(irt::modeling&           mod,
                                         const irt::dir_path_id   dir_id,
                                         const supervisor_config& cfg) noexcept
{
    irt::file_path_id gen_file{ 0 };
    irt::file_path_id project_file{ 0 };
    irt::file_path_id sim_file{ 0 };

    mod.files.write([&](auto& fs) {
        gen_file     = fs.alloc_file(dir_id, "gen-compo.irt",
                                     irt::file_type::component_file);
        project_file = fs.alloc_file(dir_id, "project.pirt",
                                     irt::file_type::project_file);
    });

    // ---- LEVEL 1: arrivals Exp(1) * period -> queue Exp(1) / mu, and the
    // cost of the mode.
    const auto gen_compo = mod.ids.write([&](auto& ids) {
        auto  compo_id = ids.alloc_generic_component();
        auto& compo    = ids.components[compo_id];
        auto& gen      = ids.generic_components.get(compo.id.generic_id);

        compo.srcs.data.reserve(2);
        for (const auto* name : { "arrivals", "services" }) {
            auto& rnd    = compo.srcs.alloc_random_source(name);
            rnd.type     = irt::distribution_type::exponential;
            rnd.reals[0] = 1.0;
        }

        auto       src_it      = compo.srcs.data.begin();
        const auto arrival_src = *src_it;
        const auto service_src = *++src_it;

        auto& arrivals = gen.alloc(irt::dynamics_type::generator);
        auto& queue    = gen.alloc(irt::dynamics_type::single_server_queue);
        auto& cost     = gen.alloc(irt::dynamics_type::constant);

        arrivals.flags = irt::child_flags::configurable;
        queue.flags.set(irt::child_flags::configurable);
        queue.flags.set(irt::child_flags::observable);
        cost.flags.set(irt::child_flags::configurable);
        cost.flags.set(irt::child_flags::observable);

        const auto arrivals_id = gen.children.get_id(arrivals);
        const auto queue_id    = gen.children.get_id(queue);
        const auto cost_id     = gen.children.get_id(cost);

        gen.children_names[arrivals_id] = "lambda";
        gen.children_names[queue_id]    = "mu";
        gen.children_names[cost_id]     = "cost";

        gen.children_parameters[arrivals_id]
          .set_generator_ta(arrival_src)
          .set_generator_ta_scale(1.0);
        gen.children_parameters[queue_id]
          .set_single_server_queue_ta(service_src)
          .set_single_server_queue_rate(1.0);
        gen.children_parameters[cost_id].set_constant(0.0, 0.0);

        // The projections start from the n-b clients believed present.
        if (cfg.initial_clients) {
            auto& nb                  = gen.alloc(irt::dynamics_type::constant);
            nb.flags                  = irt::child_flags::configurable;
            const auto nb_id          = gen.children.get_id(nb);
            gen.children_names[nb_id] = "n-b";
            gen.children_parameters[nb_id].set_constant(0.0, 0.0);
            (void)gen.connect(nb, { .model = 0 }, queue,
                              { .model = irt::single_server_queue::x_batch });
        }

        // The outputs of the generator and of the queue are the internal
        // transitions of a sub-simulation.
        auto& arrival_count   = gen.alloc(irt::dynamics_type::counter);
        auto& departure_count = gen.alloc(irt::dynamics_type::counter);

        (void)gen.connect(arrivals, { .model = 0 }, queue, { .model = 0 });
        (void)gen.connect(arrivals, { .model = 0 }, arrival_count,
                          { .model = 0 });
        (void)gen.connect(queue, { .model = 0 }, departure_count,
                          { .model = 0 });

        ids.component_file_paths[compo_id].file = gen_file;
        mod.files.read([&](const auto& fs, auto) {
            expect(mod.save(ids, fs, compo_id).has_value());
        });
        return compo_id;
    });

    mod.ids.write([&](auto& ids) {
        mod.files.write([&](auto& fs) {
            irt::project pj;
            pj.project_file = project_file;
            pj.sim.limits.set_bound(0, cfg.horizon);
            expect(pj.set(ids, fs, gen_compo).has_value());
            expect(pj.save(fs, ids).has_value());
        });
    });

    expect(fatal(mod.fill_components().has_value()));

    // ---- LEVEL 2: the factors, their links and the objective. A file is
    // allocated when written: fill_components() loads all the files.
    sim_file = mod.files.write([&](auto& fs) {
        return fs.alloc_file(dir_id, "sim-compo.irt",
                             irt::file_type::component_file);
    });

    int lambda_pos = -1;
    int mu_pos     = -1;
    int nb_pos     = -1;

    const auto sim_compo = mod.ids.write([&](auto& ids) {
        auto  compo_id = ids.alloc_sim_component();
        auto& compo    = ids.components[compo_id];
        auto& sim      = ids.sim_components.get(compo.id.sim_id);

        mod.files.read([&](const auto& fs, auto) {
            auto exp_pj = irt::project::load(fs, ids, project_file);
            expect(fatal(exp_pj.has_value()));
            expect(fatal(sim.assign(std::move(*exp_pj)).has_value()));
        });

        expect(fatal(eq(sim.factors.size(), cfg.initial_clients ? 4u : 3u)));

        const auto set_fixed = [&](const irt::factor_id       fid,
                                   std::span<const irt::real> values,
                                   const irt::u32             link) {
            sim.factors.template get<irt::factor_type>(
              fid) = irt::factor_type::fixed;
            sim.factors.template get<irt::fixed_factor>(fid).values.assign(
              values.begin(), values.end());
            sim.factors.template get<irt::factor_link>(fid).group = link;
        };

        int pos = 0;
        for (const auto fid : sim.factors) {
            const auto name = sim.factors.template get<irt::name_str>(fid).sv();

            if (name == "mu") {
                mu_pos = pos;
                set_fixed(fid, cfg.mu, cfg.mu_link);
            } else if (name == "cost") {
                set_fixed(fid, cfg.cost, cfg.cost_link);
            } else if (name == "lambda") {
                lambda_pos = pos;
                sim.factors.template get<irt::factor_type>(
                  fid) = irt::factor_type::single;
                sim.factors.template get<irt::single_factor>(fid).value = 1.0;
            } else if (name == "n-b") {
                nb_pos = pos;
                sim.factors.template get<irt::factor_type>(
                  fid) = irt::factor_type::single;
                sim.factors.template get<irt::single_factor>(fid).value = 0.0;
            }
            ++pos;
        }

        expect(fatal(mu_pos >= 0 and lambda_pos >= 0));
        expect(fatal(eq(sim.selections.size(), 2u)));

        auto& obj                    = sim.objective;
        obj.method                   = irt::optimization_method::weighted_sum;
        obj.type                     = irt::optimization_type::minimize;
        obj.weighted_sum_params.norm = cfg.norm;
        obj.weighted_sum_params.weights.resize(2);
        obj.weighted_sum_params.types.resize(2);

        for (const auto sid : sim.selections) {
            const auto idx  = get_index(sid);
            const auto name = sim.selections.template get<irt::name_str>(sid);

            sim.selections.template get<irt::criteria_type>(sid) = cfg.criteria;
            obj.weighted_sum_params
              .types[idx] = irt::optimization_type::minimize;
            obj.weighted_sum_params.weights[idx] = name.sv() == "mu"
                                                     ? cfg.w_queue
                                                     : cfg.w_cost;
        }

        sim.replications                        = cfg.replications;
        sim.seed                                = cfg.seed;
        sim.file_id                             = project_file;
        ids.component_file_paths[compo_id].file = sim_file;

        mod.files.read([&](const auto& fs, auto) {
            expect(fatal(mod.save(ids, fs, compo_id).has_value()));
        });

        return compo_id;
    });

    expect(fatal(mod.fill_components().has_value()));

    return { sim_compo, lambda_pos, mu_pos, nb_pos };
}

static supervisor_result run_supervisor(const supervisor_config& cfg) noexcept
{
    supervisor_result result;

    const auto temp_path = irt::temp_path_with_unlink{ "supervisor"sv };
    expect(fatal(temp_path.success()));

    irt::modeling     mod;
    irt::dir_path_id  dir_id{ 0 };
    irt::file_path_id wrapper_file{ 0 };

    mod.files.write([&](auto& fs) {
        const auto reg_id                   = fs.alloc_registred("temp", 0);
        fs.registred_paths.get(reg_id).path = temp_path.c_str();

        dir_id                          = fs.alloc_dir(reg_id);
        fs.dir_paths.get(dir_id).parent = reg_id;
        fs.dir_paths.get(dir_id).path   = "test-supervisor";

        fs.create_directories(reg_id);
        fs.create_directories(dir_id);
    });

    [[maybe_unused]] const auto [sim_compo, lambda_pos, mu_pos,
                                 nb_pos] = build_supervisor(mod, dir_id, cfg);

    // ---- LEVEL 3: the wrapper, lambda injected as the mean period.
    wrapper_file = mod.files.write([&](auto& fs) {
        return fs.alloc_file(dir_id, "sim-wrapper.irt",
                             irt::file_type::component_file);
    });

    const auto wrapper_compo = mod.ids.write([&](auto& ids) {
        auto  compo_id = ids.alloc_generic_component();
        auto& compo    = ids.components[compo_id];
        auto& gen      = ids.generic_components.get(compo.id.generic_id);

        auto& cst_init    = gen.alloc(irt::dynamics_type::constant);
        auto& cst_run     = gen.alloc(irt::dynamics_type::constant);
        auto& cst_lambda  = gen.alloc(irt::dynamics_type::constant);
        auto& sim_w       = gen.alloc(irt::dynamics_type::simulation_wrapper);
        auto& selected_mu = gen.alloc(irt::dynamics_type::counter);

        const auto sim_w_id = gen.children.get_id(sim_w);

        gen.children_parameters[gen.children.get_id(cst_init)].set_constant(
          0.0, 0.0);
        gen.children_parameters[gen.children.get_id(cst_run)].set_constant(0.0,
                                                                           1.0);
        gen.children_parameters[gen.children.get_id(cst_lambda)].set_constant(
          1.0 / cfg.lambda, 0.5);

        gen.children_parameters[sim_w_id]
          .integers[irt::simulation_wrapper_tag::run] = ordinal(
          irt::simulation_wrapper::run_type::complete);
        gen.children_parameters[sim_w_id]
          .integers[irt::simulation_wrapper_tag::id] = ordinal(sim_compo);

        expect(gen.connect(cst_init, { .model = 0 }, sim_w, { .model = 0 })
                 .has_value());
        expect(gen.connect(cst_run, { .model = 0 }, sim_w, { .model = 1 })
                 .has_value());
        expect(gen
                 .connect(cst_lambda, { .model = 0 }, sim_w,
                          { .model = 2 + lambda_pos })
                 .has_value());
        expect(
          gen.connect(sim_w, { .model = mu_pos }, selected_mu, { .model = 0 })
            .has_value());

        ids.component_file_paths[compo_id].file = wrapper_file;
        mod.files.read([&](const auto& fs, auto) {
            expect(mod.save(ids, fs, compo_id).has_value());
        });
        return compo_id;
    });

    irt::project pj;
    mod.ids.read([&](const auto& ids, auto) {
        mod.files.read([&](const auto& fs, auto) {
            expect(fatal(pj.set(ids, fs, wrapper_compo).has_value()));
        });
    });

    const auto begin = std::chrono::steady_clock::now();

    pj.sim.limits.set_bound(0, 2);
    if (auto ret = pj.simulation_init(mod); not ret) {
        result.error = ret.error();
        return result;
    }

    result.init_ms = std::chrono::duration<double, std::milli>(
                       std::chrono::steady_clock::now() - begin)
                       .count();

    do {
        if (auto ret = pj.sim.run(); not ret) {
            result.error = ret.error();
            return result;
        }
    } while (not pj.sim.current_time_expired());

    result.decision_ms = std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - begin)
                           .count();

    expect(pj.sim.finalize().has_value());

    for (const auto& mdl : pj.sim.models) {
        if (mdl.type == irt::dynamics_type::counter) {
            const auto& cpt    = irt::get_dyn<irt::counter>(mdl);
            result.selected_mu = cpt.last_value;
            result.messages    = cpt.event_number;
        }
    }

    // The scenarios from the parameters and the observations of the
    // sub-simulations.
    for (const auto& embed : pj.sim.sims) {
        irt::model_id mu_mdl   = irt::undefined<irt::model_id>();
        irt::model_id cost_mdl = irt::undefined<irt::model_id>();

        for (const auto fid : embed.factors) {
            const auto name = embed.factors.get<irt::name_str>(fid).sv();
            if (name == "mu")
                mu_mdl = embed.factors.get<irt::model_id>(fid);
            if (name == "cost")
                cost_mdl = embed.factors.get<irt::model_id>(fid);
        }

        const auto& sims = embed.embedded_sims.get<irt::simulation>();
        const auto& obs  = embed.embedded_sims.get<
           irt::embedded_simulation::simulation_observation>();

        const auto criteria = [&](const auto& o, const irt::model_id id) {
            const auto* ptr = o.get(id);
            return ptr ? ptr->compute_result(cfg.criteria)
                       : std::numeric_limits<irt::real>::quiet_NaN();
        };

        for (const auto sub : embed.embedded_sims) {
            const auto idx = get_index(sub);

            // The arrivals are never fewer than the departures.
            irt::i64 counts[2] = { 0, 0 };
            int      n         = 0;
            for (const auto& mdl : sims[idx].models)
                if (mdl.type == irt::dynamics_type::counter and n < 2)
                    counts[n++] = irt::get_dyn<irt::counter>(mdl).event_number;

            result.scenarios.push_back(supervisor_scenario{
              .mu   = sims[idx].parameters[get_index(mu_mdl)].reals[0],
              .cost = sims[idx].parameters[get_index(cost_mdl)].reals[0],
              .queue_criteria = criteria(obs[idx], mu_mdl),
              .cost_criteria  = criteria(obs[idx], cost_mdl),
              .seed           = sims[idx].srcs.seed,
              .arrivals       = std::max(counts[0], counts[1]),
              .departures     = std::min(counts[0], counts[1]) });
        }

        for (const auto& r : embed.results)
            result.results.push_back(r);
        result.best_scenario = embed.best_scenario;
        result.stats         = embed.stats;
    }

    return result;
}

/* * * * * * * * *
 *
 * The closed loop: an environment (a M/M/1 queue with a burst of arrivals)
 * coupled to a DEVS-DAMA agent built with components only. The C++ code
 * builds the model, runs the replications and measures the environment.
 *
 * * * * * * * * */

enum class closed_loop_policy {
    agent,            //!< DEVS-DAMA: Omega_B, Omega_theta, C, Psi + Delta.
    mu1,              //!< Always mu1.
    mu2,              //!< Always mu2.
    hysteresis,       //!< mu2 if n > up, back to mu1 if n < down.
    belief_threshold, //!< Omega_B, then (up, down) or always mu2.
};

/// The slow estimate of the agent.
enum class closed_loop_theta {
    smoothing,         //!< p_hat += eta (p_w - p_hat) by window, then C.
    gradient_with_c,   //!< The gradient step on lambda, projected by C.
    gradient_without_c //!< The gradient step sent as is to the factor.
};

/// The candidate policies: (up, down) of the factors n-up and n-down.
static constexpr irt::real policy_up[]   = { 1e9, -1, 3, 5, 8 };
static constexpr irt::real policy_down[] = { 1e9, -2, 1, 2, 3 };

/// The number of candidate policies at most.
static constexpr std::size_t max_policies = 8u;

/// A configuration of the experiment: a policy and its parameters.
struct closed_loop_config {
    std::string_view   name;
    std::string_view   parameter;
    closed_loop_policy policy          = closed_loop_policy::agent;
    bool               initial_clients = true; //!< Projections from n_B.
    irt::real          window          = 25.0; //!< Omega_B window W.
    irt::real          epsilon         = 0.25; //!< Revision threshold.
    irt::real          eta             = 0.40; //!< Omega_theta, by window.
    bool               bounds          = true; //!< C bounds the period.
    int                up              = 5;    //!< Hysteresis thresholds.
    int                down            = 2;
    bool               policies        = false; //!< Actions: threshold pairs.
    irt::real          decision        = 4.0;   //!< T_d.
    std::span<const irt::real> actions_up      = policy_up;
    std::span<const irt::real> actions_down    = policy_down;
    closed_loop_theta          theta           = closed_loop_theta::smoothing;
    bool                       halving         = false; //!< Omega_pi.
    bool                       halving_bounds  = true;  //!< T_d in [1, 16].
};

/// The parameters of the agent, see doc/dama-closed-loop.md.
struct closed_loop_parameters {
    static constexpr irt::real prior_period = 2.5; //!< 1 / 0.4.
    static constexpr irt::real w_belief     = 0.8;
    static constexpr irt::real w_slow       = 0.2;
    static constexpr irt::real period_min   = 0.2;  //!< 1 / 5.
    static constexpr irt::real period_max   = 20.0; //!< 1 / 0.05.
    static constexpr irt::real latency      = 0.1;  //!< d_r.
    static constexpr irt::real mu1          = 0.6;
    static constexpr irt::real mu2          = 1.2;
};

using hsm_var = irt::hierarchical_state_machine::variable;

template<typename Fill>
static irt::component_id make_hsm_component(irt::modeling&         mod,
                                            const irt::dir_path_id dir_id,
                                            const char*            file,
                                            Fill&& fill) noexcept
{
    const auto file_id = mod.files.write([&](auto& fs) {
        return fs.alloc_file(dir_id, file, irt::file_type::component_file);
    });

    return mod.ids.write([&](auto& ids) {
        auto  compo_id = ids.alloc_hsm_component();
        auto& compo    = ids.components[compo_id];
        auto& machine  = ids.hsm_components.get(compo.id.hsm_id).machine;

        fill(machine);

        ids.component_file_paths[compo_id].file = file_id;
        mod.files.read([&](const auto& fs, auto) {
            expect(fatal(mod.save(ids, fs, compo_id).has_value()));
        });
        return compo_id;
    });
}

/// Omega_B: counts the arrivals (port 0) during a window W, then the
/// empirical period p_w = W / count goes out on port 1 and the belief r1 is
/// replaced by p_w if |p_w - r1| > epsilon. The belief goes out on port 0
/// after each window. A window without arrival gives no information.
static void fill_omega_b(irt::hierarchical_state_machine& m,
                         const irt::real                  window,
                         const irt::real                  epsilon) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = window;
    m.constants[1] = epsilon;
    m.constants[2] = -epsilon;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u)); // arm the window
    st[1].enter_action.set_affect(hsm_var::var_timer, hsm_var::hsm_constant_0);
    st[1].if_transition = 2u;

    expect(!!m.set_state(2u, 0u)); // wait: the timer or an arrival
    st[2].condition.set_timer();
    st[2].if_transition   = 3u;
    st[2].else_transition = 6u;

    expect(!!m.set_state(6u, 0u)); // count, the timer keeps running
    st[6].enter_action.set_plus(hsm_var::var_i1, 1);
    st[6].if_transition = 2u;

    expect(!!m.set_state(3u, 0u)); // no arrival
    st[3].condition.set_equal_to(hsm_var::var_i1, 0);
    st[3].if_transition   = 1u;
    st[3].else_transition = 4u;

    expect(!!m.set_state(4u, 0u)); // p_w = W / count
    st[4].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[4].exit_action.set_divides(hsm_var::var_r2, hsm_var::var_i1);
    st[4].if_transition = 5u;

    expect(!!m.set_state(5u, 0u)); // send p_w, error = p_w - belief
    st[5].enter_action.set_output(hsm_var::port_1, hsm_var::var_r2);
    st[5].exit_action.set_minus(hsm_var::var_r2, hsm_var::var_r1);
    st[5].if_transition = 7u;

    expect(!!m.set_state(7u, 0u));
    st[7].condition.set_greater(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[7].if_transition   = 9u;
    st[7].else_transition = 8u;

    expect(!!m.set_state(8u, 0u));
    st[8].condition.set_less(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[8].if_transition   = 9u;
    st[8].else_transition = 10u;

    expect(!!m.set_state(9u, 0u)); // revision: belief = p_w
    st[9].enter_action.set_plus(hsm_var::var_r1, hsm_var::var_r2);
    st[9].if_transition = 10u;

    expect(!!m.set_state(10u, 0u)); // send the belief, new window
    st[10].enter_action.set_output(hsm_var::port_0, hsm_var::var_r1);
    st[10].exit_action.set_affect(hsm_var::var_i1, 0);
    st[10].if_transition = 1u;
}

/// C with Omega_theta: receives the belief (port 0) and p_w (port 1) in the
/// same bag. The slow estimate r1 moves toward p_w (r1 += eta (p_w - r1)),
/// the fusion 0.8 belief + 0.2 r1 is bounded and goes out on port 0.
static void fill_fusion(irt::hierarchical_state_machine& m,
                        const irt::real                  eta,
                        const irt::real                  lower,
                        const irt::real                  upper) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = eta;
    m.constants[1] = closed_loop_parameters::w_belief;
    m.constants[2] = closed_loop_parameters::w_slow;
    m.constants[3] = lower;
    m.constants[4] = upper;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u)); // wait the belief and p_w
    st[1].condition.set(0b1100u, 0b1100u);
    st[1].if_transition = 2u;

    expect(!!m.set_state(2u, 0u)); // r2 = p_w - r1
    st[2].enter_action.set_affect(hsm_var::var_r2, hsm_var::port_1);
    st[2].exit_action.set_minus(hsm_var::var_r2, hsm_var::var_r1);
    st[2].if_transition = 3u;

    expect(!!m.set_state(3u, 0u)); // r1 += eta r2
    st[3].enter_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[3].exit_action.set_plus(hsm_var::var_r1, hsm_var::var_r2);
    st[3].if_transition = 4u;

    expect(!!m.set_state(4u, 0u)); // r2 = 0.8 belief
    st[4].enter_action.set_affect(hsm_var::var_r2, hsm_var::port_0);
    st[4].exit_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[4].if_transition = 5u;

    // Two registers only: r1 is scaled by 0.2, added, then restored.
    expect(!!m.set_state(5u, 0u));
    st[5].enter_action.set_multiplies(hsm_var::var_r1, hsm_var::hsm_constant_2);
    st[5].exit_action.set_plus(hsm_var::var_r2, hsm_var::var_r1);
    st[5].if_transition = 6u;

    expect(!!m.set_state(6u, 0u));
    st[6].enter_action.set_divides(hsm_var::var_r1, hsm_var::hsm_constant_2);
    st[6].if_transition = 7u;

    expect(!!m.set_state(7u, 0u)); // lower bound
    st[7].condition.set_less(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[7].if_transition   = 8u;
    st[7].else_transition = 9u;

    expect(!!m.set_state(8u, 0u));
    st[8].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[8].if_transition = 9u;

    expect(!!m.set_state(9u, 0u)); // upper bound
    st[9].condition.set_greater(hsm_var::var_r2, hsm_var::hsm_constant_4);
    st[9].if_transition   = 10u;
    st[9].else_transition = 11u;

    expect(!!m.set_state(10u, 0u));
    st[10].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_4);
    st[10].if_transition = 11u;

    expect(!!m.set_state(11u, 0u)); // the period for the factor lambda
    st[11].enter_action.set_output(hsm_var::port_0, hsm_var::var_r2);
    st[11].if_transition = 1u;
}

/// The reactive baseline: i1 counts the clients (arrivals on port 0,
/// departures on port 1), i2 is the mode. mu2 goes out if n > up in mu1, mu1
/// if n < down in mu2.
static void fill_hysteresis(irt::hierarchical_state_machine& m,
                            const int                        up,
                            const int                        down) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = closed_loop_parameters::mu1;
    m.constants[1] = closed_loop_parameters::mu2;
    m.constants[2] = up;
    m.constants[3] = down;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u)); // an arrival, else a departure
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition   = 2u;
    st[1].else_transition = 3u;

    expect(!!m.set_state(2u, 0u));
    st[2].enter_action.set_plus(hsm_var::var_i1, 1);
    st[2].if_transition = 4u;

    expect(!!m.set_state(3u, 0u));
    st[3].enter_action.set_minus(hsm_var::var_i1, 1);
    st[3].if_transition = 5u;

    expect(!!m.set_state(4u, 0u));
    st[4].condition.set_greater(hsm_var::var_i1, hsm_var::hsm_constant_2);
    st[4].if_transition   = 6u;
    st[4].else_transition = 1u;

    expect(!!m.set_state(6u, 0u));
    st[6].condition.set_equal_to(hsm_var::var_i2, 0);
    st[6].if_transition   = 7u;
    st[6].else_transition = 1u;

    expect(!!m.set_state(7u, 0u));
    st[7].enter_action.set_affect(hsm_var::var_i2, 1);
    st[7].exit_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_1);
    st[7].if_transition = 1u;

    expect(!!m.set_state(5u, 0u));
    st[5].condition.set_less(hsm_var::var_i1, hsm_var::hsm_constant_3);
    st[5].if_transition   = 8u;
    st[5].else_transition = 1u;

    expect(!!m.set_state(8u, 0u));
    st[8].condition.set_equal_to(hsm_var::var_i2, 1);
    st[8].if_transition   = 9u;
    st[8].else_transition = 1u;

    expect(!!m.set_state(9u, 0u));
    st[9].enter_action.set_affect(hsm_var::var_i2, 0);
    st[9].exit_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_0);
    st[9].if_transition = 1u;
}

/// n_B: i1 counts the clients believed present (arrivals on port 0,
/// departures on port 1) and goes out on port 0 after each change.
static void fill_client_count(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u)); // an arrival, else a departure
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition   = 2u;
    st[1].else_transition = 3u;

    expect(!!m.set_state(2u, 0u));
    st[2].enter_action.set_plus(hsm_var::var_i1, 1);
    st[2].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[2].if_transition = 1u;

    expect(!!m.set_state(3u, 0u));
    st[3].enter_action.set_minus(hsm_var::var_i1, 1);
    st[3].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[3].if_transition = 1u;
}

/// The counter of the projected model: n starts from n_B (port 2, at t = 0),
/// then counts the arrivals (port 0) and the departures (port 1), and goes
/// out on port 0 after each change.
static void fill_inner_count(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u)); // wait n_B
    st[1].condition.set(0b0010u, 0b0010u);
    st[1].if_transition = 2u;

    expect(!!m.set_state(2u, 0u));
    st[2].enter_action.set_affect(hsm_var::var_i1, hsm_var::port_2);
    st[2].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[2].if_transition = 3u;

    expect(!!m.set_state(3u, 0u)); // an arrival, else a departure
    st[3].condition.set(0b1000u, 0b1000u);
    st[3].if_transition   = 4u;
    st[3].else_transition = 5u;

    expect(!!m.set_state(4u, 0u));
    st[4].enter_action.set_plus(hsm_var::var_i1, 1);
    st[4].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[4].if_transition = 3u;

    expect(!!m.set_state(5u, 0u));
    st[5].enter_action.set_minus(hsm_var::var_i1, 1);
    st[5].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[5].if_transition = 3u;
}

/// The threshold policy: i1 is n (port 0), the thresholds (up, down) arrive
/// on the ports 2 and 3, i2 is the mode (0 mu1, 1 mu2, -1 unknown). Each
/// message, n or thresholds, evaluates the policy: mu2 goes out if n > up
/// and the mode is not mu2, mu1 if n < down and the mode is not mu1. The
/// comparisons are strict: (1e9, 1e9) is always mu1, (-1, -2) always mu2.
static void fill_policy(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = closed_loop_parameters::mu1;
    m.constants[1] = closed_loop_parameters::mu2;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u)); // n, else new thresholds
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition   = 2u;
    st[1].else_transition = 3u;

    expect(!!m.set_state(2u, 0u));
    st[2].enter_action.set_affect(hsm_var::var_i1, hsm_var::port_0);
    st[2].if_transition = 3u;

    expect(!!m.set_state(3u, 0u));
    st[3].condition.set_greater(hsm_var::var_i1, hsm_var::port_2);
    st[3].if_transition   = 4u;
    st[3].else_transition = 6u;

    expect(!!m.set_state(4u, 0u));
    st[4].condition.set_not_equal_to(hsm_var::var_i2, 1);
    st[4].if_transition   = 5u;
    st[4].else_transition = 1u;

    expect(!!m.set_state(5u, 0u));
    st[5].enter_action.set_affect(hsm_var::var_i2, 1);
    st[5].exit_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_1);
    st[5].if_transition = 1u;

    expect(!!m.set_state(6u, 0u));
    st[6].condition.set_less(hsm_var::var_i1, hsm_var::port_3);
    st[6].if_transition   = 7u;
    st[6].else_transition = 1u;

    expect(!!m.set_state(7u, 0u));
    st[7].condition.set_not_equal_to(hsm_var::var_i2, 0);
    st[7].if_transition   = 8u;
    st[7].else_transition = 1u;

    expect(!!m.set_state(8u, 0u));
    st[8].enter_action.set_affect(hsm_var::var_i2, 0);
    st[8].exit_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_0);
    st[8].if_transition = 1u;
}

/// The ports of the wrapper of the policy supervisor.
struct policy_supervisor_model {
    irt::component_id sim_compo  = irt::undefined<irt::component_id>();
    int               lambda_pos = -1;
    int               nb_pos     = -1;
    int               mode_pos   = -1;
    int               up_pos     = -1;
    int               down_pos   = -1;
    int               queue_out  = -1; //!< Output: the mean of n.
};

/// The projected model of the policy agent: the arrivals of the factor
/// lambda, the queue starting with n-b clients at the rate mode0, and a
/// threshold policy (n-up, n-down: linked factors) which drives the rate.
/// The criteria are the time means of n and of the rate: 0.6 L + 2 mean(mu)
/// equals U = 0.6 L + 0.4 * 3 (mean(mu) - 0.6) / 0.6 plus 1.2.
static policy_supervisor_model build_policy_supervisor(
  irt::modeling&             mod,
  const irt::dir_path_id     dir_id,
  const irt::component_id    count_hsm,
  const irt::component_id    policy_hsm,
  std::span<const irt::real> actions_up,
  std::span<const irt::real> actions_down) noexcept
{
    using P = closed_loop_parameters;

    irt::file_path_id gen_file{ 0 };
    irt::file_path_id project_file{ 0 };

    mod.files.write([&](auto& fs) {
        gen_file     = fs.alloc_file(dir_id, "policy-gen.irt",
                                     irt::file_type::component_file);
        project_file = fs.alloc_file(dir_id, "policy.pirt",
                                     irt::file_type::project_file);
    });

    const auto gen_compo = mod.ids.write([&](auto& ids) {
        auto  compo_id = ids.alloc_generic_component();
        auto& compo    = ids.components[compo_id];
        auto& gen      = ids.generic_components.get(compo.id.generic_id);

        compo.srcs.data.reserve(2);
        for (const auto* name : { "arrivals", "services" }) {
            auto& rnd    = compo.srcs.alloc_random_source(name);
            rnd.type     = irt::distribution_type::exponential;
            rnd.reals[0] = 1.0;
        }

        auto       src_it      = compo.srcs.data.begin();
        const auto arrival_src = *src_it;
        const auto service_src = *++src_it;

        const auto named = [&](irt::dynamics_type type, const char* name,
                               bool configurable,
                               bool observable) noexcept -> auto& {
            auto& c = gen.alloc(type);
            if (configurable)
                c.flags.set(irt::child_flags::configurable);
            if (observable)
                c.flags.set(irt::child_flags::observable);
            gen.children_names[gen.children.get_id(c)] = name;
            return c;
        };

        const auto param = [&](auto& child) -> irt::parameter& {
            return gen.children_parameters[gen.children.get_id(child)];
        };

        auto& arrivals = named(irt::dynamics_type::generator, "lambda", true,
                               false);
        auto& queue    = named(irt::dynamics_type::single_server_queue, "queue",
                               false, true);
        auto& nb    = named(irt::dynamics_type::constant, "n-b", true, false);
        auto& mode0 = named(irt::dynamics_type::constant, "mode0", true, false);
        auto& up    = named(irt::dynamics_type::constant, "n-up", true, false);
        auto& down = named(irt::dynamics_type::constant, "n-down", true, false);
        auto& rate = named(irt::dynamics_type::counter, "rate", false, true);
        auto& count  = named(irt::dynamics_type::hsm_wrapper, "count", false,
                             false);
        auto& policy = named(irt::dynamics_type::hsm_wrapper, "policy", false,
                             false);

        param(arrivals)
          .set_generator_ta(arrival_src)
          .set_generator_ta_scale(1.0);
        param(queue)
          .set_single_server_queue_ta(service_src)
          .set_single_server_queue_rate(P::mu1);
        param(nb).set_constant(0.0, 0.0);
        param(mode0).set_constant(P::mu1, 0.0);
        param(up).set_constant(actions_up[0], 0.0);
        param(down).set_constant(actions_down[0], 0.0);
        param(rate).integers[irt::counter_tag::i_obs_type] = ordinal(
          irt::counter::observation_type::last_value);
        param(count).set_hsm_wrapper(ordinal(count_hsm));
        param(count).set_hsm_wrapper(0, 0, 0.0, 0.0,
                                     irt::time_domain<irt::time>::infinity);
        param(policy).set_hsm_wrapper(ordinal(policy_hsm));
        param(policy).set_hsm_wrapper(0, -1, 0.0, 0.0,
                                      irt::time_domain<irt::time>::infinity);

        const auto connect = [&](auto& from, int out, auto& to, int in) {
            expect(gen.connect(from, { .model = out }, to, { .model = in })
                     .has_value());
        };

        connect(arrivals, 0, queue, irt::single_server_queue::x_in);
        connect(arrivals, 0, count, 0);
        connect(queue, 0, count, 1);
        connect(nb, 0, queue, irt::single_server_queue::x_batch);
        connect(nb, 0, count, 2);
        connect(mode0, 0, queue, irt::single_server_queue::x_rate);
        connect(mode0, 0, rate, 0);
        connect(count, 0, policy, 0);
        connect(up, 0, policy, 2);
        connect(down, 0, policy, 3);
        connect(policy, 0, queue, irt::single_server_queue::x_rate);
        connect(policy, 0, rate, 0);

        ids.component_file_paths[compo_id].file = gen_file;
        mod.files.read([&](const auto& fs, auto) {
            expect(mod.save(ids, fs, compo_id).has_value());
        });
        return compo_id;
    });

    mod.ids.write([&](auto& ids) {
        mod.files.write([&](auto& fs) {
            irt::project pj;
            pj.project_file = project_file;
            pj.sim.limits.set_bound(0, 50);
            expect(pj.set(ids, fs, gen_compo).has_value());
            expect(pj.save(fs, ids).has_value());
        });
    });

    expect(fatal(mod.fill_components().has_value()));

    const auto sim_file = mod.files.write([&](auto& fs) {
        return fs.alloc_file(dir_id, "policy-sim.irt",
                             irt::file_type::component_file);
    });

    policy_supervisor_model r;

    r.sim_compo = mod.ids.write([&](auto& ids) {
        auto  compo_id = ids.alloc_sim_component();
        auto& compo    = ids.components[compo_id];
        auto& sim      = ids.sim_components.get(compo.id.sim_id);

        mod.files.read([&](const auto& fs, auto) {
            auto exp_pj = irt::project::load(fs, ids, project_file);
            expect(fatal(exp_pj.has_value()));
            expect(fatal(sim.assign(std::move(*exp_pj)).has_value()));
        });

        expect(fatal(eq(sim.factors.size(), 5u)));

        const auto single = [&](const irt::factor_id fid, irt::real v) {
            sim.factors.template get<irt::factor_type>(
              fid) = irt::factor_type::single;
            sim.factors.template get<irt::single_factor>(fid).value = v;
        };

        const auto fixed = [&](const irt::factor_id       fid,
                               std::span<const irt::real> values) {
            sim.factors.template get<irt::factor_type>(
              fid) = irt::factor_type::fixed;
            sim.factors.template get<irt::fixed_factor>(fid).values.assign(
              values.begin(), values.end());
            sim.factors.template get<irt::factor_link>(fid).group = 1u;
        };

        int pos = 0;
        for (const auto fid : sim.factors) {
            const auto name = sim.factors.template get<irt::name_str>(fid).sv();

            if (name == "lambda") {
                r.lambda_pos = pos;
                single(fid, P::prior_period);
            } else if (name == "n-b") {
                r.nb_pos = pos;
                single(fid, 0.0);
            } else if (name == "mode0") {
                r.mode_pos = pos;
                single(fid, P::mu1);
            } else if (name == "n-up") {
                r.up_pos = pos;
                fixed(fid, actions_up);
            } else if (name == "n-down") {
                r.down_pos = pos;
                fixed(fid, actions_down);
            }
            ++pos;
        }

        expect(fatal(r.lambda_pos >= 0 and r.nb_pos >= 0 and r.mode_pos >= 0 and
                     r.up_pos >= 0 and r.down_pos >= 0));
        expect(fatal(eq(sim.selections.size(), 2u)));

        auto& obj                    = sim.objective;
        obj.method                   = irt::optimization_method::weighted_sum;
        obj.type                     = irt::optimization_type::minimize;
        obj.weighted_sum_params.norm = irt::norm_type::none;
        obj.weighted_sum_params.weights.resize(2);
        obj.weighted_sum_params.types.resize(2);

        // The outputs of the wrapper: the factors, then the selections.
        int out = static_cast<int>(sim.factors.size());
        for (const auto sid : sim.selections) {
            const auto idx  = get_index(sid);
            const auto name = sim.selections.template get<irt::name_str>(sid);

            sim.selections.template get<irt::criteria_type>(
              sid) = irt::criteria_type::time_mean;
            obj.weighted_sum_params
              .types[idx] = irt::optimization_type::minimize;
            obj.weighted_sum_params.weights[idx] = name.sv() == "queue" ? 0.6
                                                                        : 2.0;
            if (name.sv() == "queue")
                r.queue_out = out;
            ++out;
        }

        sim.replications                        = 10u;
        sim.file_id                             = project_file;
        ids.component_file_paths[compo_id].file = sim_file;

        mod.files.read([&](const auto& fs, auto) {
            expect(fatal(mod.save(ids, fs, compo_id).has_value()));
        });

        return compo_id;
    });

    expect(fatal(mod.fill_components().has_value()));

    return r;
}

/// The markers of the HSM read by the measures: a register the machine never
/// writes.
static constexpr irt::real marker_real_policy = 101.0; //!< r2.
static constexpr irt::i32  marker_gradient    = 202;   //!< i2.
static constexpr irt::i32  marker_clock       = 303;   //!< i2.
static constexpr irt::i32  marker_fusion      = 404;   //!< i2.

/// belief_threshold: the belief (a period, port 0) selects the thresholds of
/// the real policy: always mu2 (-1, -2) if 1 / period > mu1, otherwise
/// (up, down). The thresholds go out on the ports 0 and 1.
static void fill_selector(irt::hierarchical_state_machine& m,
                          const irt::real                  up,
                          const irt::real                  down) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = 1.0 / closed_loop_parameters::mu1;
    m.constants[1] = -1.0;
    m.constants[2] = -2.0;
    m.constants[3] = up;
    m.constants[4] = down;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u));
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition = 2u;

    expect(!!m.set_state(2u, 0u)); // lambda_hat > mu1
    st[2].condition.set_less(hsm_var::port_0, hsm_var::hsm_constant_0);
    st[2].if_transition   = 3u;
    st[2].else_transition = 4u;

    expect(!!m.set_state(3u, 0u));
    st[3].enter_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_1);
    st[3].exit_action.set_output(hsm_var::port_1, hsm_var::hsm_constant_2);
    st[3].if_transition = 1u;

    expect(!!m.set_state(4u, 0u));
    st[4].enter_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_3);
    st[4].exit_action.set_output(hsm_var::port_1, hsm_var::hsm_constant_4);
    st[4].if_transition = 1u;
}

/// Omega_theta by gradient: lambda -= eta 2 (a - 1 / lambda) / lambda^2 at
/// each arrival (port 0), the new lambda goes out on port 0. A HSM has no
/// clock: a timer armed at T0 = 1e6 is a stopwatch, the inter-arrival is
/// a = T0 - remaining. (a - 1/l) / l^2 is computed as (a l - 1) / l^3.
static void fill_gradient(irt::hierarchical_state_machine& m,
                          const irt::real                  eta) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = 1e6;
    m.constants[1] = 2.0 * eta;
    m.constants[2] = 1.0;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u)); // start the stopwatch
    st[1].enter_action.set_affect(hsm_var::var_timer, hsm_var::hsm_constant_0);
    st[1].if_transition = 2u;

    expect(!!m.set_state(2u, 0u));
    st[2].condition.set_timer();
    st[2].if_transition   = 1u;
    st[2].else_transition = 3u;

    expect(!!m.set_state(3u, 0u)); // r2 = a
    st[3].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[3].exit_action.set_minus(hsm_var::var_r2, hsm_var::var_timer);
    st[3].if_transition = 4u;

    expect(!!m.set_state(4u, 0u)); // r2 = a l - 1
    st[4].enter_action.set_multiplies(hsm_var::var_r2, hsm_var::var_r1);
    st[4].exit_action.set_minus(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[4].if_transition = 5u;

    expect(!!m.set_state(5u, 0u));
    st[5].enter_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[5].exit_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[5].if_transition = 6u;

    expect(!!m.set_state(6u, 0u)); // r2 = 2 eta (a l - 1) / l^3
    st[6].enter_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[6].exit_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[6].if_transition = 7u;

    expect(!!m.set_state(7u, 0u));
    st[7].enter_action.set_minus(hsm_var::var_r1, hsm_var::var_r2);
    st[7].exit_action.set_output(hsm_var::port_0, hsm_var::var_r1);
    st[7].if_transition = 1u;
}

/// Omega_theta by gradient and C, as in the article: at each inter-arrival
/// a, lambda_o = theta - eta 2 (a - 1/theta) / theta^2 from the last
/// decision theta of C, then theta = proj([0.05, 5], 0.8 lambda_B + 0.2
/// lambda_o) with lambda_B = 1 / the belief (port 1, 0.4 before the first
/// one). r1 is theta: the state of the gradient never leaves [0.05, 5]. i1
/// counts the active projections, lambda_o goes out on port 1, the period
/// 1 / theta on port 0.
///
/// The stopwatch (a timer armed at 1e6) is the super state 1: a belief is
/// consumed by its sub state 2 and keeps the timer, an arrival is not and
/// reaches the state 1 which reads the remaining time.
static void fill_projected_gradient(irt::hierarchical_state_machine& m,
                                    const irt::real eta) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = 1e6;
    m.constants[1] = 2.0 * eta;
    m.constants[2] = 1.0;
    m.constants[3] = 1.0 / closed_loop_parameters::prior_period;
    m.constants[4] = closed_loop_parameters::w_belief;
    m.constants[5] = closed_loop_parameters::w_slow;
    m.constants[6] = 0.05;
    m.constants[7] = 5.0;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u, 2u)); // the stopwatch
    st[1].condition.set_timer();
    st[1].if_transition   = 1u;
    st[1].else_transition = 3u;

    expect(!!m.set_state(2u, 1u)); // a belief: kept on the port 1
    st[2].condition.set(0b0100u, 0b0100u);
    st[2].if_action.set_reset();

    expect(!!m.set_state(3u, 0u)); // r2 = a
    st[3].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[3].exit_action.set_minus(hsm_var::var_r2, hsm_var::var_timer);
    st[3].if_transition = 4u;

    expect(!!m.set_state(4u, 0u)); // r2 = a theta - 1
    st[4].enter_action.set_multiplies(hsm_var::var_r2, hsm_var::var_r1);
    st[4].exit_action.set_minus(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[4].if_transition = 5u;

    expect(!!m.set_state(5u, 0u));
    st[5].enter_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[5].exit_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[5].if_transition = 6u;

    expect(!!m.set_state(6u, 0u)); // r2 = 2 eta (a theta - 1) / theta^3
    st[6].enter_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[6].exit_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[6].if_transition = 7u;

    expect(!!m.set_state(7u, 0u)); // r1 = lambda_o
    st[7].enter_action.set_minus(hsm_var::var_r1, hsm_var::var_r2);
    st[7].exit_action.set_output(hsm_var::port_1, hsm_var::var_r1);
    st[7].if_transition = 8u;

    expect(!!m.set_state(8u, 0u)); // no belief yet: the prior
    st[8].condition.set_equal_to(hsm_var::port_1, 0.0f);
    st[8].if_transition   = 9u;
    st[8].else_transition = 10u;

    expect(!!m.set_state(9u, 0u));
    st[9].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[9].if_transition = 11u;

    expect(!!m.set_state(10u, 0u)); // lambda_B
    st[10].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[10].exit_action.set_divides(hsm_var::var_r2, hsm_var::port_1);
    st[10].if_transition = 11u;

    expect(!!m.set_state(11u, 0u)); // 0.8 lambda_B, 0.2 lambda_o
    st[11].enter_action.set_multiplies(hsm_var::var_r2,
                                       hsm_var::hsm_constant_4);
    st[11].exit_action.set_multiplies(hsm_var::var_r1, hsm_var::hsm_constant_5);
    st[11].if_transition = 12u;

    expect(!!m.set_state(12u, 0u));
    st[12].enter_action.set_plus(hsm_var::var_r1, hsm_var::var_r2);
    st[12].if_transition = 13u;

    expect(!!m.set_state(13u, 0u)); // the projection
    st[13].condition.set_less(hsm_var::var_r1, hsm_var::hsm_constant_6);
    st[13].if_transition   = 14u;
    st[13].else_transition = 15u;

    expect(!!m.set_state(14u, 0u));
    st[14].enter_action.set_affect(hsm_var::var_r1, hsm_var::hsm_constant_6);
    st[14].exit_action.set_plus(hsm_var::var_i1, 1);
    st[14].if_transition = 17u;

    expect(!!m.set_state(15u, 0u));
    st[15].condition.set_greater(hsm_var::var_r1, hsm_var::hsm_constant_7);
    st[15].if_transition   = 16u;
    st[15].else_transition = 17u;

    expect(!!m.set_state(16u, 0u));
    st[16].enter_action.set_affect(hsm_var::var_r1, hsm_var::hsm_constant_7);
    st[16].exit_action.set_plus(hsm_var::var_i1, 1);
    st[16].if_transition = 17u;

    expect(!!m.set_state(17u, 0u)); // the period 1 / theta
    st[17].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[17].exit_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[17].if_transition = 18u;

    expect(!!m.set_state(18u, 0u)); // send it, restart the stopwatch
    st[18].enter_action.set_output(hsm_var::port_0, hsm_var::var_r2);
    st[18].exit_action.set_affect(hsm_var::var_timer, hsm_var::hsm_constant_0);
    st[18].if_transition = 1u;
}

/// Without C: the period 1 / lambda (port 0) goes out as is.
static void fill_inverse(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = 1.0;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u));
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition = 2u;

    expect(!!m.set_state(2u, 0u));
    st[2].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[2].exit_action.set_divides(hsm_var::var_r2, hsm_var::port_0);
    st[2].if_transition = 3u;

    expect(!!m.set_state(3u, 0u));
    st[3].enter_action.set_output(hsm_var::port_0, hsm_var::var_r2);
    st[3].if_transition = 1u;
}

/// The clock of the decisions with a period r1 = T_d: a tick of value 0
/// (d_r = 0) on port 0, T_d on port 1. A new T_d on port 0 applies to the
/// next period.
static void fill_clock(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u));
    st[1].enter_action.set_affect(hsm_var::var_timer, hsm_var::var_r1);
    st[1].if_transition = 2u;

    expect(!!m.set_state(2u, 0u));
    st[2].condition.set_timer();
    st[2].if_transition   = 3u;
    st[2].else_transition = 4u;

    expect(!!m.set_state(3u, 0u)); // the tick
    st[3].enter_action.set_output(hsm_var::port_0, 0);
    st[3].exit_action.set_output(hsm_var::port_1, hsm_var::var_r1);
    st[3].if_transition = 1u;

    expect(!!m.set_state(4u, 0u)); // a new period
    st[4].enter_action.set_affect(hsm_var::var_r1, hsm_var::port_0);
    st[4].if_transition = 2u;
}

/// Omega_pi: at each tick (port 2 gives T_d), the anticipation error is
/// e = |n (port 0) - L predicted by the last decision (port 1)|. Its mean on
/// blocks of K = 3 decisions halves T_d if > a_high, doubles it if < a_low;
/// the new T_d is bounded in [t_min, t_max] (C) and goes out on port 0.
static void fill_omega_pi(irt::hierarchical_state_machine& m,
                          const irt::real                  a_high,
                          const irt::real                  a_low,
                          const irt::real                  t_min,
                          const irt::real                  t_max) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = 3.0; // K
    m.constants[1] = a_high;
    m.constants[2] = a_low;
    m.constants[3] = 2.0;
    m.constants[4] = t_min;
    m.constants[5] = t_max;

    auto& st = m.states;

    expect(!!m.set_state(0u, none, 1u));

    expect(!!m.set_state(1u, 0u)); // a tick
    st[1].condition.set(0b0010u, 0b0010u);
    st[1].if_transition = 2u;

    expect(!!m.set_state(2u, 0u)); // r1 = n - L
    st[2].enter_action.set_affect(hsm_var::var_r1, hsm_var::port_0);
    st[2].exit_action.set_minus(hsm_var::var_r1, hsm_var::port_1);
    st[2].if_transition = 3u;

    expect(!!m.set_state(3u, 0u)); // |r1|
    st[3].condition.set_less(hsm_var::var_r1, 0.0f);
    st[3].if_transition   = 4u;
    st[3].else_transition = 5u;

    expect(!!m.set_state(4u, 0u));
    st[4].enter_action.set_negate(hsm_var::var_r1, hsm_var::var_r1);
    st[4].if_transition = 5u;

    expect(!!m.set_state(5u, 0u));
    st[5].enter_action.set_plus(hsm_var::var_r2, hsm_var::var_r1);
    st[5].exit_action.set_plus(hsm_var::var_i1, 1);
    st[5].if_transition = 6u;

    expect(!!m.set_state(6u, 0u)); // a block of K decisions
    st[6].condition.set_less(hsm_var::var_i1, 3);
    st[6].if_transition   = 1u;
    st[6].else_transition = 7u;

    expect(!!m.set_state(7u, 0u)); // A_K
    st[7].enter_action.set_divides(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[7].exit_action.set_affect(hsm_var::var_i1, 0);
    st[7].if_transition = 8u;

    expect(!!m.set_state(8u, 0u));
    st[8].condition.set_greater(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[8].if_transition   = 9u;
    st[8].else_transition = 10u;

    expect(!!m.set_state(9u, 0u)); // halve
    st[9].enter_action.set_affect(hsm_var::var_r2, hsm_var::port_2);
    st[9].exit_action.set_divides(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[9].if_transition = 12u;

    expect(!!m.set_state(10u, 0u));
    st[10].condition.set_less(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[10].if_transition   = 11u;
    st[10].else_transition = 15u;

    expect(!!m.set_state(11u, 0u)); // double
    st[11].enter_action.set_affect(hsm_var::var_r2, hsm_var::port_2);
    st[11].exit_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[11].if_transition = 12u;

    expect(!!m.set_state(12u, 0u)); // C: lower bound
    st[12].condition.set_less(hsm_var::var_r2, hsm_var::hsm_constant_4);
    st[12].if_transition   = 13u;
    st[12].else_transition = 14u;

    expect(!!m.set_state(13u, 0u));
    st[13].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_4);
    st[13].if_transition = 14u;

    expect(!!m.set_state(14u, 0u)); // C: upper bound
    st[14].condition.set_greater(hsm_var::var_r2, hsm_var::hsm_constant_5);
    st[14].if_transition   = 16u;
    st[14].else_transition = 17u;

    expect(!!m.set_state(16u, 0u));
    st[16].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_5);
    st[16].if_transition = 17u;

    expect(!!m.set_state(17u, 0u)); // the new T_d
    st[17].enter_action.set_output(hsm_var::port_0, hsm_var::var_r2);
    st[17].exit_action.set_affect(hsm_var::var_r2, 0.0f);
    st[17].if_transition = 1u;

    expect(!!m.set_state(15u, 0u)); // T_d unchanged
    st[15].enter_action.set_affect(hsm_var::var_r2, 0.0f);
    st[15].if_transition = 1u;
}

/// The modeling of a variant: its top component and the temporary
/// directory of its files.
struct closed_loop_model {
    irt::temp_path_with_unlink temp_path{ "closed-loop"sv };
    irt::modeling              mod;
    irt::component_id          top = irt::undefined<irt::component_id>();
};

static void build_closed_loop(closed_loop_model&        m,
                              const closed_loop_config& cfg) noexcept
{
    using P = closed_loop_parameters;
    using T = closed_loop_theta;

    const auto agent    = cfg.policy == closed_loop_policy::agent;
    const auto belief   = cfg.policy == closed_loop_policy::belief_threshold;
    const auto policy   = agent and cfg.policies;
    const auto gradient = cfg.theta != T::smoothing;

    expect(fatal(m.temp_path.success()));

    auto& mod    = m.mod;
    auto  dir_id = irt::dir_path_id{ 0 };

    mod.files.write([&](auto& fs) {
        const auto reg_id                   = fs.alloc_registred("temp", 0);
        fs.registred_paths.get(reg_id).path = m.temp_path.c_str();

        dir_id                          = fs.alloc_dir(reg_id);
        fs.dir_paths.get(dir_id).parent = reg_id;
        fs.dir_paths.get(dir_id).path   = "closed-loop";

        fs.create_directories(reg_id);
        fs.create_directories(dir_id);
    });

    // Psi + Delta: the supervisor, R = 10, h = 50.
    const irt::real mu[]   = { P::mu1, P::mu2 };
    const irt::real cost[] = { 0.0, 3.0 };

    const auto supervisor = agent and not policy
                              ? build_supervisor(
                                  mod, dir_id,
                                  { .mu       = mu,
                                    .cost     = cost,
                                    .horizon  = 50,
                                    .criteria = irt::criteria_type::time_mean,
                                    .norm     = irt::norm_type::none,
                                    .replications    = 10u,
                                    .initial_clients = cfg.initial_clients })
                              : supervisor_model{};

    const auto hsm = [&](const char* file, auto&& fill) {
        return make_hsm_component(mod, dir_id, file, fill);
    };

    const auto omega_b      = hsm("omega-b.irt", [&](auto& machine) {
        fill_omega_b(machine, cfg.window, cfg.epsilon);
    });
    const auto fusion       = hsm("fusion.irt", [&](auto& machine) {
        fill_fusion(machine, cfg.eta, cfg.bounds ? P::period_min : 0.0,
                    cfg.bounds ? P::period_max : 1e30);
    });
    const auto hysteresis   = hsm("hysteresis.irt", [&](auto& machine) {
        fill_hysteresis(machine, cfg.up, cfg.down);
    });
    const auto client_count = hsm(
      "client-count.irt", [](auto& machine) { fill_client_count(machine); });
    const auto inner_count = hsm(
      "inner-count.irt", [](auto& machine) { fill_inner_count(machine); });
    const auto threshold_policy = hsm(
      "policy.irt", [](auto& machine) { fill_policy(machine); });
    const auto selector     = hsm("selector.irt", [&](auto& machine) {
        fill_selector(machine, cfg.up, cfg.down);
    });
    const auto gradient_hsm = hsm(
      "gradient.irt", [](auto& machine) { fill_gradient(machine, 0.01); });
    const auto projected_gradient = hsm(
      "projected-gradient.irt",
      [](auto& machine) { fill_projected_gradient(machine, 0.01); });
    const auto inverse         = hsm("inverse.irt",
                                     [](auto& machine) { fill_inverse(machine); });
    const auto clock_hsm       = hsm("clock.irt",
                                     [](auto& machine) { fill_clock(machine); });
    const auto omega_pi        = hsm("omega-pi.irt", [&](auto& machine) {
        fill_omega_pi(machine, 2.0, 0.5, cfg.halving_bounds ? 1.0 : 0.0,
                      cfg.halving_bounds ? 16.0 : 1e300);
    });

    const auto policies   = policy ? build_policy_supervisor(
                                     mod, dir_id, inner_count, threshold_policy,
                                     cfg.actions_up, cfg.actions_down)
                                   : policy_supervisor_model{};
    const auto lambda_pos = policy ? policies.lambda_pos
                                   : supervisor.lambda_pos;
    const auto sim_compo  = policy ? policies.sim_compo : supervisor.sim_compo;

    const auto top_file = mod.files.write([&](auto& fs) {
        return fs.alloc_file(dir_id, "closed-loop.irt",
                             irt::file_type::component_file);
    });

    m.top = mod.ids.write([&](auto& ids) {
        auto  compo_id = ids.alloc_generic_component();
        auto& compo    = ids.components[compo_id];
        auto& gen      = ids.generic_components.get(compo.id.generic_id);

        // ---- The environment.
        compo.srcs.data.reserve(5);
        const auto random_source = [&](const char* name, irt::real rate) {
            auto& rnd    = compo.srcs.alloc_random_source(name);
            rnd.type     = irt::distribution_type::exponential;
            rnd.reals[0] = rate;
        };
        random_source("arrivals-a", 1.0);
        random_source("arrivals-b", 1.0);
        random_source("restart-b", 1.0 / P::prior_period);
        random_source("services", 1.0);
        {
            auto& dates = compo.srcs.alloc_constant_source("restart-dates");
            dates.data.emplace_back(500.0);
            dates.data.emplace_back(1e9);
        }

        irt::external_source_definition::id src[5];
        {
            int i = 0;
            for (const auto id : compo.srcs.data)
                src[i++] = id;
        }

        const auto param = [&](auto& child) -> irt::parameter& {
            return gen.children_parameters[gen.children.get_id(child)];
        };

        constexpr auto never = irt::time_domain<irt::time>::infinity;

        const auto hsm_wrapper = [&](const irt::component_id machine,
                                     irt::i32 i1, irt::i32 i2, irt::real r1,
                                     irt::real r2) -> auto& {
            auto& w = gen.alloc(irt::dynamics_type::hsm_wrapper);
            param(w).set_hsm_wrapper(ordinal(machine));
            param(w).set_hsm_wrapper(i1, i2, r1, r2, never);
            return w;
        };

        // Two Poisson processes of rate 0.4: B runs only on [500, 1000).
        auto& gen_a = gen.alloc(irt::dynamics_type::generator);
        auto& gen_b = gen.alloc(irt::dynamics_type::generator);
        param(gen_a).set_generator_ta(src[0]).set_generator_ta_scale(
          P::prior_period);
        param(gen_b).set_generator_ta(src[1]).set_generator_ta_scale(
          P::prior_period);

        // An exponential first delay at t = 500 keeps a Poisson process.
        auto& restart_b = gen.alloc(irt::dynamics_type::generator);
        param(restart_b).set_generator_ta(src[4]).set_generator_value(src[2]);

        auto& stop_b0 = gen.alloc(irt::dynamics_type::constant);
        auto& stop_b1 = gen.alloc(irt::dynamics_type::constant);
        param(stop_b0).set_constant(1e9, 0.0);
        param(stop_b1).set_constant(1e9, 1000.0);

        auto& queue = gen.alloc(irt::dynamics_type::single_server_queue);
        param(queue)
          .set_single_server_queue_ta(src[3])
          .set_single_server_queue_rate(
            cfg.policy == closed_loop_policy::mu2 ? P::mu2 : P::mu1);

        const auto connect = [&](auto& from, int out, auto& to,
                                 int in) noexcept {
            expect(gen.connect(from, { .model = out }, to, { .model = in })
                     .has_value());
        };

        const auto arrivals_to = [&](auto& to, int in) noexcept {
            connect(gen_a, 0, to, in);
            connect(gen_b, 0, to, in);
        };

        arrivals_to(queue, irt::single_server_queue::x_in);
        connect(restart_b, 0, gen_b, irt::generator::x_t);
        connect(stop_b0, 0, gen_b, irt::generator::x_t);
        connect(stop_b1, 0, gen_b, irt::generator::x_t);

        // ---- The reactive baseline.
        if (cfg.policy == closed_loop_policy::hysteresis) {
            auto& h = hsm_wrapper(hysteresis, 0, 0, 0.0, 0.0);
            arrivals_to(h, 0);
            connect(queue, 0, h, 1);
            connect(h, 0, queue, irt::single_server_queue::x_rate);
        }

        // The real threshold policy: n from a counter, the thresholds on
        // the ports 2 and 3, mu1 at the start.
        const auto real_policy = [&](irt::real up, irt::real down) -> auto& {
            auto& real  = hsm_wrapper(threshold_policy, 0, 0, 0.0,
                                      marker_real_policy);
            auto& up0   = gen.alloc(irt::dynamics_type::constant);
            auto& down0 = gen.alloc(irt::dynamics_type::constant);
            param(up0).set_constant(up, 0.0);
            param(down0).set_constant(down, 0.0);
            connect(up0, 0, real, 2);
            connect(down0, 0, real, 3);
            connect(real, 0, queue, irt::single_server_queue::x_rate);
            return real;
        };

        const auto counter_of_clients = [&]() -> auto& {
            auto& count = hsm_wrapper(client_count, 0, 0, 0.0, 0.0);
            arrivals_to(count, 0);
            connect(queue, 0, count, 1);
            return count;
        };

        // ---- The control without simulation.
        if (belief) {
            auto& omega = hsm_wrapper(omega_b, 0, 0, P::prior_period, 0.0);
            auto& sel   = hsm_wrapper(selector, 0, 0, 0.0, 0.0);
            auto& real  = real_policy(cfg.up, cfg.down);
            auto& count = counter_of_clients();
            arrivals_to(omega, 0);
            connect(omega, 0, sel, 0);
            connect(sel, 0, real, 2);
            connect(sel, 1, real, 3);
            connect(count, 0, real, 0);
        }

        // ---- The agent.
        if (agent) {
            auto& sim_w = gen.alloc(irt::dynamics_type::simulation_wrapper);
            param(sim_w).integers[irt::simulation_wrapper_tag::run] = ordinal(
              irt::simulation_wrapper::run_type::complete);
            param(sim_w).integers[irt::simulation_wrapper_tag::id] = ordinal(
              sim_compo);

            auto& decisions = gen.alloc(irt::dynamics_type::counter);

            // The belief and the slow estimate.
            auto& omega = hsm_wrapper(omega_b, 0, 0, P::prior_period, 0.0);
            arrivals_to(omega, 0);

            switch (cfg.theta) {
            case T::smoothing: {
                auto& c = hsm_wrapper(fusion, 0, 0, P::prior_period, 0.0);
                connect(omega, 0, c, 0);
                connect(omega, 1, c, 1);
                connect(c, 0, sim_w, 2 + lambda_pos);
            } break;

            case T::gradient_with_c: {
                // The stopwatch starts at t = 0 with the timer of 1e6.
                auto& c = gen.alloc(irt::dynamics_type::hsm_wrapper);
                param(c).set_hsm_wrapper(ordinal(projected_gradient));
                param(c).set_hsm_wrapper(0, marker_fusion,
                                         1.0 / P::prior_period, 0.0, 1e6);
                arrivals_to(c, 0);
                connect(omega, 0, c, 1);
                connect(c, 0, sim_w, 2 + lambda_pos);
            } break;

            case T::gradient_without_c: {
                auto& g   = hsm_wrapper(gradient_hsm, 0, marker_gradient,
                                        1.0 / P::prior_period, 0.0);
                auto& inv = hsm_wrapper(inverse, 0, 0, 0.0, 0.0);
                arrivals_to(g, 0);
                connect(g, 0, inv, 0);
                connect(inv, 0, sim_w, 2 + lambda_pos);
            } break;
            }

            // The clock: a generator, or a HSM whose period Omega_pi changes.
            std::remove_reference_t<decltype(gen.alloc(
              irt::dynamics_type::constant))>* omega_pi_child = nullptr;

            if (cfg.halving) {
                auto& clock = hsm_wrapper(clock_hsm, 0, marker_clock,
                                          cfg.decision, 0.0);
                connect(clock, 0, sim_w, 0);
                connect(clock, 0, sim_w, 1);

                auto& pi = hsm_wrapper(omega_pi, 0, 0, 0.0, 0.0);
                connect(clock, 1, pi, 2);
                connect(pi, 0, clock, 0);

                if (policy)
                    connect(sim_w, policies.queue_out, pi, 1);
                omega_pi_child = &pi;
            } else {
                auto& clock = gen.alloc(irt::dynamics_type::generator);
                param(clock)
                  .set_generator_ta(cfg.decision)
                  .reals[irt::generator_tag::value] = P::latency;
                connect(clock, 0, sim_w, 0);
                connect(clock, 0, sim_w, 1);
            }

            if (policy) {
                auto& real  = real_policy(cfg.actions_up[0],
                                          cfg.actions_down[0]);
                auto& count = counter_of_clients();

                connect(count, 0, real, 0);
                connect(count, 0, sim_w, 2 + policies.nb_pos);
                connect(sim_w, policies.up_pos, real, 2);
                connect(sim_w, policies.down_pos, real, 3);
                connect(real, 0, sim_w, 2 + policies.mode_pos);
                connect(sim_w, policies.up_pos, decisions, 0);

                if (cfg.halving)
                    connect(count, 0, *omega_pi_child, 0);
            } else {
                connect(sim_w, supervisor.mu_pos, queue,
                        irt::single_server_queue::x_rate);
                connect(sim_w, supervisor.mu_pos, decisions, 0);

                // n_B for the initial state of the projections.
                if (cfg.initial_clients) {
                    auto& count = counter_of_clients();
                    connect(count, 0, sim_w, 2 + supervisor.nb_pos);
                }
            }
        }

        ids.component_file_paths[compo_id].file = top_file;
        mod.files.read([&](const auto& fs, auto) {
            expect(mod.save(ids, fs, compo_id).has_value());
        });
        return compo_id;
    });
}

/// The measures of a replication on the environment.
struct closed_loop_result {
    irt::error_code error;
    bool            zeno         = false; //!< Stopped by the guard.
    double          failure_time = std::numeric_limits<double>::quiet_NaN();
    double          L            = 0; //!< Time mean of the number of clients.
    double          L_phase[3]   = { 0, 0, 0 }; //!< Before, during, after.
    double          frac_mu2     = 0;
    double          cost         = 0;
    double          U            = 0;
    int             switches     = 0;
    double          detect_up    = std::numeric_limits<double>::quiet_NaN();
    double          detect_down  = std::numeric_limits<double>::quiet_NaN();
    irt::i64        decisions    = 0;
    double          total_ms     = 0;
    irt::u64        steps        = 0;

    /// The choices of the policy agent by phase: the index of the threshold
    /// pair in the actions of the configuration.
    int choices[3][max_policies] = {};

    // The gradient Omega_theta.
    double   lambda_min       = std::numeric_limits<double>::quiet_NaN();
    double   lambda_max       = std::numeric_limits<double>::quiet_NaN();
    double   lambda_at_end    = std::numeric_limits<double>::quiet_NaN();
    double   first_negative_t = std::numeric_limits<double>::quiet_NaN();
    double   negative_before  = std::numeric_limits<double>::quiet_NaN();
    double   negative_after   = std::numeric_limits<double>::quiet_NaN();
    irt::i32 projections      = 0; //!< Active projections of C.
    double   theta_min        = std::numeric_limits<double>::quiet_NaN();
    double   theta_max        = std::numeric_limits<double>::quiet_NaN();

    /// After a failure of the wrapper: the error of the initialization of
    /// its sub-simulation, which the wrapper replaces by its own code.
    irt::error_code inner_error;

    // Omega_pi.
    double td_min = std::numeric_limits<double>::quiet_NaN();
    double td_end = std::numeric_limits<double>::quiet_NaN();

    /// The statistics of the wrapper.
    irt::embedded_simulation::statistics stats;
};

/// The name of the errors of the experiment.
static std::string error_name(const irt::error_code ec) noexcept
{
    using E = irt::simulation_errc;

    if (not ec)
        return {};

    std::string_view name = "?";
    if (ec.cat() == irt::category::simulation) {
        switch (static_cast<E>(ec.value())) {
        case E::ta_abnormal:
            name = "ta_abnormal";
            break;
        case E::hsm_output_overflow_error:
            name = "hsm_output_overflow_error";
            break;
        case E::hsm_run_to_completion_error:
            name = "hsm_run_to_completion_error";
            break;
        case E::simulation_wrapper_embedded_simulation_initialization_error:
            name = "simulation_wrapper_embedded_simulation_initialization_"
                   "error";
            break;
        case E::queue_ta_error:
            name = "queue_ta_error";
            break;
        default:
            break;
        }
    }

    return fmt::format("{}:{}:{}", irt::category_name(ec.cat()), ec.value(),
                       name);
}

/// The guards against a Zeno run: the steps and the wall clock.
struct closed_loop_guard {
    irt::u64 max_steps = 2'000'000u;
    double   max_ms    = 30'000.0;
};

static closed_loop_result run_closed_loop(
  closed_loop_model&        m,
  const closed_loop_config& cfg,
  const irt::u64            seed,
  const double              horizon,
  const closed_loop_guard   guard = {}) noexcept
{
    using P = closed_loop_parameters;

    closed_loop_result r;

    irt::project pj;
    m.mod.ids.read([&](const auto& ids, auto) {
        m.mod.files.read([&](const auto& fs, auto) {
            expect(fatal(pj.set(ids, fs, m.top).has_value()));
        });
    });

    // The replication: the seed of the environment and of the projections.
    pj.sim.srcs.seed = 0x9E3779B97F4A7C15ull * (seed + 1u);
    pj.sim.limits.set_bound(0, horizon);

    const auto begin   = std::chrono::steady_clock::now();
    const auto elapsed = [&]() {
        return std::chrono::duration<double, std::milli>(
                 std::chrono::steady_clock::now() - begin)
          .count();
    };

    if (auto ret = pj.simulation_init(m.mod); not ret) {
        r.error = ret.error();
        return r;
    }

    for (auto& embed : pj.sim.sims)
        embed.seed[0] = 0xBF58476D1CE4E5B9ull * (seed + 1u);

    const irt::single_server_queue* queue      = nullptr;
    const irt::counter*             decisions  = nullptr;
    const irt::hsm_wrapper*         real       = nullptr;
    const irt::hsm_wrapper*         gradient   = nullptr;
    const irt::hsm_wrapper*         clock      = nullptr;
    const irt::hsm_wrapper*         c_gradient = nullptr;

    for (const auto& mdl : pj.sim.models) {
        if (mdl.type == irt::dynamics_type::single_server_queue)
            queue = &irt::get_dyn<irt::single_server_queue>(mdl);
        if (mdl.type == irt::dynamics_type::counter)
            decisions = &irt::get_dyn<irt::counter>(mdl);
        if (mdl.type == irt::dynamics_type::hsm_wrapper) {
            const auto& w = irt::get_dyn<irt::hsm_wrapper>(mdl);
            if (w.exec.r2 == marker_real_policy)
                real = &w;
            else if (w.exec.i2 == marker_gradient)
                gradient = &w;
            else if (w.exec.i2 == marker_clock)
                clock = &w;
            else if (w.exec.i2 == marker_fusion)
                c_gradient = &w;
        }
    }
    expect(fatal(queue != nullptr));

    constexpr double phase_end[3] = { 500.0, 1000.0, 2000.0 };

    double t_prev        = 0;
    int    n_prev        = 0;
    double rate_prev     = queue->rate;
    double area          = 0;
    double area_phase[3] = { 0, 0, 0 };
    double time_mu2      = 0;
    double lambda_prev   = gradient     ? gradient->exec.r1
                           : c_gradient ? c_gradient->exec.r1
                                        : 0.0;

    const auto integrate = [&](const double t) noexcept {
        area += n_prev * (t - t_prev);
        if (rate_prev == P::mu2)
            time_mu2 += t - t_prev;

        auto a = t_prev;
        for (int p = 0; p < 3; ++p) {
            const auto lo = p == 0 ? 0.0 : phase_end[p - 1];
            const auto hi = std::min(phase_end[p], t);
            if (hi > a and a >= lo) {
                area_phase[p] += n_prev * (hi - a);
                a = hi;
            }
        }
    };

    const auto observe = [&](const double t) noexcept {
        if (gradient) {
            const auto l = gradient->exec.r1;
            r.lambda_min = std::isnan(r.lambda_min) ? l
                                                    : std::min(r.lambda_min, l);
            r.lambda_max = std::isnan(r.lambda_max) ? l
                                                    : std::max(r.lambda_max, l);
            if (std::isnan(r.first_negative_t) and l <= 0.0) {
                r.first_negative_t = t;
                r.negative_before  = lambda_prev;
                r.negative_after   = l;
            }
            lambda_prev     = l;
            r.lambda_at_end = l;
        }

        // grad_with_C: lambda_o goes out on port 1 (still in the buffer of
        // the messages after the transition), theta is r1.
        if (c_gradient) {
            const auto& e = c_gradient->exec;
            for (int k = 0; k < e.messages; ++k) {
                if (e.message_ports[k] != 1)
                    continue;
                const auto l = e.message_values[k];
                r.lambda_min = std::isnan(r.lambda_min)
                                 ? l
                                 : std::min(r.lambda_min, l);
                r.lambda_max = std::isnan(r.lambda_max)
                                 ? l
                                 : std::max(r.lambda_max, l);
                if (std::isnan(r.first_negative_t) and l <= 0.0) {
                    r.first_negative_t = t;
                    r.negative_before  = lambda_prev;
                    r.negative_after   = l;
                }
                lambda_prev     = l;
                r.lambda_at_end = l;
            }

            r.theta_min = std::isnan(r.theta_min) ? e.r1
                                                  : std::min(r.theta_min, e.r1);
            r.theta_max = std::isnan(r.theta_max) ? e.r1
                                                  : std::max(r.theta_max, e.r1);
        }

        if (clock) {
            const auto td = clock->exec.r1;
            r.td_min      = std::isnan(r.td_min) ? td : std::min(r.td_min, td);
            r.td_end      = td;
        }
    };

    observe(0.0);
    irt::i64 seen = 0;

    do {
        if (auto ret = pj.sim.run(); not ret) {
            r.error        = ret.error();
            r.failure_time = pj.sim.current_time();
            break;
        }

        ++r.steps;
        const auto t = std::min<double>(pj.sim.current_time(), horizon);
        integrate(t);
        t_prev = t;
        n_prev = queue->size;
        observe(t);

        if (decisions and decisions->event_number != seen) {
            seen = decisions->event_number;
            if (real) {
                const auto phase = t < 500.0 ? 0 : t < 1000.0 ? 1 : 2;
                const auto up    = real->exec.ports[1];
                const auto down  = real->exec.ports[0];
                for (std::size_t i = 0; i < cfg.actions_up.size(); ++i)
                    if (up == cfg.actions_up[i] and down == cfg.actions_down[i])
                        ++r.choices[phase][i];
            }
        }

        if (queue->rate != rate_prev) {
            ++r.switches;
            rate_prev = queue->rate;
        }

        if (std::isnan(r.detect_up) and t >= 500.0 and rate_prev == P::mu2)
            r.detect_up = t - 500.0;
        if (std::isnan(r.detect_down) and t >= 1000.0 and rate_prev == P::mu1)
            r.detect_down = t - 1000.0;

        if (r.steps >= guard.max_steps or elapsed() >= guard.max_ms) {
            r.zeno         = true;
            r.failure_time = pj.sim.current_time();
            break;
        }
    } while (not pj.sim.current_time_expired());

    r.total_ms = elapsed();

    const auto duration = t_prev;
    r.L                 = duration > 0 ? area / duration : 0;
    for (int p = 0; p < 3; ++p) {
        const auto lo = p == 0 ? 0.0 : phase_end[p - 1];
        const auto hi = std::min(phase_end[p], duration);
        r.L_phase[p]  = hi > lo ? area_phase[p] / (hi - lo)
                                : std::numeric_limits<double>::quiet_NaN();
    }
    r.frac_mu2 = duration > 0 ? time_mu2 / duration : 0;
    r.cost     = 3.0 * r.frac_mu2;
    r.U        = 0.6 * r.L + 0.4 * r.cost;

    if (decisions)
        r.decisions = decisions->event_number;
    if (c_gradient)
        r.projections = c_gradient->exec.i1;
    for (const auto& embed : pj.sim.sims)
        r.stats = embed.stats;

    // The original error: initialize again the first sub-simulation which
    // fails, with the parameters of the failed decision.
    if (r.error ==
        irt::error_code(
          irt::simulation_errc::
            simulation_wrapper_embedded_simulation_initialization_error)) {
        for (auto& embed : pj.sim.sims) {
            auto& sims = embed.embedded_sims.get<irt::simulation>();
            for (const auto sub : embed.embedded_sims) {
                auto& sub_sim = sims[get_index(sub)];
                if (auto ret = sub_sim.srcs.prepare(); not ret) {
                    r.inner_error = ret.error();
                    break;
                }
                if (auto ret = sub_sim.initialize(); not ret) {
                    r.inner_error = ret.error();
                    break;
                }
            }
        }
    }

    // A failed or stopped run is not finalized: its state can be invalid.
    if (not r.error and not r.zeno)
        (void)pj.sim.finalize();

    return r;
}

/// The regularized incomplete beta function I_x(a, b) (continued fraction
/// of Lentz).
static double incomplete_beta(const double a,
                              const double b,
                              const double x) noexcept
{
    if (x <= 0.0)
        return 0.0;
    if (x >= 1.0)
        return 1.0;

    const auto front = std::exp(std::lgamma(a + b) - std::lgamma(a) -
                                std::lgamma(b) + a * std::log(x) +
                                b * std::log1p(-x));

    if (x > (a + 1.0) / (a + b + 2.0))
        return 1.0 - incomplete_beta(b, a, 1.0 - x);

    constexpr double tiny = 1e-300;
    double           f = 1.0, c = 1.0, d = 0.0;
    for (int i = 0; i <= 400; ++i) {
        const int m         = i / 2;
        double    numerator = 0.0;
        if (i == 0)
            numerator = 1.0;
        else if (i % 2 == 0)
            numerator = (m * (b - m) * x) /
                        ((a + 2.0 * m - 1.0) * (a + 2.0 * m));
        else
            numerator = -((a + m) * (a + b + m) * x) /
                        ((a + 2.0 * m) * (a + 2.0 * m + 1.0));

        d = 1.0 + numerator * d;
        d = std::abs(d) < tiny ? tiny : d;
        d = 1.0 / d;
        c = 1.0 + numerator / c;
        c = std::abs(c) < tiny ? tiny : c;

        const auto cd = c * d;
        f *= cd;
        if (std::abs(1.0 - cd) < 1e-14)
            break;
    }

    return front * (f - 1.0) / a;
}

/// A paired comparison: the differences x - y without NaN.
struct paired_test {
    std::size_t n        = 0;
    double      mean     = 0;
    double      half     = 0; //!< Half width of the 95 % interval.
    int         wins     = 0; //!< x < y: x is better (U is minimized).
    int         losses   = 0;
    double      p_t      = 1; //!< Paired t test, two-sided.
    double      p_sign   = 1; //!< Exact sign test, two-sided, ties removed.
    double      p_t_holm = 1;
};

static paired_test compare(const std::vector<double>& x,
                           const std::vector<double>& y) noexcept
{
    paired_test         r;
    std::vector<double> d;
    for (std::size_t i = 0; i < std::min(x.size(), y.size()); ++i)
        if (not std::isnan(x[i]) and not std::isnan(y[i])) {
            d.push_back(x[i] - y[i]);
            r.wins += x[i] < y[i];
            r.losses += x[i] > y[i];
        }

    r.n = d.size();
    if (r.n < 2)
        return r;

    for (const auto v : d)
        r.mean += v / static_cast<double>(r.n);
    double sq = 0;
    for (const auto v : d)
        sq += (v - r.mean) * (v - r.mean);

    const auto nu = static_cast<double>(r.n - 1);
    const auto sd = std::sqrt(sq / nu);
    const auto se = sd / std::sqrt(static_cast<double>(r.n));

    // The quantile 0.975 of Student by bisection on the distribution.
    const auto p_two = [nu](const double t) {
        return incomplete_beta(nu / 2.0, 0.5, nu / (nu + t * t));
    };
    double lo = 0.0, hi = 50.0;
    for (int i = 0; i < 200; ++i) {
        const auto mid                = (lo + hi) / 2.0;
        (p_two(mid) > 0.05 ? lo : hi) = mid;
    }
    r.half = lo * se;
    r.p_t  = se > 0 ? p_two(std::abs(r.mean) / se) : 1.0;

    const auto n = r.wins + r.losses;
    const auto k = std::min(r.wins, r.losses);
    double     p = 0.0;
    for (int i = 0; i <= k; ++i)
        p += std::exp(std::lgamma(n + 1.0) - std::lgamma(i + 1.0) -
                      std::lgamma(n - i + 1.0) - n * std::log(2.0));
    r.p_sign = std::min(1.0, 2.0 * p);

    return r;
}

/// Holm-Bonferroni on the p values of the t tests.
static void holm(std::vector<paired_test>& tests) noexcept
{
    std::vector<std::size_t> order(tests.size());
    for (std::size_t i = 0; i < order.size(); ++i)
        order[i] = i;
    std::sort(order.begin(), order.end(),
              [&](auto a, auto b) { return tests[a].p_t < tests[b].p_t; });

    double running = 0.0;
    for (std::size_t j = 0; j < order.size(); ++j) {
        const auto m = static_cast<double>(order.size() - j);
        running = std::max(running, std::min(1.0, m * tests[order[j]].p_t));
        tests[order[j]].p_t_holm = running;
    }
}

/// The mean, the standard deviation and the maximum of the durations of the
/// decisions of a wrapper, in ms.
struct decision_times {
    double n   = 0;
    double sum = 0; //!< ns
    double sq  = 0; //!< ns^2
    double max = 0; //!< ns

    void add(const irt::embedded_simulation::statistics& s) noexcept
    {
        n += static_cast<double>(s.decisions);
        sum += static_cast<double>(s.decision_mark);
        sq += s.decision_sq_ns;
        max = std::max(max, static_cast<double>(s.decision_max_ns));
    }

    double mean_ms() const noexcept
    {
        return n > 0 ? sum / n / 1e6 : std::nan("");
    }

    double sd_ms() const noexcept
    {
        return n > 1
                 ? std::sqrt(std::max(0.0, (sq - sum * sum / n) / (n - 1.0))) /
                     1e6
                 : std::nan("");
    }

    double max_ms() const noexcept { return n > 0 ? max / 1e6 : std::nan(""); }
};

int main(int argc, const char* argv[])
{
#if defined(IRRITATOR_ENABLE_DEBUG)
    irt::on_error_callback = irt::debug::breakpoint;
#endif

    // A name runs only this test.
    if (argc > 1)
        cfg<override> = { .filter = argv[1] };

    "simulation_wrapper_lambda_injection"_test = [] {
        const auto temp_path = irt::temp_path_with_unlink{
            "lambda_injection"sv
        };

        expect(fatal(temp_path.success()));

        irt::modeling          mod;
        irt::registred_path_id reg_id{ 0 };
        irt::dir_path_id       dir_id{ 0 };
        irt::file_path_id      gen_component_file_id{ 0 };
        irt::file_path_id      project_file_id{ 0 };
        irt::file_path_id      simulation_component_file_id{ 0 };
        irt::file_path_id      simulation_wrapper_file_id{ 0 };

        mod.files.write([&](auto& fs) {
            reg_id                              = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.c_str();

            dir_id                          = fs.alloc_dir(reg_id);
            fs.dir_paths.get(dir_id).parent = reg_id;
            fs.dir_paths.get(dir_id).path   = "test-lambda-injection";

            fs.create_directories(reg_id);
            fs.create_directories(dir_id);

            expect(fatal(fs.file_paths.can_alloc(3)));

            gen_component_file_id = fs.alloc_file(
              dir_id, "gen-compo.irt", irt::file_type::component_file);
            project_file_id = fs.alloc_file(dir_id, "project.pirt",
                                            irt::file_type::project_file);
        });

        // ---- LEVEL 1: gen_compo -- SAME as before, mu fixed to 2.0 only ----
        const auto gen_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_generic_component();
            auto& compo    = ids.components[compo_id];
            auto& gen      = ids.generic_components.get(compo.id.generic_id);

            auto& arrivals   = gen.alloc(irt::dynamics_type::generator);
            auto& service    = gen.alloc(irt::dynamics_type::queue);
            auto& throughput = gen.alloc(irt::dynamics_type::counter);

            arrivals.flags   = irt::child_flags::configurable;
            service.flags    = irt::child_flags::configurable;
            throughput.flags = irt::child_flags::observable;

            const auto arrivals_id   = gen.children.get_id(arrivals);
            const auto service_id    = gen.children.get_id(service);
            const auto throughput_id = gen.children.get_id(throughput);

            gen.children_names[arrivals_id]   = "lambda";
            gen.children_names[service_id]    = "mu";
            gen.children_names[throughput_id] = "throughput";

            // Modelling-time default period = 1.0 (should be overridden
            // to 3.0 by the x[2] injection at Level 3, IF injection works).
            gen.children_parameters[arrivals_id].set_generator_ta(1.0);
            gen.children_parameters[arrivals_id].reals[1] = 1.0;

            gen.children_parameters[service_id].set_queue(2.0);

            (void)gen.connect(arrivals, { .model = 0 }, service,
                              { .model = 0 });
            (void)gen.connect(service, { .model = 0 }, throughput,
                              { .model = 0 });

            ids.component_file_paths[compo_id].file = gen_component_file_id;
            mod.files.read([&](const auto& fs, auto) {
                expect(mod.save(ids, fs, compo_id).has_value());
            });
            return compo_id;
        });

        mod.ids.write([&](auto& ids) {
            mod.files.write([&](auto& fs) {
                irt::project pj;
                pj.project_file = project_file_id;
                pj.sim.limits.set_bound(0, 20);
                expect(pj.set(ids, fs, gen_compo).has_value());
                expect(pj.save(fs, ids).has_value());
            });
        });

        expect(fatal(mod.fill_components().has_value()));

        // ---- LEVEL 2: sim_compo -- mu = fixed{2.0} (single branch),
        //      lambda = single{1.0} (the modelling-time default) ----
        simulation_component_file_id = mod.files.write([&](auto& fs) {
            return fs.alloc_file(dir_id, "sim-compo.irt",
                                 irt::file_type::component_file);
        });

        const auto sim_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_sim_component();
            auto& compo    = ids.components[compo_id];
            auto& sim      = ids.sim_components.get(compo.id.sim_id);

            mod.files.read([&](const auto& fs, auto) {
                auto exp_pj = irt::project::load(fs, ids, project_file_id);
                expect(fatal(exp_pj.has_value()));
                expect(fatal(sim.assign(std::move(*exp_pj)).has_value()));
            });

            expect(fatal(eq(sim.factors.size(), 2u)));

            auto mu_id     = irt::factor_id{ 0 };
            auto lambda_id = irt::factor_id{ 0 };

            const auto& names = sim.factors.template get<irt::name_str>();
            for (const auto fid : sim.factors) {
                if (names[fid] == "mu")
                    mu_id = fid;
                if (names[fid] == "lambda")
                    lambda_id = fid;
            }

            sim.factors.template get<irt::factor_type>(
              mu_id)              = irt::factor_type::fixed;
            const auto mu_factors = std::array<irt::real, 1>{ 2.0 };
            sim.factors.template get<irt::fixed_factor>(mu_id).values.assign(
              mu_factors.begin(), mu_factors.end());

            sim.factors.template get<irt::factor_type>(
              lambda_id) = irt::factor_type::single;
            sim.factors.template get<irt::single_factor>(lambda_id).value = 1.0;

            const auto throughput_id = [&]() {
                for (const auto sid : sim.selections)
                    if (sim.selections.template get<irt::name_str>(sid) ==
                        "default")
                        return sid;
                return *sim.selections.begin();
            }();

            sim.selections.template get<irt::name_str>(
              throughput_id) = "throughput";
            sim.selections.template get<irt::criteria_type>(
              throughput_id) = irt::criteria_type::max;

            sim.objective.method = irt::optimization_method::simple;
            sim.objective.type   = irt::optimization_type::maximize;
            sim.objective.simple_params.primary = throughput_id;

            sim.file_id = project_file_id;
            ids.component_file_paths[compo_id]
              .file = simulation_component_file_id;

            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(mod.save(ids, fs, compo_id).has_value()));
            });

            return compo_id;
        });

        expect(fatal(mod.fill_components().has_value()));

        // ---- LEVEL 3: sim_wrapper_compo -- WITH the x[2] lambda injection
        // ----
        simulation_wrapper_file_id = mod.files.write([&](auto& fs) {
            return fs.alloc_file(dir_id, "sim-wrapper.irt",
                                 irt::file_type::component_file);
        });

        const auto sim_wrapper_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_generic_component();
            auto& compo    = ids.components[compo_id];
            auto& gen      = ids.generic_components.get(compo.id.generic_id);

            auto& cst_init   = gen.alloc(irt::dynamics_type::constant);
            auto& cst_run    = gen.alloc(irt::dynamics_type::constant);
            auto& cst_lambda = gen.alloc(
              irt::dynamics_type::constant); // injects x[2]
            auto& sim_w = gen.alloc(irt::dynamics_type::simulation_wrapper);
            auto& throughput = gen.alloc(irt::dynamics_type::counter);

            cst_init.flags   = irt::child_flags::configurable;
            cst_run.flags    = irt::child_flags::configurable;
            cst_lambda.flags = irt::child_flags::configurable;
            throughput.flags = irt::child_flags::observable;

            const auto cst_init_id   = gen.children.get_id(cst_init);
            const auto cst_run_id    = gen.children.get_id(cst_run);
            const auto cst_lambda_id = gen.children.get_id(cst_lambda);
            const auto sim_w_id      = gen.children.get_id(sim_w);

            gen.children_names[cst_init_id]   = "init";
            gen.children_names[cst_run_id]    = "run";
            gen.children_names[cst_lambda_id] = "lambda-override";
            gen.children_names[sim_w_id]      = "psi-delta";

            gen.children_parameters[cst_init_id].set_constant(0.0, 0.0);
            gen.children_parameters[cst_run_id].set_constant(0.0, 1.0);
            // Override lambda's period to 3.0 (vs. the modelling-time
            // default of 1.0 set in sim_compo above).
            gen.children_parameters[cst_lambda_id].set_constant(3.0, 0.5);

            gen.children_parameters[sim_w_id]
              .integers[irt::simulation_wrapper_tag::run] = ordinal(
              irt::simulation_wrapper::run_type::complete);
            gen.children_parameters[sim_w_id]
              .integers[irt::simulation_wrapper_tag::id] = ordinal(sim_compo);

            expect(gen.connect(cst_init, { .model = 0 }, sim_w, { .model = 0 })
                     .has_value()); // x[0] init
            expect(gen.connect(cst_run, { .model = 0 }, sim_w, { .model = 1 })
                     .has_value()); // x[1] run
            expect(
              gen.connect(cst_lambda, { .model = 0 }, sim_w, { .model = 2 })
                .has_value()); // x[2] lambda

            expect(
              gen.connect(sim_w, { .model = 0 }, throughput, { .model = 0 })
                .has_value()); // y[0]=throughput

            ids.component_file_paths[compo_id]
              .file = simulation_wrapper_file_id;
            mod.files.read([&](const auto& fs, auto) {
                expect(mod.save(ids, fs, compo_id).has_value());
            });
            return compo_id;
        });

        // ---- Run and check ----
        irt::project pj;
        mod.ids.read([&](const auto& ids, auto) {
            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(pj.set(ids, fs, sim_wrapper_compo).has_value()));
            });
        });

        pj.sim.limits.set_bound(0, 21);
        expect(pj.simulation_init(mod).has_value());

        do {
            expect(pj.sim.run().has_value());
        } while (not pj.sim.current_time_expired());

        expect(pj.sim.finalize().has_value());

        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::counter) {
                const auto& cpt = irt::get_dyn<irt::counter>(mdl);
                fmt::print("throughput: events={} last={}\n", cpt.event_number,
                           cpt.last_value);
                // ~6-7 events if injection works (period 3.0 over horizon 20)
                // ~20 events if injection is ignored (period 1.0, the
                // modelling-time default)
            }
        }
    };

    "simulation_wrapper_single_server_queue_selects_mu"_test = [] {
        const auto temp_path = irt::temp_path_with_unlink{
            "single_server_queue"sv
        };

        expect(fatal(temp_path.success()));

        irt::modeling          mod;
        irt::registred_path_id reg_id{ 0 };
        irt::dir_path_id       dir_id{ 0 };
        irt::file_path_id      gen_component_file_id{ 0 };
        irt::file_path_id      project_file_id{ 0 };
        irt::file_path_id      simulation_component_file_id{ 0 };
        irt::file_path_id      simulation_wrapper_file_id{ 0 };

        mod.files.write([&](auto& fs) {
            reg_id                              = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.c_str();

            dir_id                          = fs.alloc_dir(reg_id);
            fs.dir_paths.get(dir_id).parent = reg_id;
            fs.dir_paths.get(dir_id).path   = "test-single-server-queue";

            fs.create_directories(reg_id);
            fs.create_directories(dir_id);

            expect(fatal(fs.file_paths.can_alloc(3)));

            gen_component_file_id = fs.alloc_file(
              dir_id, "gen-compo.irt", irt::file_type::component_file);
            project_file_id = fs.alloc_file(dir_id, "project.pirt",
                                            irt::file_type::project_file);
        });

        // ---- LEVEL 1: arrivals -> single server queue -> throughput. The
        // service is Exp(1) divided by the rate of the queue: Exp(mu).
        const auto gen_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_generic_component();
            auto& compo    = ids.components[compo_id];
            auto& gen      = ids.generic_components.get(compo.id.generic_id);

            compo.srcs.data.reserve(1);
            auto& rnd              = compo.srcs.alloc_random_source("service");
            rnd.type               = irt::distribution_type::exponential;
            rnd.reals[0]           = 1.0;
            const auto service_src = *compo.srcs.data.begin();

            auto& arrivals = gen.alloc(irt::dynamics_type::generator);
            auto& service  = gen.alloc(irt::dynamics_type::single_server_queue);
            auto& throughput = gen.alloc(irt::dynamics_type::counter);

            arrivals.flags   = irt::child_flags::configurable;
            service.flags    = irt::child_flags::configurable;
            throughput.flags = irt::child_flags::observable;

            const auto arrivals_id   = gen.children.get_id(arrivals);
            const auto service_id    = gen.children.get_id(service);
            const auto throughput_id = gen.children.get_id(throughput);

            gen.children_names[arrivals_id]   = "lambda";
            gen.children_names[service_id]    = "mu";
            gen.children_names[throughput_id] = "throughput";

            // The first real of the generator is its period: the factor
            // lambda gives deterministic arrivals of period 1 / lambda.
            gen.children_parameters[arrivals_id].set_generator_ta(1.0);
            gen.children_parameters[service_id]
              .set_single_server_queue_ta(service_src)
              .set_single_server_queue_rate(1.0);

            (void)gen.connect(arrivals, { .model = 0 }, service,
                              { .model = 0 });
            (void)gen.connect(service, { .model = 0 }, throughput,
                              { .model = 0 });

            ids.component_file_paths[compo_id].file = gen_component_file_id;
            mod.files.read([&](const auto& fs, auto) {
                expect(mod.save(ids, fs, compo_id).has_value());
            });
            return compo_id;
        });

        mod.ids.write([&](auto& ids) {
            mod.files.write([&](auto& fs) {
                irt::project pj;
                pj.project_file = project_file_id;
                pj.sim.limits.set_bound(0, 2000);
                expect(pj.set(ids, fs, gen_compo).has_value());
                expect(pj.save(fs, ids).has_value());
            });
        });

        expect(fatal(mod.fill_components().has_value()));

        // ---- LEVEL 2: mu = fixed{0.6, 1.2}, lambda = single{1.0} replaced by
        // the injection, selection: the maximal throughput.
        simulation_component_file_id = mod.files.write([&](auto& fs) {
            return fs.alloc_file(dir_id, "sim-compo.irt",
                                 irt::file_type::component_file);
        });

        int mu_pos     = -1;
        int lambda_pos = -1;

        const auto sim_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_sim_component();
            auto& compo    = ids.components[compo_id];
            auto& sim      = ids.sim_components.get(compo.id.sim_id);

            mod.files.read([&](const auto& fs, auto) {
                auto exp_pj = irt::project::load(fs, ids, project_file_id);
                expect(fatal(exp_pj.has_value()));
                expect(fatal(sim.assign(std::move(*exp_pj)).has_value()));
            });

            expect(fatal(eq(sim.factors.size(), 2u)));

            auto mu_id     = irt::factor_id{ 0 };
            auto lambda_id = irt::factor_id{ 0 };

            // The ports of the wrapper follow the order of the factors.
            const auto& names = sim.factors.template get<irt::name_str>();
            int         pos   = 0;
            for (const auto fid : sim.factors) {
                if (names[fid] == "mu") {
                    mu_id  = fid;
                    mu_pos = pos;
                }
                if (names[fid] == "lambda") {
                    lambda_id  = fid;
                    lambda_pos = pos;
                }
                ++pos;
            }

            expect(fatal(mu_pos >= 0 and lambda_pos >= 0));

            sim.factors.template get<irt::factor_type>(
              mu_id)              = irt::factor_type::fixed;
            const auto mu_factors = std::array<irt::real, 2>{ 0.6, 1.2 };
            sim.factors.template get<irt::fixed_factor>(mu_id).values.assign(
              mu_factors.begin(), mu_factors.end());

            sim.factors.template get<irt::factor_type>(
              lambda_id) = irt::factor_type::single;
            sim.factors.template get<irt::single_factor>(lambda_id).value = 1.0;

            const auto throughput_id = [&]() {
                for (const auto sid : sim.selections)
                    if (sim.selections.template get<irt::name_str>(sid) ==
                        "default")
                        return sid;
                return *sim.selections.begin();
            }();

            sim.selections.template get<irt::name_str>(
              throughput_id) = "throughput";
            sim.selections.template get<irt::criteria_type>(
              throughput_id) = irt::criteria_type::max;

            sim.objective.method = irt::optimization_method::simple;
            sim.objective.type   = irt::optimization_type::maximize;
            sim.objective.simple_params.primary = throughput_id;

            sim.file_id = project_file_id;
            ids.component_file_paths[compo_id]
              .file = simulation_component_file_id;

            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(mod.save(ids, fs, compo_id).has_value()));
            });

            return compo_id;
        });

        expect(fatal(mod.fill_components().has_value()));

        // ---- LEVEL 3: the wrapper with lambda = 0.8 injected as the period
        // 1 / 0.8 = 1.25, a counter reads the selected mu.
        simulation_wrapper_file_id = mod.files.write([&](auto& fs) {
            return fs.alloc_file(dir_id, "sim-wrapper.irt",
                                 irt::file_type::component_file);
        });

        const auto sim_wrapper_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_generic_component();
            auto& compo    = ids.components[compo_id];
            auto& gen      = ids.generic_components.get(compo.id.generic_id);

            auto& cst_init   = gen.alloc(irt::dynamics_type::constant);
            auto& cst_run    = gen.alloc(irt::dynamics_type::constant);
            auto& cst_lambda = gen.alloc(irt::dynamics_type::constant);
            auto& sim_w = gen.alloc(irt::dynamics_type::simulation_wrapper);
            auto& selected_mu = gen.alloc(irt::dynamics_type::counter);

            cst_init.flags   = irt::child_flags::configurable;
            cst_run.flags    = irt::child_flags::configurable;
            cst_lambda.flags = irt::child_flags::configurable;

            const auto cst_init_id    = gen.children.get_id(cst_init);
            const auto cst_run_id     = gen.children.get_id(cst_run);
            const auto cst_lambda_id  = gen.children.get_id(cst_lambda);
            const auto sim_w_id       = gen.children.get_id(sim_w);
            const auto selected_mu_id = gen.children.get_id(selected_mu);

            gen.children_names[cst_init_id]    = "init";
            gen.children_names[cst_run_id]     = "run";
            gen.children_names[cst_lambda_id]  = "lambda-burst";
            gen.children_names[sim_w_id]       = "psi-delta";
            gen.children_names[selected_mu_id] = "selected-mu";

            gen.children_parameters[cst_init_id].set_constant(0.0, 0.0);
            gen.children_parameters[cst_run_id].set_constant(0.0, 1.0);
            gen.children_parameters[cst_lambda_id].set_constant(1.0 / 0.8, 0.5);

            gen.children_parameters[sim_w_id]
              .integers[irt::simulation_wrapper_tag::run] = ordinal(
              irt::simulation_wrapper::run_type::complete);
            gen.children_parameters[sim_w_id]
              .integers[irt::simulation_wrapper_tag::id] = ordinal(sim_compo);

            expect(gen.connect(cst_init, { .model = 0 }, sim_w, { .model = 0 })
                     .has_value());
            expect(gen.connect(cst_run, { .model = 0 }, sim_w, { .model = 1 })
                     .has_value());
            expect(gen
                     .connect(cst_lambda, { .model = 0 }, sim_w,
                              { .model = 2 + lambda_pos })
                     .has_value());
            expect(gen
                     .connect(sim_w, { .model = mu_pos }, selected_mu,
                              { .model = 0 })
                     .has_value());

            ids.component_file_paths[compo_id]
              .file = simulation_wrapper_file_id;
            mod.files.read([&](const auto& fs, auto) {
                expect(mod.save(ids, fs, compo_id).has_value());
            });
            return compo_id;
        });

        irt::project pj;
        mod.ids.read([&](const auto& ids, auto) {
            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(pj.set(ids, fs, sim_wrapper_compo).has_value()));
            });
        });

        pj.sim.limits.set_bound(0, 21);
        expect(fatal(pj.simulation_init(mod).has_value()));

        do {
            expect(fatal(pj.sim.run().has_value()));
        } while (not pj.sim.current_time_expired());

        expect(pj.sim.finalize().has_value());

        auto found = 0;
        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::counter) {
                const auto& cpt = irt::get_dyn<irt::counter>(mdl);
                fmt::print("single server queue, lambda = 0.8: selected mu = "
                           "{} ({} message)\n",
                           cpt.last_value, cpt.event_number);

                // mu = 0.6 < lambda: the queue saturates and its throughput
                // is mu. mu = 1.2 serves all the arrivals.
                expect(eq(cpt.event_number, 1));
                expect(eq(cpt.last_value, 1.2));
                ++found;
            }
        }
        expect(eq(found, 1));
    };

    "omega_b_to_delta_integration"_test = [] {
        const auto temp_path = irt::temp_path_with_unlink{ "omega_b"sv };
        expect(fatal(temp_path.success()));

        irt::modeling          mod;
        irt::registred_path_id reg_id{ 0 };
        irt::dir_path_id       dir_id{ 0 };
        irt::file_path_id      gen_component_file_id{ 0 };
        irt::file_path_id      project_file_id{ 0 };
        irt::file_path_id      simulation_component_file_id{ 0 };
        irt::file_path_id      hsm_component_file_id{ 0 };
        irt::file_path_id      simulation_wrapper_file_id{ 0 };

        mod.files.write([&](auto& fs) {
            reg_id                              = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.c_str();

            dir_id                          = fs.alloc_dir(reg_id);
            fs.dir_paths.get(dir_id).parent = reg_id;
            fs.dir_paths.get(dir_id).path   = "test-omega-b-integration";

            fs.create_directories(reg_id);
            fs.create_directories(dir_id);

            expect(fatal(fs.file_paths.can_alloc(5)));

            gen_component_file_id = fs.alloc_file(
              dir_id, "gen-compo.irt", irt::file_type::component_file);
            project_file_id = fs.alloc_file(dir_id, "project.pirt",
                                            irt::file_type::project_file);
        });

        // -----------------------------------------------------------
        // LEVEL 1 -- M_sim(theta): generator("lambda") -> queue("mu")
        //            -> counter("throughput")   [unchanged pattern]
        // -----------------------------------------------------------
        const auto gen_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_generic_component();
            auto& compo    = ids.components[compo_id];
            auto& gen      = ids.generic_components.get(compo.id.generic_id);

            auto& arrivals   = gen.alloc(irt::dynamics_type::generator);
            auto& service    = gen.alloc(irt::dynamics_type::queue);
            auto& throughput = gen.alloc(irt::dynamics_type::counter);

            arrivals.flags   = irt::child_flags::configurable;
            service.flags    = irt::child_flags::configurable;
            throughput.flags = irt::child_flags::observable;

            const auto arrivals_id   = gen.children.get_id(arrivals);
            const auto service_id    = gen.children.get_id(service);
            const auto throughput_id = gen.children.get_id(throughput);

            gen.children_names[arrivals_id]   = "lambda";
            gen.children_names[service_id]    = "mu";
            gen.children_names[throughput_id] = "throughput";

            // Modelling-time default period = 1.0. Level 4 (Omega_B) is
            // expected to override this via the "lambda" factor before
            // each deliberation episode.
            gen.children_parameters[arrivals_id].set_generator_ta(1.0);
            gen.children_parameters[arrivals_id].reals[1] = 1.0;

            gen.children_parameters[service_id].set_queue(2.0);

            expect(fatal(
              gen.connect(arrivals, { .model = 0 }, service, { .model = 0 })
                .has_value()));
            expect(fatal(
              gen.connect(service, { .model = 0 }, throughput, { .model = 0 })
                .has_value()));

            ids.component_file_paths[compo_id].file = gen_component_file_id;
            mod.files.read([&](const auto& fs, auto) {
                expect(mod.save(ids, fs, compo_id).has_value());
            });
            return compo_id;
        });

        mod.ids.write([&](auto& ids) {
            mod.files.write([&](auto& fs) {
                irt::project pj;
                pj.project_file = project_file_id;
                pj.sim.limits.set_bound(0, 20);
                expect(pj.set(ids, fs, gen_compo).has_value());
                expect(pj.save(fs, ids).has_value());
            });
        });

        expect(fatal(mod.fill_components().has_value()));

        // -----------------------------------------------------------
        // LEVEL 2 -- the plan: mu fixed to a single branch (2.0),
        //            lambda left single{1.0} (the modelling-time
        //            default, to be overridden dynamically)
        // -----------------------------------------------------------
        simulation_component_file_id = mod.files.write([&](auto& fs) {
            return fs.alloc_file(dir_id, "sim-compo.irt",
                                 irt::file_type::component_file);
        });

        const auto sim_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_sim_component();
            auto& compo    = ids.components[compo_id];
            auto& sim      = ids.sim_components.get(compo.id.sim_id);

            mod.files.read([&](const auto& fs, auto) {
                auto exp_pj = irt::project::load(fs, ids, project_file_id);
                expect(fatal(exp_pj.has_value()));
                expect(fatal(sim.assign(std::move(*exp_pj)).has_value()));
            });

            expect(fatal(eq(sim.factors.size(), 2u)));

            auto mu_id     = irt::factor_id{ 0 };
            auto lambda_id = irt::factor_id{ 0 };

            const auto& names = sim.factors.template get<irt::name_str>();
            for (const auto fid : sim.factors) {
                if (names[fid] == "mu")
                    mu_id = fid;
                if (names[fid] == "lambda")
                    lambda_id = fid;
            }

            sim.factors.template get<irt::factor_type>(
              mu_id)              = irt::factor_type::fixed;
            const auto mu_factors = std::array<irt::real, 1>{ 2.0 };
            sim.factors.template get<irt::fixed_factor>(mu_id).values.assign(
              mu_factors.begin(), mu_factors.end());

            sim.factors.template get<irt::factor_type>(
              lambda_id) = irt::factor_type::single;
            sim.factors.template get<irt::single_factor>(lambda_id).value = 1.0;

            const auto throughput_id = [&]() {
                for (const auto sid : sim.selections)
                    if (sim.selections.template get<irt::name_str>(sid) ==
                        "default")
                        return sid;
                return *sim.selections.begin();
            }();

            sim.selections.template get<irt::name_str>(
              throughput_id) = "throughput";
            sim.selections.template get<irt::criteria_type>(
              throughput_id) = irt::criteria_type::max;

            sim.objective.method = irt::optimization_method::simple;
            sim.objective.type   = irt::optimization_type::maximize;
            sim.objective.simple_params.primary = throughput_id;

            sim.file_id = project_file_id;
            ids.component_file_paths[compo_id]
              .file = simulation_component_file_id;

            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(mod.save(ids, fs, compo_id).has_value()));
            });
            return compo_id;
        });

        expect(fatal(mod.fill_components().has_value()));

        // -----------------------------------------------------------
        // LEVEL 4 -- Omega_B: the validated 6-state revision chain,
        //            built at the modelling layer this time.
        // -----------------------------------------------------------
        hsm_component_file_id = mod.files.write([&](auto& fs) {
            return fs.alloc_file(dir_id, "omega-b.irt",
                                 irt::file_type::component_file);
        });

        const auto hsm_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_hsm_component();
            auto& compo    = ids.components[compo_id];
            auto& hsm_c    = ids.hsm_components.get(compo.id.hsm_id);
            auto& machine  = hsm_c.machine;

            using var = irt::hierarchical_state_machine::variable;

            machine.constants[0] = 0.1f;  // +epsilon_0
            machine.constants[1] = 1.0f;  // seed lambda_hat (matches sim_compo
                                          // default)
            machine.constants[2] = -0.1f; // -epsilon_0

            expect(!!machine.set_state(
              0u, irt::hierarchical_state_machine::invalid_state_id, 1u));
            machine.states[0u].enter_action.set_affect(var::var_r1,
                                                       var::hsm_constant_1);

            expect(!!machine.set_state(1u, 0u));
            machine.states[1u].condition.set(0b1100u,
                                             0b1100u); // port_0 & port_1
            machine.states[1u].if_transition = 2u;

            expect(!!machine.set_state(2u, 0u));
            machine.states[2u].enter_action.set_affect(var::var_r2,
                                                       var::port_1);
            machine.states[2u].exit_action.set_minus(var::var_r2, var::var_r1);
            machine.states[2u].if_transition = 3u;

            expect(!!machine.set_state(3u, 0u));
            machine.states[3u].condition.set_greater(var::var_r2,
                                                     var::hsm_constant_0);
            machine.states[3u].if_transition   = 5u;
            machine.states[3u].else_transition = 4u;

            expect(!!machine.set_state(4u, 0u));
            machine.states[4u].condition.set_less(var::var_r2,
                                                  var::hsm_constant_2);
            machine.states[4u].if_transition   = 5u;
            machine.states[4u].else_transition = 1u;

            expect(!!machine.set_state(5u, 0u));
            machine.states[5u].enter_action.set_plus(var::var_r1, var::var_r2);
            machine.states[5u].exit_action.set_output(var::port_0, var::var_r1);
            machine.states[5u].if_transition = 1u;

            ids.component_file_paths[compo_id].file = hsm_component_file_id;
            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(mod.save(ids, fs, compo_id).has_value()));
            });
            return compo_id;
        });

        // -----------------------------------------------------------
        // LEVEL 3 -- Psi + Delta, WITH Omega_B feeding x[2] (lambda)
        // -----------------------------------------------------------
        simulation_wrapper_file_id = mod.files.write([&](auto& fs) {
            return fs.alloc_file(dir_id, "sim-wrapper.irt",
                                 irt::file_type::component_file);
        });

        const auto sim_wrapper_compo = mod.ids.write([&](auto& ids) {
            auto  compo_id = ids.alloc_generic_component();
            auto& compo    = ids.components[compo_id];
            auto& gen      = ids.generic_components.get(compo.id.generic_id);

            auto& cst_init = gen.alloc(irt::dynamics_type::constant);
            auto& cst_obs  = gen.alloc(irt::dynamics_type::constant);
            auto& cst_run  = gen.alloc(irt::dynamics_type::constant);
            auto& hsmw     = gen.alloc(irt::dynamics_type::hsm_wrapper);
            auto& sim_w    = gen.alloc(irt::dynamics_type::simulation_wrapper);

            auto& best_throughput = gen.alloc(irt::dynamics_type::counter);
            auto& win_lambda      = gen.alloc(irt::dynamics_type::counter);

            cst_init.flags        = irt::child_flags::configurable;
            cst_obs.flags         = irt::child_flags::configurable;
            cst_run.flags         = irt::child_flags::configurable;
            best_throughput.flags = irt::child_flags::observable;
            win_lambda.flags      = irt::child_flags::observable;

            const auto cst_init_id = gen.children.get_id(cst_init);
            const auto cst_obs_id  = gen.children.get_id(cst_obs);
            const auto cst_run_id  = gen.children.get_id(cst_run);
            const auto hsmw_id     = gen.children.get_id(hsmw);
            const auto sim_w_id    = gen.children.get_id(sim_w);

            gen.children_names[cst_init_id] = "init";
            gen.children_names[cst_obs_id]  = "observation";
            gen.children_names[cst_run_id]  = "run";
            gen.children_names[hsmw_id]     = "omega-b";
            gen.children_names[sim_w_id]    = "psi-delta";

            // init at t=0.
            gen.children_parameters[cst_init_id].set_constant(0.0, 0.0);

            // A single observation, value=4.0, at t=0: error = 4.0 - 1.0
            // (seed) = +3.0, well above epsilon_0=0.1 -> expect a positive
            // revision to lambda_hat = 4.0.
            gen.children_parameters[cst_obs_id].set_constant(4.0, 0.0);

            // run at t=2.0, comfortably after the HSM's internal cascade
            // and the injection into x[2] are expected to have settled
            // (same safety margin principle as the validated init/run
            // separation).
            gen.children_parameters[cst_run_id].set_constant(0.0, 2.0);

            gen.children_parameters[hsmw_id].set_hsm_wrapper(
              ordinal(hsm_compo));
            // TODO(verify): confirmed only at the simulation layer
            // (ordinal(sim.hsms.get_id(hsm))); the modelling-layer argument
            // is inferred by analogy with simulation_wrapper_tag::id.

            gen.children_parameters[sim_w_id]
              .integers[irt::simulation_wrapper_tag::run] = ordinal(
              irt::simulation_wrapper::run_type::complete);
            gen.children_parameters[sim_w_id]
              .integers[irt::simulation_wrapper_tag::id] = ordinal(sim_compo);

            // Wiring:
            expect(
              fatal(gen.connect(cst_init, { .model = 0 }, sim_w, { .model = 0 })
                      .has_value())); // x[0] init
            expect(
              fatal(gen.connect(cst_run, { .model = 0 }, sim_w, { .model = 1 })
                      .has_value())); // x[1] run

            // Observation dual-wired into hsmw (confirmed pattern).
            expect(
              fatal(gen.connect(cst_obs, { .model = 0 }, hsmw, { .model = 0 })
                      .has_value()));
            expect(
              fatal(gen.connect(cst_obs, { .model = 0 }, hsmw, { .model = 1 })
                      .has_value()));

            // Omega_B's revised belief feeds the lambda factor.
            expect(
              fatal(gen.connect(hsmw, { .model = 0 }, sim_w, { .model = 2 })
                      .has_value())); // x[2] lambda

            // Outputs: throughput (selection) and winning lambda (factor).
            expect(fatal(
              gen
                .connect(sim_w, { .model = 0 }, best_throughput, { .model = 0 })
                .has_value()));
            expect(fatal(
              gen.connect(sim_w, { .model = 1 }, win_lambda, { .model = 0 })
                .has_value()));

            ids.component_file_paths[compo_id]
              .file = simulation_wrapper_file_id;
            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(mod.save(ids, fs, compo_id).has_value()));
            });
            return compo_id;
        });

        // -----------------------------------------------------------
        // Run and check
        // -----------------------------------------------------------
        irt::project pj;
        mod.ids.read([&](const auto& ids, auto) {
            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(pj.set(ids, fs, sim_wrapper_compo).has_value()));
            });
        });

        pj.sim.limits.set_bound(0, 22);
        expect(pj.simulation_init(mod).has_value());

        do {
            expect(pj.sim.run().has_value());
        } while (not pj.sim.current_time_expired());

        expect(pj.sim.finalize().has_value());

        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::counter) {
                const auto& cpt = irt::get_dyn<irt::counter>(mdl);
                fmt::print("counter[{:6}]: events={:6} last={:8}\n",
                           irt::get_index(pj.sim.models.get_id(mdl)),
                           cpt.event_number, cpt.last_value);
                // win_lambda: expect last close to 4.0 if the full chain
                // (observation -> Omega_B revision -> x[2] injection ->
                // Delta using the REVISED belief) works end-to-end.
                // best_throughput: expect a trajectory consistent with
                // period=4.0, not the modelling-time default period=1.0.
            }
        }
    };

    "omega_b_revision_cycle"_test = [] {
        irt::simulation sim(
          irt::simulation_reserve_definition(),
          irt::external_source_reserve_definition{ .constant_nb = 2 });

        expect((sim.can_alloc(3)) >> fatal);
        expect((sim.hsms.can_alloc(1)) >> fatal);
        expect(sim.srcs.constant_sources.can_alloc(2u) >> fatal);

        // Three observations, driving all three logical branches of the
        // revision chain in a single run:
        //   t=1: obs=1.50 -> error = 1.50 - 1.00 (seed) = +0.50 -> REVISE (+)
        //   t=2: obs=1.52 -> error = 1.52 - 1.50        = +0.02 -> HOLD
        //   t=3: obs=1.00 -> error = 1.00 - 1.50        = -0.50 -> REVISE (-)
        auto& cst_value  = sim.srcs.constant_sources.alloc();
        cst_value.length = 3;
        cst_value.buffer = { 1.50, 1.52, 1.00 };

        auto& cst_ta  = sim.srcs.constant_sources.alloc();
        cst_ta.length = 3;
        cst_ta.buffer = { 1.0, 1.0, 1.0 };

        auto& cnt = sim.alloc<irt::counter>();

        auto& gen = sim.alloc<irt::generator>();
        get_p(sim, gen)
          .clear()
          .set_generator_ta(irt::source_type::constant,
                            sim.srcs.constant_sources.get_id(cst_ta))
          .set_generator_value(irt::source_type::constant,
                               sim.srcs.constant_sources.get_id(cst_value));

        expect(sim.hsms.can_alloc());
        expect(sim.models.can_alloc());

        auto& hsm = sim.hsms.alloc();
        using var = irt::hierarchical_state_machine::variable;

        hsm.constants[0] = 0.1f;  // +epsilon_0
        hsm.constants[1] = 1.0f;  // seed lambda_hat
        hsm.constants[2] = -0.1f; // -epsilon_0

        // State 0 (top): seed the belief on entry.
        expect(!!hsm.set_state(
          0u, irt::hierarchical_state_machine::invalid_state_id, 1u));
        hsm.states[0u].enter_action.set_affect(var::var_r1,
                                               var::hsm_constant_1);

        // State 1: wait for an observation, dual-wired on port_0 (presence)
        // and port_1 (value).
        expect(!!hsm.set_state(1u, 0u));
        hsm.states[1u].condition.set(0b1100u, 0b1100u);
        hsm.states[1u].if_transition = 2u;

        // State 2: error = observed(port_1) - belief(var_r1).
        expect(!!hsm.set_state(2u, 0u));
        hsm.states[2u].enter_action.set_affect(var::var_r2, var::port_1);
        hsm.states[2u].exit_action.set_minus(var::var_r2, var::var_r1);
        hsm.states[2u].if_transition = 3u;

        // State 3: positive branch, error > +epsilon_0.
        expect(!!hsm.set_state(3u, 0u));
        hsm.states[3u].condition.set_greater(var::var_r2, var::hsm_constant_0);
        hsm.states[3u].if_transition   = 5u;
        hsm.states[3u].else_transition = 4u;

        // State 4: negative branch, error < -epsilon_0.
        expect(!!hsm.set_state(4u, 0u));
        hsm.states[4u].condition.set_less(var::var_r2, var::hsm_constant_2);
        hsm.states[4u].if_transition   = 5u;
        hsm.states[4u].else_transition = 1u; // hold: back to waiting

        // State 5: shared revision -- emit, return to waiting.
        expect(!!hsm.set_state(5u, 0u));
        hsm.states[5u].enter_action.set_plus(var::var_r1, var::var_r2);
        hsm.states[5u].exit_action.set_output(var::port_0, var::var_r1);
        hsm.states[5u].if_transition = 1u;

        auto& hsmw = sim.alloc<irt::hsm_wrapper>();
        get_p(sim, hsmw).set_hsm_wrapper(ordinal(sim.hsms.get_id(hsm)));

        expect(!!sim.connect_dynamics(gen, 0, hsmw, 0));
        expect(!!sim.connect_dynamics(gen, 0, hsmw, 1));
        expect(!!sim.connect_dynamics(hsmw, 0, cnt, 0));

        sim.limits.set_bound(0, 4);

        expect(!!sim.srcs.prepare());
        expect(!!sim.initialize());

        irt::status st;
        do {
            st = sim.run();
            expect(!!st);
        } while (not sim.current_time_expired());

        fmt::print(
          "omega_b_revision_cycle: events={} last={:.3f} belief={:.3f}\n",
          cnt.event_number, cnt.last_value, hsmw.exec.r1);

        // Two revisions emitted (t=1 positive, t=3 negative); the t=2
        // observation falls under epsilon_0 and correctly holds without
        // emitting. Belief settles back at 1.0.
        expect(eq(cnt.event_number, static_cast<irt::i64>(2)));
        expect(approx(static_cast<double>(cnt.last_value), 1.0, 1e-5));
        expect(approx(static_cast<double>(hsmw.exec.r1), 1.0, 1e-5));
    };
    "simulation_wrapper: the linked factors are read together"_test = [] {
        const irt::real mu[]   = { 0.6, 1.2 };
        const irt::real cost[] = { 0.0, 3.0 };

        // Linked: 2 scenarios (0.6, 0) and (1.2, 3).
        const auto linked = run_supervisor(
          { .mu = mu, .cost = cost, .mu_link = 1u, .cost_link = 1u });
        expect(linked.error == irt::error_code{});
        expect(fatal(eq(linked.scenarios.size(), 2u)));
        for (const auto& s : linked.scenarios)
            expect(s.mu == 0.6 ? s.cost == 0.0 : s.mu == 1.2 and s.cost == 3.0);

        // Without link: the cartesian product, 4 scenarios.
        const auto product = run_supervisor(
          { .mu = mu, .cost = cost, .mu_link = 0u, .cost_link = 0u });
        expect(product.error == irt::error_code{});
        expect(eq(product.scenarios.size(), 4u));

        // Two groups are also combined in a cartesian product.
        const auto groups = run_supervisor(
          { .mu = mu, .cost = cost, .mu_link = 1u, .cost_link = 2u });
        expect(groups.error == irt::error_code{});
        expect(eq(groups.scenarios.size(), 4u));

        // The factors of a group need the same number of values. The error is
        // expected: no breakpoint.
        const auto callback           = irt::on_error_callback;
        irt::on_error_callback        = nullptr;
        const irt::real three_costs[] = { 0.0, 3.0, 5.0 };
        const auto      mismatch      = run_supervisor(
          { .mu = mu, .cost = three_costs, .mu_link = 1u, .cost_link = 1u });
        irt::on_error_callback = callback;
        expect(mismatch.error ==
               irt::error_code(
                 irt::simulation_errc::simulation_wrapper_factor_link_error));
        expect(mismatch.scenarios.empty());
    };
    "embedded_model_observation: time mean of the raw samples"_test = [] {
        irt::embedded_simulation::embedded_model_observation o;
        o.reset(0.0);

        // A sample is the value since the previous one: 2 on ]0, 1], 4 on
        // ]1, 3] and 1 on ]3, 4].
        const irt::raw_sample raws[] = { { 1.0, 2.0 },
                                         { 3.0, 4.0 },
                                         { 4.0, 1.0 } };
        o.integrate(std::span(raws, 2));
        o.integrate(std::span(raws + 2, 1));

        expect(eq(o.compute_result(irt::criteria_type::time_mean),
                  (2.0 * 1 + 4.0 * 2 + 1.0 * 1) / 4.0));

        o.reset(10.0);
        expect(std::isnan(o.compute_result(irt::criteria_type::time_mean)));
    };

    "simulation_wrapper: the DEVS-DAMA supervisor of a M/M/1 queue"_test = [] {
        const irt::real mu[]   = { 0.6, 1.2 };
        const irt::real cost[] = { 0.0, 3.0 };

        const auto utility = [](const supervisor_scenario& s) {
            return 0.6 * s.queue_criteria + 0.4 * s.cost_criteria;
        };

        const auto run = [&](const irt::real      lambda,
                             const irt::norm_type norm) {
            const auto r = run_supervisor(
              { .mu       = mu,
                .cost     = cost,
                .lambda   = lambda,
                .horizon  = 2e5,
                .criteria = irt::criteria_type::time_mean,
                .norm     = norm });

            expect(r.error == irt::error_code{});
            expect(eq(r.messages, 1));
            expect(eq(r.scenarios.size(), 2u));

            fmt::print("supervisor lambda={} norm={}: selected mu={}\n", lambda,
                       norm == irt::norm_type::none ? "none" : "min-max",
                       r.selected_mu);
            for (const auto& s : r.scenarios)
                fmt::print("  mu={} cost={} L={:.4f} U={:.4f}\n", s.mu,
                           s.cost_criteria, s.queue_criteria, utility(s));

            return r;
        };

        // Stationary values with lambda = 0.4: U1 = 0.6 * 2 = 1.2 and
        // U2 = 0.6 * 0.5 + 0.4 * 3 = 1.5.
        const auto nominal = run(0.4, irt::norm_type::none);
        expect(eq(nominal.selected_mu, 0.6));
        for (const auto& s : nominal.scenarios) {
            const auto expected = s.mu == 0.6 ? 1.2 : 1.5;
            expect(std::abs(utility(s) - expected) <= 0.1 * expected);
        }

        // mu1 < lambda: L grows with the horizon.
        const auto burst = run(0.8, irt::norm_type::none);
        expect(eq(burst.selected_mu, 1.2));
        for (const auto& s : burst.scenarios)
            if (s.mu == 0.6)
                expect(s.queue_criteria > 100.0);

        // With two scenarios, min-max gives 0 and 1 to each criteria: the
        // weights decide alone and mu2 wins with lambda = 0.4.
        const auto min_max = run(0.4, irt::norm_type::min_max);
        expect(eq(min_max.selected_mu, 1.2));
    };
    "simulation_wrapper: the replications use common random numbers"_test = [] {
        const irt::real mu[]   = { 0.6, 1.2 };
        const irt::real cost[] = { 0.0, 3.0 };
        constexpr auto  R      = 3u;

        const auto r = run_supervisor(
          { .mu           = mu,
            .cost         = cost,
            .lambda       = 0.4,
            .horizon      = 200,
            .criteria     = irt::criteria_type::time_mean,
            .norm         = irt::norm_type::none,
            .replications = R,
            .seed         = 42u });

        expect(r.error == irt::error_code{});
        expect(fatal(eq(r.scenarios.size(), 2u * R)));
        expect(fatal(eq(r.results.size(), 2u)));

        // The sub-simulation k is the replication k % R of the scenario
        // k / R: same seed and same arrivals for the same replication.
        for (std::size_t k = 0; k < r.scenarios.size(); ++k) {
            const auto& s     = r.scenarios[k];
            const auto& first = r.scenarios[k % R];

            expect(eq(s.mu, mu[k / R]));
            expect(eq(s.cost, cost[k / R]));
            expect(eq(s.seed, first.seed));
            expect(eq(s.arrivals, first.arrivals));
        }

        expect(neq(r.scenarios[0].seed, r.scenarios[1].seed));
        expect(neq(r.scenarios[1].seed, r.scenarios[2].seed));
        expect(neq(r.scenarios[0].arrivals, r.scenarios[1].arrivals));

        // The means and standard deviations of the wrapper are those of the
        // replications. The objective of a weighted sum is the score to
        // maximize: -U for two criteria to minimize.
        for (std::size_t sc = 0; sc < 2; ++sc) {
            double q = 0, c = 0, u = 0;
            for (std::size_t i = 0; i < R; ++i) {
                const auto& s = r.scenarios[sc * R + i];
                q += s.queue_criteria / R;
                c += s.cost_criteria / R;
                u += (0.6 * s.queue_criteria + 0.4 * s.cost_criteria) / R;
            }

            double sq_q = 0, sq_u = 0;
            for (std::size_t i = 0; i < R; ++i) {
                const auto& s  = r.scenarios[sc * R + i];
                const auto  ui = 0.6 * s.queue_criteria + 0.4 * s.cost_criteria;
                sq_q += (s.queue_criteria - q) * (s.queue_criteria - q);
                sq_u += (ui - u) * (ui - u);
            }

            const auto& res = r.results[sc];
            expect(fatal(eq(res.means.size(), 2u)));

            // The selections are in the order of the observables: the
            // queue then the cost.
            const auto queue_j = res.means[0] == c ? 1u : 0u;
            const auto cost_j  = 1u - queue_j;

            expect(approx(res.means[queue_j], q, 1e-9));
            expect(approx(res.means[cost_j], c, 1e-9));
            expect(
              approx(res.stddevs[queue_j], std::sqrt(sq_q / (R - 1)), 1e-9));
            expect(approx(res.stddevs[cost_j], 0.0, 1e-12));
            expect(approx(res.objective_mean, -u, 1e-9));
            expect(
              approx(res.objective_stddev, std::sqrt(sq_u / (R - 1)), 1e-9));
        }

        expect(eq(r.selected_mu, mu[r.best_scenario]));

        // One decision: the copies at the initialization, one reset and one
        // run of the 6 sub-simulations.
        expect(eq(r.stats.decisions, irt::u64{ 1u }));
        expect(r.stats.transitions > r.stats.steps / 2u);
        expect(r.stats.alloc_ns > 0u and r.stats.reset_ns > 0u and
               r.stats.run_ns > 0u and r.stats.eval_ns > 0u);

        // One decision: its duration is the sum of the measures.
        const auto one = r.stats.reset_ns + r.stats.run_ns + r.stats.eval_ns;
        expect(eq(r.stats.decision_max_ns, one));
        expect(eq(r.stats.decision_sq_ns,
                  static_cast<double>(one) * static_cast<double>(one)));
    };

    "simulation_wrapper: the supervisor with 30 replications"_test = [] {
        const irt::real mu[]   = { 0.6, 1.2 };
        const irt::real cost[] = { 0.0, 3.0 };

        const auto r = run_supervisor(
          { .mu           = mu,
            .cost         = cost,
            .lambda       = 0.4,
            .horizon      = 2e4,
            .criteria     = irt::criteria_type::time_mean,
            .norm         = irt::norm_type::none,
            .replications = 30u });

        expect(r.error == irt::error_code{});
        expect(fatal(eq(r.results.size(), 2u)));
        expect(eq(r.selected_mu, 0.6));

        fmt::print("supervisor lambda=0.4 T=2e4 R=30 ({:.0f} ms):\n",
                   r.decision_ms);
        for (std::size_t sc = 0; sc < 2; ++sc)
            fmt::print("  mu={} U={:.4f} sd={:.4f}\n", mu[sc],
                       -r.results[sc].objective_mean,
                       r.results[sc].objective_stddev);
    };
    "simulation_wrapper: reliability of the decisions of the supervisor"_test =
      [] {
          // Minutes of computation: the campaign runs only with a CSV path.
          const auto* path = std::getenv("IRRITATOR_DAMA_RELIABILITY_CSV");
          if (not path or *path == '\0') {
              std::puts("reliability campaign skipped: "
                        "IRRITATOR_DAMA_RELIABILITY_CSV is not defined");
              return;
          }

          auto* csv = std::fopen(path, "w");
          expect(fatal(csv != nullptr));

          fmt::print(csv, "lambda,h,R,mu,cost,runs,correct_rate,U_mean,U_sd,"
                          "U_sd_within_mean,diff_mean,diff_ci95_low,"
                          "diff_ci95_high,decision_ms_mean,"
                          "internal_transitions_mean,init_ms_mean,"
                          "alloc_ms_mean,reset_ms_mean,run_ms_mean,"
                          "eval_ms_mean,kernel_transitions_per_decision,"
                          "run_us_per_sub_simulation,decision_ms_sd,"
                          "decision_ms_max,wrapper_decision_ms_mean\n");

          const irt::real mu[]   = { 0.6, 1.2 };
          const irt::real cost[] = { 0.0, 3.0 };

          constexpr int    runs = 50;
          constexpr double t_49 = 2.0096; // Student, 0.975, 49 freedoms.

          const auto mean_sd = [](const std::vector<double>& v) {
              double m = 0;
              for (const auto x : v)
                  m += x / static_cast<double>(v.size());
              double sq = 0;
              for (const auto x : v)
                  sq += (x - m) * (x - m);
              return std::pair{ m, std::sqrt(
                                     sq / static_cast<double>(v.size() - 1)) };
          };

          fmt::print("{:>6} {:>6} {:>4} {:>8} {:>9} {:>9} {:>9} {:>21} "
                     "{:>9}\n",
                     "lambda", "h", "R", "correct", "U1", "U2", "U1-U2",
                     "95% CI", "ms");

          for (const auto lambda : { 0.4, 0.8 }) {
              const auto good_mu = lambda == 0.4 ? 0.6 : 1.2;

              for (const auto h : { 20.0, 50.0, 200.0, 2000.0 }) {
                  for (const auto R : { 1u, 10u, 30u, 100u }) {
                      std::vector<double> u[2], within[2], transitions[2];
                      std::vector<double> diff, ms;
                      std::vector<double> init, alloc, reset, run, eval, kt;
                      std::vector<double> decision;
                      int                 correct = 0;

                      for (int seed = 1; seed <= runs; ++seed) {
                          const auto r = run_supervisor(
                            { .mu           = mu,
                              .cost         = cost,
                              .lambda       = lambda,
                              .horizon      = h,
                              .criteria     = irt::criteria_type::time_mean,
                              .norm         = irt::norm_type::none,
                              .replications = R,
                              .seed         = static_cast<irt::u64>(seed) });

                          expect(fatal(r.error == irt::error_code{}));
                          expect(fatal(eq(r.results.size(), 2u)));

                          if (r.selected_mu == good_mu)
                              ++correct;

                          // The objective is the score to maximize: -U.
                          for (int sc = 0; sc < 2; ++sc) {
                              u[sc].push_back(-r.results[sc].objective_mean);
                              within[sc].push_back(
                                r.results[sc].objective_stddev);

                              double n = 0;
                              for (unsigned k = 0; k < R; ++k) {
                                  const auto& s = r.scenarios[sc * R + k];
                                  // The constant of the cost has one.
                                  n += static_cast<double>(s.arrivals +
                                                           s.departures + 1) /
                                       R;
                              }
                              transitions[sc].push_back(n);
                          }

                          diff.push_back(-r.results[0].objective_mean +
                                         r.results[1].objective_mean);
                          ms.push_back(r.decision_ms);

                          // The measures of the wrapper, by decision.
                          const auto d = static_cast<double>(r.stats.decisions);
                          init.push_back(r.init_ms);
                          alloc.push_back(r.stats.alloc_ns / 1e6);
                          reset.push_back(r.stats.reset_ns / 1e6 / d);
                          run.push_back(r.stats.run_ns / 1e6 / d);
                          eval.push_back(r.stats.eval_ns / 1e6 / d);
                          kt.push_back(r.stats.transitions / d);
                          decision.push_back(r.stats.decision_max_ns / 1e6);
                      }

                      const auto [d_mean, d_sd] = mean_sd(diff);
                      const auto half    = t_49 * d_sd / std::sqrt(runs * 1.0);
                      const auto ms_mean = mean_sd(ms).first;
                      const auto rate    = correct / static_cast<double>(runs);

                      for (int sc = 0; sc < 2; ++sc) {
                          const auto [u_mean, u_sd] = mean_sd(u[sc]);
                          fmt::print(
                            csv,
                            "{},{},{},{},{},{},{:.4f},{:.6f},{:.6f},"
                            "{:.6f},{:.6f},{:.6f},{:.6f},{:.4f},"
                            "{:.1f},{:.4f},{:.4f},{:.4f},{:.4f},"
                            "{:.4f},{:.1f},{:.3f},{:.4f},{:.4f},"
                            "{:.4f}\n",
                            lambda, h, R, mu[sc], cost[sc], runs, rate, u_mean,
                            u_sd, mean_sd(within[sc]).first, d_mean,
                            d_mean - half, d_mean + half, ms_mean,
                            mean_sd(transitions[sc]).first, mean_sd(init).first,
                            mean_sd(alloc).first, mean_sd(reset).first,
                            mean_sd(run).first, mean_sd(eval).first,
                            mean_sd(kt).first,
                            1e3 * mean_sd(run).first / (2.0 * R),
                            mean_sd(decision).second,
                            *std::max_element(decision.begin(), decision.end()),
                            mean_sd(decision).first);
                      }

                      fmt::print("{:>6} {:>6} {:>4} {:>7.0f}% {:>9.4f} "
                                 "{:>9.4f} {:>9.4f} [{:>9.4f};{:>9.4f}] "
                                 "{:>9.2f}\n",
                                 lambda, h, R, 100 * rate, mean_sd(u[0]).first,
                                 mean_sd(u[1]).first, d_mean, d_mean - half,
                                 d_mean + half, ms_mean);
                  }
              }
          }

          std::fclose(csv);
      };
    "closed_loop: the agent switches to mu2 during the burst"_test = [] {
        closed_loop_model        m;
        const closed_loop_config cfg{ .name = "dama" };
        build_closed_loop(m, cfg);

        const auto r = run_closed_loop(m, cfg, 1u, 1000.0);
        expect(r.error == irt::error_code{});

        fmt::print("closed loop (dama, seed 1, T=1000): L={:.3f} "
                   "L=[{:.3f} {:.3f}] mu2={:.3f} switches={} up={} "
                   "decisions={} ({:.0f} ms)\n",
                   r.L, r.L_phase[0], r.L_phase[1], r.frac_mu2, r.switches,
                   r.detect_up, r.decisions, r.total_ms);

        // One decision every 4 units of time.
        expect(eq(r.decisions, 249));
        expect(not std::isnan(r.detect_up));
        expect(r.frac_mu2 > 0.0);
    };

    "closed_loop: the policy agent chooses threshold pairs"_test = [] {
        closed_loop_model        m;
        const closed_loop_config cfg{ .name = "dama_policy", .policies = true };
        build_closed_loop(m, cfg);

        // 100 units of burst after t = 500.
        const auto r = run_closed_loop(m, cfg, 1u, 600.0);
        expect(r.error == irt::error_code{});

        int pairs = 0;
        for (std::size_t i = 0; i < cfg.actions_up.size(); ++i)
            pairs += (r.choices[0][i] + r.choices[1][i]) > 0;

        fmt::print("closed loop (dama_policy, seed 1, T=600): L={:.3f} "
                   "mu2={:.3f} switches={} decisions={} ({:.0f} ms)\n",
                   r.L, r.frac_mu2, r.switches, r.decisions, r.total_ms);
        for (int p = 0; p < 2; ++p)
            fmt::print("  phase {}: {} {} {} {} {}\n", p, r.choices[p][0],
                       r.choices[p][1], r.choices[p][2], r.choices[p][3],
                       r.choices[p][4]);

        expect(eq(r.decisions, 149));
        expect(pairs >= 2);
    };

    "closed_loop: the control without simulation"_test = [] {
        closed_loop_model        m;
        const closed_loop_config cfg{
            .name   = "belief_threshold",
            .policy = closed_loop_policy::belief_threshold,
            .up     = 3,
            .down   = 1
        };
        build_closed_loop(m, cfg);

        const auto r = run_closed_loop(m, cfg, 1u, 1000.0);
        expect(r.error == irt::error_code{});
        expect(r.switches > 0);
        expect(eq(r.decisions, irt::i64{ 0 }));
        fmt::print("belief_threshold (seed 1, T=1000): L={:.3f} mu2={:.3f} "
                   "switches={}\n",
                   r.L, r.frac_mu2, r.switches);
    };

    "closed_loop: the gradient of Omega_theta with C"_test = [] {
        closed_loop_model        m;
        const closed_loop_config cfg{
            .name = "grad_with_C", .theta = closed_loop_theta::gradient_with_c
        };
        build_closed_loop(m, cfg);

        const auto r = run_closed_loop(m, cfg, 1u, 1000.0);
        expect(r.error == irt::error_code{});
        expect(not std::isnan(r.lambda_min));
        fmt::print("grad_with_C (seed 1, T=1000): L={:.3f} lambda in [{:.3f}, "
                   "{:.3f}] projections={} decisions={}\n",
                   r.L, r.lambda_min, r.lambda_max, r.projections, r.decisions);
    };

    "closed_loop: the gradient of Omega_theta without C"_test = [] {
        closed_loop_model        m;
        const closed_loop_config cfg{
            .name  = "grad_without_C",
            .theta = closed_loop_theta::gradient_without_c
        };
        build_closed_loop(m, cfg);

        // The failure is the expected result.
        const auto callback    = irt::on_error_callback;
        irt::on_error_callback = nullptr;
        const auto r           = run_closed_loop(m, cfg, 11u, 2000.0);
        irt::on_error_callback = callback;

        fmt::print("grad_without_C (seed 11): error={} at t={} lambda={} "
                   "first lambda <= 0 at t={} ({} -> {})\n",
                   error_name(r.error), r.failure_time, r.lambda_at_end,
                   r.first_negative_t, r.negative_before, r.negative_after);
        // The first inter-arrival of the seed 11 is 6.03 > 5.7: lambda
        // becomes negative, the next decision fails.
        expect(r.negative_before == 0.4);
        expect(r.negative_after < 0.0);
        expect(
          r.error ==
          irt::error_code(
            irt::simulation_errc::
              simulation_wrapper_embedded_simulation_initialization_error));
        expect(eq(r.failure_time, 8.0));
    };

    "closed_loop: the original error of grad_without_C"_test = [] {
        // A generator of the projected model with a period from the factor
        // lambda: Exp(1) times a negative or an infinite period.
        const auto init = [](const irt::real period) {
            irt::simulation sim(
              irt::simulation_reserve_definition(),
              irt::external_source_reserve_definition{ .random_nb = 1 });
            const irt::real reals[2] = { 1.0, 0.0 };
            const irt::i32  ints[2]  = { 0, 0 };
            auto&           rnd      = sim.srcs.random_sources.alloc(
              irt::distribution_type::exponential, reals, ints);
            auto& gen = sim.alloc<irt::generator>();
            get_p(sim, gen)
              .clear()
              .set_generator_ta(irt::source_type::random,
                                sim.srcs.random_sources.get_id(rnd))
              .set_generator_ta_scale(period);
            sim.limits.set_bound(0, 50);
            expect(fatal(sim.srcs.prepare().has_value()));

            const auto callback    = irt::on_error_callback;
            irt::on_error_callback = nullptr;
            const auto ret         = sim.initialize();
            irt::on_error_callback = callback;
            return ret ? irt::error_code{} : ret.error();
        };

        const auto abnormal = irt::error_code(
          irt::simulation_errc::ta_abnormal);
        expect(init(-1.0 / 0.0415) == abnormal);
        expect(init(std::numeric_limits<irt::real>::infinity()) == abnormal);
        expect(init(2.5) == irt::error_code{});

        // The failed sub-simulation of grad_without_C (seed 11), initialized
        // again with the parameters of the failed decision.
        closed_loop_model        m;
        const closed_loop_config cfg{
            .name  = "grad_without_C",
            .theta = closed_loop_theta::gradient_without_c
        };
        build_closed_loop(m, cfg);

        const auto callback    = irt::on_error_callback;
        irt::on_error_callback = nullptr;
        const auto r           = run_closed_loop(m, cfg, 11u, 2000.0);
        irt::on_error_callback = callback;

        fmt::print("grad_without_C (seed 11): wrapper {} at t={}, "
                   "sub-simulation {}\n",
                   error_name(r.error), r.failure_time,
                   error_name(r.inner_error));
        expect(r.inner_error == abnormal);
    };

    "closed_loop: Omega_pi without C on the model of theorem 3.9(b)"_test = [] {
        // An environment sends 1 at each unit of time, the prediction is
        // always 0: the anticipation error is always 1 > A_high.
        const auto run = [](const bool bounded) {
            irt::simulation sim(irt::simulation_reserve_definition(),
                                irt::external_source_reserve_definition{});
            expect(fatal(sim.hsms.can_alloc(2)));

            auto& clock_machine = sim.hsms.alloc();
            fill_clock(clock_machine);
            auto& pi_machine = sim.hsms.alloc();
            fill_omega_pi(pi_machine, 0.5, 0.1, bounded ? 1.0 : 0.0,
                          bounded ? 16.0 : 1e300);

            auto& env   = sim.alloc<irt::generator>();
            auto& clock = sim.alloc<irt::hsm_wrapper>();
            auto& pi    = sim.alloc<irt::hsm_wrapper>();
            get_p(sim, env)
              .clear()
              .set_generator_ta(1.0)
              .reals[irt::generator_tag::value] = 1.0;
            get_p(sim, clock)
              .set_hsm_wrapper(ordinal(sim.hsms.get_id(clock_machine)))
              .set_hsm_wrapper(0, marker_clock, 4.0, 0.0,
                               irt::time_domain<irt::time>::infinity);
            get_p(sim, pi).set_hsm_wrapper(
              ordinal(sim.hsms.get_id(pi_machine)));

            expect(!!sim.connect_dynamics(env, 0, pi, 0));
            expect(!!sim.connect_dynamics(clock, 1, pi, 2));
            expect(!!sim.connect_dynamics(pi, 0, clock, 0));

            struct result {
                irt::error_code error;
                double          t       = 0;
                double          td_min  = 1e300;
                irt::u64        steps   = 0;
                bool            stopped = false;
            } r;

            sim.limits.set_bound(0, 100);
            expect(fatal(sim.srcs.prepare().has_value()));
            expect(fatal(sim.initialize().has_value()));

            const auto callback    = irt::on_error_callback;
            irt::on_error_callback = nullptr;
            do {
                if (auto ret = sim.run(); not ret) {
                    r.error = ret.error();
                    break;
                }
                ++r.steps;
                r.td_min = std::min(r.td_min, clock.exec.r1);
                if (r.steps >= 1'000'000u) {
                    r.stopped = true;
                    break;
                }
            } while (not sim.current_time_expired());
            irt::on_error_callback = callback;

            r.t = sim.current_time();
            return r;
        };

        const auto with_c = run(true);
        expect(with_c.error == irt::error_code{});
        expect(eq(with_c.td_min, 1.0));
        expect(with_c.t >= 100.0);

        const auto without_c = run(false);
        fmt::print("theorem 3.9(b) with C: T_d min={} end t={} steps={}\n"
                   "theorem 3.9(b) without C: error={} stopped={} t={} "
                   "T_d min={:g} steps={}\n",
                   with_c.td_min, with_c.t, with_c.steps,
                   error_name(without_c.error), without_c.stopped, without_c.t,
                   without_c.td_min, without_c.steps);
        expect(without_c.t < 100.0);
    };

    "closed_loop: the experiments of the review"_test = [] {
        // Minutes of computation: the campaign runs only with a CSV path.
        const auto* path = std::getenv("IRRITATOR_DAMA_CLOSED_LOOP_CSV");
        if (not path or *path == '\0') {
            std::puts("closed loop campaign skipped: "
                      "IRRITATOR_DAMA_CLOSED_LOOP_CSV is not defined");
            return;
        }

        using policy       = closed_loop_policy;
        using theta        = closed_loop_theta;
        constexpr auto nan = std::numeric_limits<double>::quiet_NaN();

        // ---- 2. The grid of thresholds on the seeds 1 to 30.
        struct grid_entry {
            int    up;
            int    down;
            double U;
        };
        std::vector<grid_entry> grid;
        {
            auto* grid_csv = [] {
                const auto* p = std::getenv("IRRITATOR_DAMA_GRID_CSV");
                return p and *p ? std::fopen(p, "w") : nullptr;
            }();
            if (grid_csv)
                fmt::print(grid_csv, "up,down,seed,U,L,frac_mu2,switches\n");

            for (const int up : { 1, 2, 3, 4, 5, 6, 8 }) {
                for (int down = 0; down < up; ++down) {
                    closed_loop_model        m;
                    const closed_loop_config cfg{ .name   = "grid",
                                                  .policy = policy::hysteresis,
                                                  .up     = up,
                                                  .down   = down };
                    build_closed_loop(m, cfg);

                    double sum = 0;
                    for (int seed = 1; seed <= 30; ++seed) {
                        const auto r = run_closed_loop(
                          m, cfg, static_cast<irt::u64>(seed), 2000.0);
                        sum += r.U / 30.0;
                        if (grid_csv)
                            fmt::print(grid_csv,
                                       "{},{},{},{:.6f},{:.6f},"
                                       "{:.6f},{}\n",
                                       up, down, seed, r.U, r.L, r.frac_mu2,
                                       r.switches);
                    }
                    grid.push_back({ up, down, sum });
                }
            }

            if (grid_csv)
                std::fclose(grid_csv);
        }

        std::sort(grid.begin(), grid.end(),
                  [](const auto& a, const auto& b) { return a.U < b.U; });

        fmt::print("grid of thresholds (seeds 1-30), best first:\n");
        for (const auto& g : grid)
            fmt::print("| ({}, {}) | {:.4f} |\n", g.up, g.down, g.U);

        const auto best_up   = grid[0].up;
        const auto best_down = grid[0].down;
        const auto best_name = fmt::format("up={} down={}", best_up, best_down);

        const irt::real grid_up[]   = { 1e9, -1,
                                        static_cast<irt::real>(grid[0].up),
                                        static_cast<irt::real>(grid[1].up),
                                        static_cast<irt::real>(grid[2].up) };
        const irt::real grid_down[] = { 1e9, -2,
                                        static_cast<irt::real>(grid[0].down),
                                        static_cast<irt::real>(grid[1].down),
                                        static_cast<irt::real>(grid[2].down) };
        const auto      grid_name   = fmt::format(
          "({},{}) ({},{}) ({},{})", grid[0].up, grid[0].down, grid[1].up,
          grid[1].down, grid[2].up, grid[2].down);

        // ---- 1, 3, 4: the configurations and their seeds.
        struct run_set {
            closed_loop_config cfg;
            int                first_seed;
            int                runs;
            std::string        parameter;
        };

        const run_set sets[] = {
            { { .name = "dama" }, 1, 100, "W=25" },
            { { .name = "dama_policy", .policies = true }, 1, 100, "T_d=4" },
            { { .name = "dama_policy_T16", .policies = true, .decision = 16.0 },
              1,
              100,
              "T_d=16" },
            { { .name     = "dama_policy_no_omega_b",
                .epsilon  = 1e9,
                .policies = true },
              1,
              100,
              "epsilon=1e9" },
            { { .name   = "hysteresis_3_1",
                .policy = policy::hysteresis,
                .up     = 3,
                .down   = 1 },
              1,
              100,
              "up=3 down=1" },
            { { .name   = "hysteresis_best",
                .policy = policy::hysteresis,
                .up     = best_up,
                .down   = best_down },
              1,
              100,
              best_name },
            { { .name   = "belief_threshold",
                .policy = policy::belief_threshold,
                .up     = 3,
                .down   = 1 },
              1,
              100,
              "up=3 down=1" },
            { { .name   = "belief_threshold_best",
                .policy = policy::belief_threshold,
                .up     = best_up,
                .down   = best_down },
              1,
              100,
              best_name },
            { { .name = "grad_with_C", .theta = theta::gradient_with_c },
              1,
              100,
              "eta=0.01 [0.05, 5]" },
            { { .name         = "dama_policy_grid",
                .policies     = true,
                .actions_up   = grid_up,
                .actions_down = grid_down },
              31,
              100,
              grid_name },
            { { .name   = "belief_threshold_best_31_130",
                .policy = policy::belief_threshold,
                .up     = best_up,
                .down   = best_down },
              31,
              100,
              best_name },
            { { .name   = "hysteresis_best_31_130",
                .policy = policy::hysteresis,
                .up     = best_up,
                .down   = best_down },
              31,
              100,
              best_name },
            { { .name = "grad_without_C", .theta = theta::gradient_without_c },
              1,
              30,
              "eta=0.01" },
            { { .name = "halving_with_C", .policies = true, .halving = true },
              1,
              30,
              "T_d in [1, 16]" },
            { { .name           = "halving_without_C",
                .policies       = true,
                .halving        = true,
                .halving_bounds = false },
              1,
              30,
              "T_d unbounded" },
        };

        auto* csv = std::fopen(path, "w");
        expect(fatal(csv != nullptr));
        fmt::print(csv,
                   "configuration,parameter,replication,seed,failed,error_code,"
                   "failure_time,L,L_before,L_burst,L_after,frac_mu2,cost,U,"
                   "switches,detect_up,detect_down,decisions,total_ms,"
                   "ms_per_decision,reset_ms_per_decision,run_ms_per_decision,"
                   "eval_ms_per_decision,inner_transitions_per_decision,"
                   "active_projections,td_min,lambda_min,lambda_max,"
                   "first_negative_t,lambda_before_negative,"
                   "lambda_after_negative,choices_before,choices_burst,"
                   "choices_after,decision_ms_mean,decision_ms_sd,"
                   "decision_ms_max,theta_min,theta_max,inner_error_code\n");

        const auto opt = [](const double x) {
            return std::isnan(x) ? std::string() : fmt::format("{:.6g}", x);
        };

        std::vector<std::vector<double>>             u_of(std::size(sets));
        std::vector<std::vector<closed_loop_result>> all(std::size(sets));

        for (std::size_t c = 0; c < std::size(sets); ++c) {
            const auto& set = sets[c];

            closed_loop_model m;
            build_closed_loop(m, set.cfg);

            for (int rep = 0; rep < set.runs; ++rep) {
                const auto seed = static_cast<irt::u64>(set.first_seed + rep);

                // A kernel error is a result, not a failure of the test.
                const auto callback    = irt::on_error_callback;
                irt::on_error_callback = nullptr;
                const auto r = run_closed_loop(m, set.cfg, seed, 2000.0);
                irt::on_error_callback = callback;

                const auto failed = static_cast<bool>(r.error) or r.zeno;
                const auto d      = static_cast<double>(r.stats.decisions);
                const auto per    = [&](irt::u64 ns) {
                    return d > 0 ? static_cast<double>(ns) / 1e6 / d : nan;
                };

                decision_times times;
                times.add(r.stats);

                const auto choices = [&](int phase) {
                    std::string out;
                    for (std::size_t i = 0; i < set.cfg.actions_up.size(); ++i)
                        out += fmt::format("{}{}", i ? " " : "",
                                           r.choices[phase][i]);
                    return set.cfg.policies ? out : std::string();
                };

                fmt::print(
                  csv,
                  "{},{},{},{},{},{},{},{:.6f},{:.6f},{:.6f},{:.6f},{:.6f},"
                  "{:.6f},{},{},{},{},{},{:.3f},{},{},{},{},{},{},{},{},{},{},"
                  "{},{},{},{},{},{},{},{},{},{},{}\n",
                  set.cfg.name, set.parameter, rep + 1, seed, failed ? 1 : 0,
                  r.zeno ? "zeno-guard" : error_name(r.error),
                  opt(r.failure_time), r.L, r.L_phase[0], r.L_phase[1],
                  r.L_phase[2], r.frac_mu2, r.cost,
                  failed ? std::string() : fmt::format("{:.6f}", r.U),
                  r.switches, opt(r.detect_up), opt(r.detect_down), r.decisions,
                  r.total_ms,
                  opt(r.decisions > 0 ? r.total_ms / r.decisions : nan),
                  opt(per(r.stats.reset_ns)), opt(per(r.stats.run_ns)),
                  opt(per(r.stats.eval_ns)),
                  opt(d > 0 ? static_cast<double>(r.stats.transitions) / d
                            : nan),
                  set.cfg.theta == theta::gradient_with_c
                    ? fmt::format("{}", r.projections)
                    : std::string(),
                  opt(r.td_min), opt(r.lambda_min), opt(r.lambda_max),
                  opt(r.first_negative_t), opt(r.negative_before),
                  opt(r.negative_after), choices(0), choices(1), choices(2),
                  opt(times.mean_ms()), opt(times.sd_ms()), opt(times.max_ms()),
                  opt(r.theta_min), opt(r.theta_max),
                  error_name(r.inner_error));
                std::fflush(csv);

                u_of[c].push_back(failed ? nan : r.U);
                all[c].push_back(r);
            }
        }
        std::fclose(csv);

        // ---- Summary.
        const auto mean_ci = [](std::vector<double> v) {
            std::erase_if(v, [](double x) { return std::isnan(x); });
            if (v.size() < 2)
                return std::pair{ v.empty() ? std::nan("") : v[0],
                                  std::nan("") };
            double m = 0;
            for (const auto x : v)
                m += x / static_cast<double>(v.size());
            double sq = 0;
            for (const auto x : v)
                sq += (x - m) * (x - m);
            const auto n = static_cast<double>(v.size());
            return std::pair{ m,
                              1.96 * std::sqrt(sq / (n - 1.0)) / std::sqrt(n) };
        };

        const auto cell = [&](const std::vector<double>& v) {
            const auto [m, h] = mean_ci(v);
            return std::isnan(h) ? fmt::format("{:.3f}", m)
                                 : fmt::format("{:.3f} ± {:.3f}", m, h);
        };

        fmt::print("\n| configuration | seeds | failed | U | L | L burst | "
                   "L after | frac mu2 | switches | detect up | detect down | "
                   "reset ms | run ms | eval ms | transitions/decision |\n");
        for (std::size_t c = 0; c < std::size(sets); ++c) {
            std::vector<double> L, Lb, La, mu2, sw, up, down, rs, rn, ev, tr;
            int                 failed = 0;
            for (const auto& r : all[c]) {
                if (r.error or r.zeno) {
                    ++failed;
                    continue;
                }
                const auto d = static_cast<double>(r.stats.decisions);
                L.push_back(r.L);
                Lb.push_back(r.L_phase[1]);
                La.push_back(r.L_phase[2]);
                mu2.push_back(r.frac_mu2);
                sw.push_back(r.switches);
                up.push_back(r.detect_up);
                down.push_back(r.detect_down);
                if (d > 0) {
                    rs.push_back(static_cast<double>(r.stats.reset_ns) / 1e6 /
                                 d);
                    rn.push_back(static_cast<double>(r.stats.run_ns) / 1e6 / d);
                    ev.push_back(static_cast<double>(r.stats.eval_ns) / 1e6 /
                                 d);
                    tr.push_back(static_cast<double>(r.stats.transitions) / d);
                }
            }
            fmt::print("| {} | {}-{} | {} | {} | {} | {} | {} | {} | {} | {} | "
                       "{} | {} | {} | {} | {} |\n",
                       sets[c].cfg.name, sets[c].first_seed,
                       sets[c].first_seed + sets[c].runs - 1, failed,
                       cell(u_of[c]), cell(L), cell(Lb), cell(La), cell(mu2),
                       cell(sw), cell(up), cell(down), cell(rs), cell(rn),
                       cell(ev), cell(tr));
        }

        // ---- The time of the decisions, pooled on all the replications.
        fmt::print("\n| configuration | decisions | ms mean | ms sd | ms max | "
                   "projections (mean, min, max) | lambda_o min | "
                   "lambda_o max | theta min | theta max |\n");
        for (std::size_t c = 0; c < std::size(sets); ++c) {
            decision_times times;
            double         proj_sum = 0;
            int            proj_min = std::numeric_limits<int>::max();
            int            proj_max = 0;
            double         l_min = nan, l_max = nan, th_min = nan, th_max = nan;
            const auto     lo = [](double a, double b) {
                return std::isnan(a) ? b : std::isnan(b) ? a : std::min(a, b);
            };
            const auto hi = [](double a, double b) {
                return std::isnan(a) ? b : std::isnan(b) ? a : std::max(a, b);
            };

            for (const auto& r : all[c]) {
                times.add(r.stats);
                proj_sum += r.projections;
                proj_min = std::min(proj_min, r.projections);
                proj_max = std::max(proj_max, r.projections);
                l_min    = lo(l_min, r.lambda_min);
                l_max    = hi(l_max, r.lambda_max);
                th_min   = lo(th_min, r.theta_min);
                th_max   = hi(th_max, r.theta_max);
            }

            const auto gradient = sets[c].cfg.theta != theta::smoothing;
            fmt::print(
              "| {} | {:.0f} | {} | {} | {} | {} | {} | {} | {} | {} |\n",
              sets[c].cfg.name, times.n, opt(times.mean_ms()),
              opt(times.sd_ms()), opt(times.max_ms()),
              sets[c].cfg.theta == theta::gradient_with_c
                ? fmt::format("{:.1f}, {}, {}", proj_sum / all[c].size(),
                              proj_min, proj_max)
                : std::string(),
              gradient ? opt(l_min) : std::string(),
              gradient ? opt(l_max) : std::string(), opt(th_min), opt(th_max));
        }

        // ---- The paired comparisons.
        const auto index = [&](std::string_view name) {
            for (std::size_t c = 0; c < std::size(sets); ++c)
                if (sets[c].cfg.name == name)
                    return c;
            return std::size_t{ 0 };
        };

        const std::pair<std::string_view, std::string_view> pairs[] = {
            { "dama_policy", "hysteresis_3_1" },
            { "dama_policy", "hysteresis_best" },
            { "dama_policy", "belief_threshold" },
            { "dama_policy", "belief_threshold_best" },
            { "dama_policy_grid", "hysteresis_best_31_130" },
            { "dama_policy_grid", "belief_threshold_best_31_130" },
            { "dama_policy", "dama_policy_no_omega_b" },
            { "dama_policy_no_omega_b", "hysteresis_3_1" },
            { "dama", "hysteresis_3_1" },
            { "grad_with_C", "dama" },
        };

        std::vector<paired_test> tests;
        for (const auto& [a, b] : pairs)
            tests.push_back(compare(u_of[index(a)], u_of[index(b)]));
        holm(tests);

        fmt::print("\n| comparison | n | mean dU ± 95% | first better | "
                   "p t | p sign | p Holm (t) |\n");
        for (std::size_t i = 0; i < tests.size(); ++i)
            fmt::print("| {} - {} | {} | {:+.4f} ± {:.4f} | {}/{} | {:.2e} | "
                       "{:.2e} | {:.2e} |\n",
                       pairs[i].first, pairs[i].second, tests[i].n,
                       tests[i].mean, tests[i].half, tests[i].wins, tests[i].n,
                       tests[i].p_t, tests[i].p_sign, tests[i].p_t_holm);

        // ---- The choices of the policy agents.
        fmt::print("\nchoices of the actions (% of the decisions of the "
                   "phase):\n");
        for (std::size_t c = 0; c < std::size(sets); ++c) {
            if (not sets[c].cfg.policies)
                continue;
            for (int p = 0; p < 3; ++p) {
                long total               = 0;
                long count[max_policies] = {};
                for (const auto& r : all[c])
                    for (std::size_t i = 0; i < sets[c].cfg.actions_up.size();
                         ++i) {
                        count[i] += r.choices[p][i];
                        total += r.choices[p][i];
                    }
                fmt::print("| {} | {} |", sets[c].cfg.name,
                           p == 0   ? "before"
                           : p == 1 ? "burst"
                                    : "after");
                for (std::size_t i = 0; i < sets[c].cfg.actions_up.size(); ++i)
                    fmt::print(" ({:g},{:g}) {:.1f} |",
                               sets[c].cfg.actions_up[i],
                               sets[c].cfg.actions_down[i],
                               total ? 100.0 * count[i] / total : 0.0);
                fmt::print("\n");
            }
        }

        // ---- The failures of grad_without_C and halving.
        for (const auto* name : { "grad_without_C", "halving_with_C",
                                  "halving_without_C", "grad_with_C" }) {
            const auto c      = index(name);
            int        failed = 0;
            for (const auto& r : all[c])
                failed += r.error or r.zeno;
            fmt::print("\n{}: {} failed runs on {}\n", name, failed,
                       all[c].size());
            for (std::size_t i = 0; i < all[c].size(); ++i) {
                const auto& r = all[c][i];
                if (std::string_view(name).starts_with("grad"))
                    fmt::print("  seed {}: {} t={} lambda_end={:.4g} "
                               "lambda in [{:.4g}, {:.4g}] first<=0 t={} "
                               "({:.4g} -> {:.4g}) projections={}\n",
                               sets[c].first_seed + i,
                               r.zeno ? "zeno-guard" : error_name(r.error),
                               r.failure_time, r.lambda_at_end, r.lambda_min,
                               r.lambda_max, r.first_negative_t,
                               r.negative_before, r.negative_after,
                               r.projections);
                else
                    fmt::print("  seed {}: {} t={} td_min={:g} td_end={:g} "
                               "decisions={} steps={} U={:.4f}\n",
                               sets[c].first_seed + i,
                               r.zeno ? "zeno-guard" : error_name(r.error),
                               r.failure_time, r.td_min, r.td_end, r.decisions,
                               r.steps, r.U);
            }
        }
    };
}
