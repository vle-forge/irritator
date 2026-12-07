// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "dama.hpp"
#include "stats.hpp"

#include <irritator/format.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <limits>

namespace irt::dama {

using namespace std::literals;

scratch_directory::scratch_directory(const std::string_view prefix) noexcept
{
    std::error_code ec;
    const auto      base = std::filesystem::temp_directory_path(ec);
    if (ec)
        return;

    // A process can build several models at once: the name mixes the clock,
    // a counter and the process.
    static std::atomic<u64> counter{ 0u };
    const auto              stamp = static_cast<u64>(
      std::chrono::steady_clock::now().time_since_epoch().count());

    for (int attempt = 0; attempt < 16; ++attempt) {
        char       name[128];
        const auto ret = fmt::format_to_n(name, sizeof(name) - 1,
                                          "irt-{}-{:x}-{}", prefix, stamp,
                                          counter.fetch_add(1u));
        name[std::min(ret.size, sizeof(name) - 1)] = '\0';

        const auto candidate = base / name;
        if (std::filesystem::create_directory(candidate, ec) and not ec) {
            m_path        = candidate;
            const auto u8 = m_path.u8string();
            m_string      = std::string_view(
              reinterpret_cast<const char*>(u8.c_str()), u8.size());
            return;
        }
    }
}

scratch_directory::~scratch_directory() noexcept
{
    if (not m_path.empty()) {
        std::error_code ec;
        std::filesystem::remove_all(m_path, ec);
    }
}

/// Builds the M/M/1 model projected by the wrapper and its simulation
/// component in the directory @a dir_id.
supervisor_model build_supervisor(irt::modeling&           mod,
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

        ids.component_descriptions[compo_id] = irt::description_str(
          "Inner model of the DEVS-DAMA supervisor (Psi): Poisson arrivals "
          "whose period is the factor lambda, a single-server queue whose "
          "service rate is the factor mu, the cost of the mode (factor cost, "
          "linked to mu) and, when the projections start from the believed "
          "state, the n-b clients believed present (factor n-b, sent at t = 0 "
          "on the batch port of the queue). The criteria are the time means "
          "of the number of clients and of the cost.");
        ids.component_file_paths[compo_id].file = gen_file;
        mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure(mod.save(ids, fs, compo_id).has_value());
        });
        return compo_id;
    });

    mod.ids.write([&](auto& ids) {
        mod.files.write([&](auto& fs) {
            irt::project pj;
            pj.project_file = project_file;
            pj.sim.limits.set_bound(irt::time_domain::zero,
                                    irt::time_domain::from_real(cfg.horizon));
            irt::fatal::ensure(pj.set(ids, fs, gen_compo).has_value());
            irt::fatal::ensure(pj.save(fs, ids).has_value());
        });
    });

    irt::fatal::ensure((mod.fill_components().has_value()));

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
            irt::fatal::ensure((exp_pj.has_value()));
            irt::fatal::ensure((sim.assign(std::move(*exp_pj)).has_value()));
        });

        irt::fatal::ensure(sim.factors.size() ==
                           (cfg.initial_clients ? 4u : 3u));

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

        irt::fatal::ensure((mu_pos >= 0 and lambda_pos >= 0));
        irt::fatal::ensure(sim.selections.size() == 2u);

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

        sim.replications                     = cfg.replications;
        sim.seed                             = cfg.seed;
        sim.file_id                          = project_file;
        ids.component_descriptions[compo_id] = irt::description_str(
          "Psi + Delta of the DEVS-DAMA supervisor: a simulation wrapper of "
          "gen-compo. Its scenarios are the modes (mu, cost) = (0.6, 0) and "
          "(1.2, 3), each simulated with R replications on common random "
          "numbers; the objective, the unnormalised weighted sum "
          "0.6 L + 0.4 cost, selects the mode. A message on x[0] restarts the "
          "sub-simulations, a message on x[1] runs them; the factors lambda "
          "and n-b are read on the next ports, and the selected mode goes out "
          "after the value of the run message (the latency d_r).");
        ids.component_file_paths[compo_id].file = sim_file;

        mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure((mod.save(ids, fs, compo_id).has_value()));
        });

        return compo_id;
    });

    irt::fatal::ensure((mod.fill_components().has_value()));

    return { sim_compo, lambda_pos, mu_pos, nb_pos };
}

supervisor_result run_supervisor(const supervisor_config& cfg) noexcept
{
    supervisor_result result;

    const auto temp_path = scratch_directory{ "supervisor"sv };
    irt::fatal::ensure((temp_path.success()));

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

        irt::fatal::ensure(
          gen.connect(cst_init, { .model = 0 }, sim_w, { .model = 0 })
            .has_value());
        irt::fatal::ensure(
          gen.connect(cst_run, { .model = 0 }, sim_w, { .model = 1 })
            .has_value());
        irt::fatal::ensure(gen
                             .connect(cst_lambda, { .model = 0 }, sim_w,
                                      { .model = 2 + lambda_pos })
                             .has_value());
        irt::fatal::ensure(
          gen.connect(sim_w, { .model = mu_pos }, selected_mu, { .model = 0 })
            .has_value());

        ids.component_file_paths[compo_id].file = wrapper_file;
        mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure(mod.save(ids, fs, compo_id).has_value());
        });
        return compo_id;
    });

    irt::project pj;
    mod.ids.read([&](const auto& ids, auto) {
        mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure((pj.set(ids, fs, wrapper_compo).has_value()));
        });
    });

    const auto begin = std::chrono::steady_clock::now();

    pj.sim.limits.set_bound(irt::time_domain::zero, irt::time{ 2 });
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

    irt::fatal::ensure(pj.sim.finalize().has_value());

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
        for (const auto v : embed.scenario_factors)
            result.scenario_factors.push_back(v);
        result.best_scenario = embed.best_scenario;
        result.stats         = embed.stats;

        if (cfg.decision_out)
            irt::print_last_decision(cfg.decision_out, embed);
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

template<typename Fill>
static irt::component_id make_hsm_component(irt::modeling&         mod,
                                            const irt::dir_path_id dir_id,
                                            const char*            file,
                                            const std::string_view description,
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

        ids.component_descriptions[compo_id] = irt::description_str(
          description);
        ids.component_file_paths[compo_id].file = file_id;
        mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure((mod.save(ids, fs, compo_id).has_value()));
        });
        return compo_id;
    });
}

/// Omega_B: counts the arrivals (port 0) during a window W, then the
/// empirical period p_w = W / count goes out on port 1 and the belief r1 is
/// replaced by p_w if |p_w - r1| > epsilon. The belief goes out on port 0
/// after each window. A window without arrival gives no information.
void fill_omega_b(irt::hierarchical_state_machine& m,
                  const irt::real                  window,
                  const irt::real                  epsilon) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = window;
    m.constants[1] = epsilon;
    m.constants[2] = -epsilon;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u)); // arm the window
    st[1].enter_action.set_affect(hsm_var::var_timer, hsm_var::hsm_constant_0);
    st[1].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(2u, 0u)); // wait: the timer or an arrival
    st[2].condition.set_timer();
    st[2].if_transition   = 3u;
    st[2].else_transition = 6u;

    irt::fatal::ensure(!!m.set_state(6u, 0u)); // count, the timer keeps running
    st[6].enter_action.set_plus(hsm_var::var_i1, 1);
    st[6].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(3u, 0u)); // no arrival
    st[3].condition.set_equal_to(hsm_var::var_i1, 0);
    st[3].if_transition   = 1u;
    st[3].else_transition = 4u;

    irt::fatal::ensure(!!m.set_state(4u, 0u)); // p_w = W / count
    st[4].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[4].exit_action.set_divides(hsm_var::var_r2, hsm_var::var_i1);
    st[4].if_transition = 5u;

    irt::fatal::ensure(!!m.set_state(5u, 0u)); // send p_w, error = p_w - belief
    st[5].enter_action.set_output(hsm_var::port_1, hsm_var::var_r2);
    st[5].exit_action.set_minus(hsm_var::var_r2, hsm_var::var_r1);
    st[5].if_transition = 7u;

    irt::fatal::ensure(!!m.set_state(7u, 0u));
    st[7].condition.set_greater(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[7].if_transition   = 9u;
    st[7].else_transition = 8u;

    irt::fatal::ensure(!!m.set_state(8u, 0u));
    st[8].condition.set_less(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[8].if_transition   = 9u;
    st[8].else_transition = 10u;

    irt::fatal::ensure(!!m.set_state(9u, 0u)); // revision: belief = p_w
    st[9].enter_action.set_plus(hsm_var::var_r1, hsm_var::var_r2);
    st[9].if_transition = 10u;

    irt::fatal::ensure(!!m.set_state(10u, 0u)); // send the belief, new window
    st[10].enter_action.set_output(hsm_var::port_0, hsm_var::var_r1);
    st[10].exit_action.set_affect(hsm_var::var_i1, 0);
    st[10].if_transition = 1u;
}

/// C with Omega_theta: receives the belief (port 0) and p_w (port 1) in the
/// same bag. The slow estimate r1 moves toward p_w (r1 += eta (p_w - r1)),
/// the fusion w_belief belief + w_slow r1 is bounded and goes out on port 0.
void fill_fusion(irt::hierarchical_state_machine& m,
                 const irt::real                  eta,
                 const irt::real                  lower,
                 const irt::real                  upper,
                 const irt::real                  w_belief,
                 const irt::real                  w_slow) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = eta;
    m.constants[1] = w_belief;
    m.constants[2] = w_slow;
    m.constants[3] = lower;
    m.constants[4] = upper;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u)); // wait the belief and p_w
    st[1].condition.set(0b1100u, 0b1100u);
    st[1].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(2u, 0u)); // r2 = p_w - r1
    st[2].enter_action.set_affect(hsm_var::var_r2, hsm_var::port_1);
    st[2].exit_action.set_minus(hsm_var::var_r2, hsm_var::var_r1);
    st[2].if_transition = 3u;

    irt::fatal::ensure(!!m.set_state(3u, 0u)); // r1 += eta r2
    st[3].enter_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[3].exit_action.set_plus(hsm_var::var_r1, hsm_var::var_r2);
    st[3].if_transition = 4u;

    irt::fatal::ensure(!!m.set_state(4u, 0u)); // r2 = w_belief belief
    st[4].enter_action.set_affect(hsm_var::var_r2, hsm_var::port_0);
    st[4].exit_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_1);

    // Without the slow estimate, scaling r1 by 0 then dividing it back would
    // give NaN: the merge goes straight to the bounds.
    if (w_slow == 0.0) {
        st[4].if_transition = 7u;
    } else {
        st[4].if_transition = 5u;

        // Two registers only: r1 is scaled by w_slow, added, then restored.
        irt::fatal::ensure(!!m.set_state(5u, 0u));
        st[5].enter_action.set_multiplies(hsm_var::var_r1,
                                          hsm_var::hsm_constant_2);
        st[5].exit_action.set_plus(hsm_var::var_r2, hsm_var::var_r1);
        st[5].if_transition = 6u;

        irt::fatal::ensure(!!m.set_state(6u, 0u));
        st[6].enter_action.set_divides(hsm_var::var_r1,
                                       hsm_var::hsm_constant_2);
        st[6].if_transition = 7u;
    }

    irt::fatal::ensure(!!m.set_state(7u, 0u)); // lower bound
    st[7].condition.set_less(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[7].if_transition   = 8u;
    st[7].else_transition = 9u;

    irt::fatal::ensure(!!m.set_state(8u, 0u));
    st[8].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[8].if_transition = 9u;

    irt::fatal::ensure(!!m.set_state(9u, 0u)); // upper bound
    st[9].condition.set_greater(hsm_var::var_r2, hsm_var::hsm_constant_4);
    st[9].if_transition   = 10u;
    st[9].else_transition = 11u;

    irt::fatal::ensure(!!m.set_state(10u, 0u));
    st[10].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_4);
    st[10].if_transition = 11u;

    irt::fatal::ensure(
      !!m.set_state(11u, 0u)); // the period for the factor lambda
    st[11].enter_action.set_output(hsm_var::port_0, hsm_var::var_r2);
    st[11].if_transition = 1u;
}

/// The reactive baseline: i1 counts the clients (arrivals on port 0,
/// departures on port 1), i2 is the mode. mu2 goes out if n > up in mu1, mu1
/// if n < down in mu2.
void fill_hysteresis(irt::hierarchical_state_machine& m,
                     const int                        up,
                     const int                        down) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = closed_loop_parameters::mu1;
    m.constants[1] = closed_loop_parameters::mu2;
    m.constants[2] = up;
    m.constants[3] = down;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u)); // an arrival, else a departure
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition   = 2u;
    st[1].else_transition = 3u;

    irt::fatal::ensure(!!m.set_state(2u, 0u));
    st[2].enter_action.set_plus(hsm_var::var_i1, 1);
    st[2].if_transition = 4u;

    irt::fatal::ensure(!!m.set_state(3u, 0u));
    st[3].enter_action.set_minus(hsm_var::var_i1, 1);
    st[3].if_transition = 5u;

    irt::fatal::ensure(!!m.set_state(4u, 0u));
    st[4].condition.set_greater(hsm_var::var_i1, hsm_var::hsm_constant_2);
    st[4].if_transition   = 6u;
    st[4].else_transition = 1u;

    irt::fatal::ensure(!!m.set_state(6u, 0u));
    st[6].condition.set_equal_to(hsm_var::var_i2, 0);
    st[6].if_transition   = 7u;
    st[6].else_transition = 1u;

    irt::fatal::ensure(!!m.set_state(7u, 0u));
    st[7].enter_action.set_affect(hsm_var::var_i2, 1);
    st[7].exit_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_1);
    st[7].if_transition = 1u;

    irt::fatal::ensure(!!m.set_state(5u, 0u));
    st[5].condition.set_less(hsm_var::var_i1, hsm_var::hsm_constant_3);
    st[5].if_transition   = 8u;
    st[5].else_transition = 1u;

    irt::fatal::ensure(!!m.set_state(8u, 0u));
    st[8].condition.set_equal_to(hsm_var::var_i2, 1);
    st[8].if_transition   = 9u;
    st[8].else_transition = 1u;

    irt::fatal::ensure(!!m.set_state(9u, 0u));
    st[9].enter_action.set_affect(hsm_var::var_i2, 0);
    st[9].exit_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_0);
    st[9].if_transition = 1u;
}

/// n_B: i1 counts the clients believed present (arrivals on port 0,
/// departures on port 1) and goes out on port 0 after each change.
void fill_client_count(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u)); // an arrival, else a departure
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition   = 2u;
    st[1].else_transition = 3u;

    irt::fatal::ensure(!!m.set_state(2u, 0u));
    st[2].enter_action.set_plus(hsm_var::var_i1, 1);
    st[2].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[2].if_transition = 1u;

    irt::fatal::ensure(!!m.set_state(3u, 0u));
    st[3].enter_action.set_minus(hsm_var::var_i1, 1);
    st[3].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[3].if_transition = 1u;
}

/// The counter of the projected model: n starts from n_B (port 2, at t = 0),
/// then counts the arrivals (port 0) and the departures (port 1), and goes
/// out on port 0 after each change.
void fill_inner_count(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u)); // wait n_B
    st[1].condition.set(0b0010u, 0b0010u);
    st[1].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(2u, 0u));
    st[2].enter_action.set_affect(hsm_var::var_i1, hsm_var::port_2);
    st[2].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[2].if_transition = 3u;

    irt::fatal::ensure(!!m.set_state(3u, 0u)); // an arrival, else a departure
    st[3].condition.set(0b1000u, 0b1000u);
    st[3].if_transition   = 4u;
    st[3].else_transition = 5u;

    irt::fatal::ensure(!!m.set_state(4u, 0u));
    st[4].enter_action.set_plus(hsm_var::var_i1, 1);
    st[4].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[4].if_transition = 3u;

    irt::fatal::ensure(!!m.set_state(5u, 0u));
    st[5].enter_action.set_minus(hsm_var::var_i1, 1);
    st[5].exit_action.set_output(hsm_var::port_0, hsm_var::var_i1);
    st[5].if_transition = 3u;
}

/// The threshold policy: i1 is n (port 0), the thresholds (up, down) arrive
/// on the ports 2 and 3, i2 is the mode (0 mu1, 1 mu2, -1 unknown). Each
/// message, n or thresholds, evaluates the policy: mu2 goes out if n > up
/// and the mode is not mu2, mu1 if n < down and the mode is not mu1. The
/// comparisons are strict: (1e9, 1e9) is always mu1, (-1, -2) always mu2.
void fill_policy(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = closed_loop_parameters::mu1;
    m.constants[1] = closed_loop_parameters::mu2;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u)); // n, else new thresholds
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition   = 2u;
    st[1].else_transition = 3u;

    irt::fatal::ensure(!!m.set_state(2u, 0u));
    st[2].enter_action.set_affect(hsm_var::var_i1, hsm_var::port_0);
    st[2].if_transition = 3u;

    irt::fatal::ensure(!!m.set_state(3u, 0u));
    st[3].condition.set_greater(hsm_var::var_i1, hsm_var::port_2);
    st[3].if_transition   = 4u;
    st[3].else_transition = 6u;

    irt::fatal::ensure(!!m.set_state(4u, 0u));
    st[4].condition.set_not_equal_to(hsm_var::var_i2, 1);
    st[4].if_transition   = 5u;
    st[4].else_transition = 1u;

    irt::fatal::ensure(!!m.set_state(5u, 0u));
    st[5].enter_action.set_affect(hsm_var::var_i2, 1);
    st[5].exit_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_1);
    st[5].if_transition = 1u;

    irt::fatal::ensure(!!m.set_state(6u, 0u));
    st[6].condition.set_less(hsm_var::var_i1, hsm_var::port_3);
    st[6].if_transition   = 7u;
    st[6].else_transition = 1u;

    irt::fatal::ensure(!!m.set_state(7u, 0u));
    st[7].condition.set_not_equal_to(hsm_var::var_i2, 0);
    st[7].if_transition   = 8u;
    st[7].else_transition = 1u;

    irt::fatal::ensure(!!m.set_state(8u, 0u));
    st[8].enter_action.set_affect(hsm_var::var_i2, 0);
    st[8].exit_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_0);
    st[8].if_transition = 1u;
}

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
  std::span<const irt::real> actions_down,
  const irt::real            horizon,
  const irt::u32             replications) noexcept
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
                                     irt::time_domain::infinity);
        param(policy).set_hsm_wrapper(ordinal(policy_hsm));
        param(policy).set_hsm_wrapper(0, -1, 0.0, 0.0,
                                      irt::time_domain::infinity);

        const auto connect = [&](auto& from, int out, auto& to, int in) {
            irt::fatal::ensure(
              gen.connect(from, { .model = out }, to, { .model = in })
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

        ids.component_descriptions[compo_id] = irt::description_str(
          "Inner model of the policy agent (Psi): Poisson arrivals whose "
          "period is the factor lambda, a single-server queue that starts "
          "with the n-b clients believed present at the current rate mode0, "
          "a counter of the clients and a threshold policy whose thresholds "
          "n-up and n-down (linked factors) drive the rate of the queue. The "
          "criteria are the time means of the clients and of the rate: "
          "0.6 L + 2 mean(mu) equals U + 1.2 and gives the same ranking.");
        ids.component_file_paths[compo_id].file = gen_file;
        mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure(mod.save(ids, fs, compo_id).has_value());
        });
        return compo_id;
    });

    mod.ids.write([&](auto& ids) {
        mod.files.write([&](auto& fs) {
            irt::project pj;
            pj.project_file = project_file;
            pj.sim.limits.set_bound(irt::time_domain::zero,
                                    irt::time_domain::from_real(horizon));
            irt::fatal::ensure(pj.set(ids, fs, gen_compo).has_value());
            irt::fatal::ensure(pj.save(fs, ids).has_value());
        });
    });

    irt::fatal::ensure((mod.fill_components().has_value()));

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
            irt::fatal::ensure((exp_pj.has_value()));
            irt::fatal::ensure((sim.assign(std::move(*exp_pj)).has_value()));
        });

        irt::fatal::ensure(sim.factors.size() == 5u);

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

        irt::fatal::ensure((r.lambda_pos >= 0 and r.nb_pos >= 0 and
                            r.mode_pos >= 0 and r.up_pos >= 0 and
                            r.down_pos >= 0));
        irt::fatal::ensure(sim.selections.size() == 2u);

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

        sim.replications                     = replications;
        sim.file_id                          = project_file;
        ids.component_descriptions[compo_id] = irt::description_str(
          "Psi + Delta of the policy agent: a simulation wrapper of "
          "policy-gen whose actions are threshold pairs (n-up, n-down), "
          "including always mu1 (1e9, 1e9) and always mu2 (-1, -2), each "
          "simulated with R replications on common random numbers over the "
          "horizon h (R = 10 and h = 50 in the article). The selected pair "
          "goes out to the threshold policy of the real queue.");
        ids.component_file_paths[compo_id].file = sim_file;

        mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure((mod.save(ids, fs, compo_id).has_value()));
        });

        return compo_id;
    });

    irt::fatal::ensure((mod.fill_components().has_value()));

    return r;
}

/// belief_threshold: the belief (a period, port 0) selects the thresholds of
/// the real policy: always mu2 (-1, -2) if 1 / period > mu1, otherwise
/// (up, down). The thresholds go out on the ports 0 and 1.
void fill_selector(irt::hierarchical_state_machine& m,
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

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u));
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(2u, 0u)); // lambda_hat > mu1
    st[2].condition.set_less(hsm_var::port_0, hsm_var::hsm_constant_0);
    st[2].if_transition   = 3u;
    st[2].else_transition = 4u;

    irt::fatal::ensure(!!m.set_state(3u, 0u));
    st[3].enter_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_1);
    st[3].exit_action.set_output(hsm_var::port_1, hsm_var::hsm_constant_2);
    st[3].if_transition = 1u;

    irt::fatal::ensure(!!m.set_state(4u, 0u));
    st[4].enter_action.set_output(hsm_var::port_0, hsm_var::hsm_constant_3);
    st[4].exit_action.set_output(hsm_var::port_1, hsm_var::hsm_constant_4);
    st[4].if_transition = 1u;
}

/// Omega_theta by gradient: lambda -= eta 2 (a - 1 / lambda) / lambda^2 at
/// each arrival (port 0), the new lambda goes out on port 0. A HSM has no
/// clock: a timer armed at T0 = 1e6 is a stopwatch, the inter-arrival is
/// a = T0 - remaining. (a - 1/l) / l^2 is computed as (a l - 1) / l^3.
void fill_gradient(irt::hierarchical_state_machine& m,
                   const irt::real                  eta) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = 1e6;
    m.constants[1] = 2.0 * eta;
    m.constants[2] = 1.0;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u)); // start the stopwatch
    st[1].enter_action.set_affect(hsm_var::var_timer, hsm_var::hsm_constant_0);
    st[1].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(2u, 0u));
    st[2].condition.set_timer();
    st[2].if_transition   = 1u;
    st[2].else_transition = 3u;

    irt::fatal::ensure(!!m.set_state(3u, 0u)); // r2 = a
    st[3].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[3].exit_action.set_minus(hsm_var::var_r2, hsm_var::var_timer);
    st[3].if_transition = 4u;

    irt::fatal::ensure(!!m.set_state(4u, 0u)); // r2 = a l - 1
    st[4].enter_action.set_multiplies(hsm_var::var_r2, hsm_var::var_r1);
    st[4].exit_action.set_minus(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[4].if_transition = 5u;

    irt::fatal::ensure(!!m.set_state(5u, 0u));
    st[5].enter_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[5].exit_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[5].if_transition = 6u;

    irt::fatal::ensure(!!m.set_state(6u, 0u)); // r2 = 2 eta (a l - 1) / l^3
    st[6].enter_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[6].exit_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[6].if_transition = 7u;

    irt::fatal::ensure(!!m.set_state(7u, 0u));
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
void fill_projected_gradient(irt::hierarchical_state_machine& m,
                             const irt::real                  eta) noexcept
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

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u, 2u)); // the stopwatch
    st[1].condition.set_timer();
    st[1].if_transition   = 1u;
    st[1].else_transition = 3u;

    irt::fatal::ensure(!!m.set_state(2u, 1u)); // a belief: kept on the port 1
    st[2].condition.set(0b0100u, 0b0100u);
    st[2].if_action.set_reset();

    irt::fatal::ensure(!!m.set_state(3u, 0u)); // r2 = a
    st[3].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[3].exit_action.set_minus(hsm_var::var_r2, hsm_var::var_timer);
    st[3].if_transition = 4u;

    irt::fatal::ensure(!!m.set_state(4u, 0u)); // r2 = a theta - 1
    st[4].enter_action.set_multiplies(hsm_var::var_r2, hsm_var::var_r1);
    st[4].exit_action.set_minus(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[4].if_transition = 5u;

    irt::fatal::ensure(!!m.set_state(5u, 0u));
    st[5].enter_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[5].exit_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[5].if_transition = 6u;

    irt::fatal::ensure(
      !!m.set_state(6u, 0u)); // r2 = 2 eta (a theta - 1) / theta^3
    st[6].enter_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[6].exit_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[6].if_transition = 7u;

    irt::fatal::ensure(!!m.set_state(7u, 0u)); // r1 = lambda_o
    st[7].enter_action.set_minus(hsm_var::var_r1, hsm_var::var_r2);
    st[7].exit_action.set_output(hsm_var::port_1, hsm_var::var_r1);
    st[7].if_transition = 8u;

    irt::fatal::ensure(!!m.set_state(8u, 0u)); // no belief yet: the prior
    st[8].condition.set_equal_to(hsm_var::port_1, 0.0f);
    st[8].if_transition   = 9u;
    st[8].else_transition = 10u;

    irt::fatal::ensure(!!m.set_state(9u, 0u));
    st[9].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[9].if_transition = 11u;

    irt::fatal::ensure(!!m.set_state(10u, 0u)); // lambda_B
    st[10].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[10].exit_action.set_divides(hsm_var::var_r2, hsm_var::port_1);
    st[10].if_transition = 11u;

    irt::fatal::ensure(!!m.set_state(11u, 0u)); // 0.8 lambda_B, 0.2 lambda_o
    st[11].enter_action.set_multiplies(hsm_var::var_r2,
                                       hsm_var::hsm_constant_4);
    st[11].exit_action.set_multiplies(hsm_var::var_r1, hsm_var::hsm_constant_5);
    st[11].if_transition = 12u;

    irt::fatal::ensure(!!m.set_state(12u, 0u));
    st[12].enter_action.set_plus(hsm_var::var_r1, hsm_var::var_r2);
    st[12].if_transition = 13u;

    irt::fatal::ensure(!!m.set_state(13u, 0u)); // the projection
    st[13].condition.set_less(hsm_var::var_r1, hsm_var::hsm_constant_6);
    st[13].if_transition   = 14u;
    st[13].else_transition = 15u;

    irt::fatal::ensure(!!m.set_state(14u, 0u));
    st[14].enter_action.set_affect(hsm_var::var_r1, hsm_var::hsm_constant_6);
    st[14].exit_action.set_plus(hsm_var::var_i1, 1);
    st[14].if_transition = 17u;

    irt::fatal::ensure(!!m.set_state(15u, 0u));
    st[15].condition.set_greater(hsm_var::var_r1, hsm_var::hsm_constant_7);
    st[15].if_transition   = 16u;
    st[15].else_transition = 17u;

    irt::fatal::ensure(!!m.set_state(16u, 0u));
    st[16].enter_action.set_affect(hsm_var::var_r1, hsm_var::hsm_constant_7);
    st[16].exit_action.set_plus(hsm_var::var_i1, 1);
    st[16].if_transition = 17u;

    irt::fatal::ensure(!!m.set_state(17u, 0u)); // the period 1 / theta
    st[17].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[17].exit_action.set_divides(hsm_var::var_r2, hsm_var::var_r1);
    st[17].if_transition = 18u;

    irt::fatal::ensure(
      !!m.set_state(18u, 0u)); // send it, restart the stopwatch
    st[18].enter_action.set_output(hsm_var::port_0, hsm_var::var_r2);
    st[18].exit_action.set_affect(hsm_var::var_timer, hsm_var::hsm_constant_0);
    st[18].if_transition = 1u;
}

/// Without C: the period 1 / lambda (port 0) goes out as is.
void fill_inverse(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    m.constants[0] = 1.0;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u));
    st[1].condition.set(0b1000u, 0b1000u);
    st[1].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(2u, 0u));
    st[2].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[2].exit_action.set_divides(hsm_var::var_r2, hsm_var::port_0);
    st[2].if_transition = 3u;

    irt::fatal::ensure(!!m.set_state(3u, 0u));
    st[3].enter_action.set_output(hsm_var::port_0, hsm_var::var_r2);
    st[3].if_transition = 1u;
}

/// The clock of the decisions with a period r1 = T_d: a tick of value 0
/// (d_r = 0) on port 0, T_d on port 1. A new T_d on port 0 applies to the
/// next period.
void fill_clock(irt::hierarchical_state_machine& m) noexcept
{
    constexpr auto none = irt::hierarchical_state_machine::invalid_state_id;

    auto& st = m.states;

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u));
    st[1].enter_action.set_affect(hsm_var::var_timer, hsm_var::var_r1);
    st[1].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(2u, 0u));
    st[2].condition.set_timer();
    st[2].if_transition   = 3u;
    st[2].else_transition = 4u;

    irt::fatal::ensure(!!m.set_state(3u, 0u)); // the tick
    st[3].enter_action.set_output(hsm_var::port_0, 0);
    st[3].exit_action.set_output(hsm_var::port_1, hsm_var::var_r1);
    st[3].if_transition = 1u;

    irt::fatal::ensure(!!m.set_state(4u, 0u)); // a new period
    st[4].enter_action.set_affect(hsm_var::var_r1, hsm_var::port_0);
    st[4].if_transition = 2u;
}

/// Omega_pi: at each tick (port 2 gives T_d), the anticipation error is
/// e = |n (port 0) - L predicted by the last decision (port 1)|. Its mean on
/// blocks of K = 3 decisions halves T_d if > a_high, doubles it if < a_low;
/// the new T_d is bounded in [t_min, t_max] (C) and goes out on port 0.
void fill_omega_pi(irt::hierarchical_state_machine& m,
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

    irt::fatal::ensure(!!m.set_state(0u, none, 1u));

    irt::fatal::ensure(!!m.set_state(1u, 0u)); // a tick
    st[1].condition.set(0b0010u, 0b0010u);
    st[1].if_transition = 2u;

    irt::fatal::ensure(!!m.set_state(2u, 0u)); // r1 = n - L
    st[2].enter_action.set_affect(hsm_var::var_r1, hsm_var::port_0);
    st[2].exit_action.set_minus(hsm_var::var_r1, hsm_var::port_1);
    st[2].if_transition = 3u;

    irt::fatal::ensure(!!m.set_state(3u, 0u)); // |r1|
    st[3].condition.set_less(hsm_var::var_r1, 0.0f);
    st[3].if_transition   = 4u;
    st[3].else_transition = 5u;

    irt::fatal::ensure(!!m.set_state(4u, 0u));
    st[4].enter_action.set_negate(hsm_var::var_r1, hsm_var::var_r1);
    st[4].if_transition = 5u;

    irt::fatal::ensure(!!m.set_state(5u, 0u));
    st[5].enter_action.set_plus(hsm_var::var_r2, hsm_var::var_r1);
    st[5].exit_action.set_plus(hsm_var::var_i1, 1);
    st[5].if_transition = 6u;

    irt::fatal::ensure(!!m.set_state(6u, 0u)); // a block of K decisions
    st[6].condition.set_less(hsm_var::var_i1, 3);
    st[6].if_transition   = 1u;
    st[6].else_transition = 7u;

    irt::fatal::ensure(!!m.set_state(7u, 0u)); // A_K
    st[7].enter_action.set_divides(hsm_var::var_r2, hsm_var::hsm_constant_0);
    st[7].exit_action.set_affect(hsm_var::var_i1, 0);
    st[7].if_transition = 8u;

    irt::fatal::ensure(!!m.set_state(8u, 0u));
    st[8].condition.set_greater(hsm_var::var_r2, hsm_var::hsm_constant_1);
    st[8].if_transition   = 9u;
    st[8].else_transition = 10u;

    irt::fatal::ensure(!!m.set_state(9u, 0u)); // halve
    st[9].enter_action.set_affect(hsm_var::var_r2, hsm_var::port_2);
    st[9].exit_action.set_divides(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[9].if_transition = 12u;

    irt::fatal::ensure(!!m.set_state(10u, 0u));
    st[10].condition.set_less(hsm_var::var_r2, hsm_var::hsm_constant_2);
    st[10].if_transition   = 11u;
    st[10].else_transition = 15u;

    irt::fatal::ensure(!!m.set_state(11u, 0u)); // double
    st[11].enter_action.set_affect(hsm_var::var_r2, hsm_var::port_2);
    st[11].exit_action.set_multiplies(hsm_var::var_r2, hsm_var::hsm_constant_3);
    st[11].if_transition = 12u;

    irt::fatal::ensure(!!m.set_state(12u, 0u)); // C: lower bound
    st[12].condition.set_less(hsm_var::var_r2, hsm_var::hsm_constant_4);
    st[12].if_transition   = 13u;
    st[12].else_transition = 14u;

    irt::fatal::ensure(!!m.set_state(13u, 0u));
    st[13].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_4);
    st[13].if_transition = 14u;

    irt::fatal::ensure(!!m.set_state(14u, 0u)); // C: upper bound
    st[14].condition.set_greater(hsm_var::var_r2, hsm_var::hsm_constant_5);
    st[14].if_transition   = 16u;
    st[14].else_transition = 17u;

    irt::fatal::ensure(!!m.set_state(16u, 0u));
    st[16].enter_action.set_affect(hsm_var::var_r2, hsm_var::hsm_constant_5);
    st[16].if_transition = 17u;

    irt::fatal::ensure(!!m.set_state(17u, 0u)); // the new T_d
    st[17].enter_action.set_output(hsm_var::port_0, hsm_var::var_r2);
    st[17].exit_action.set_affect(hsm_var::var_r2, 0.0f);
    st[17].if_transition = 1u;

    irt::fatal::ensure(!!m.set_state(15u, 0u)); // T_d unchanged
    st[15].enter_action.set_affect(hsm_var::var_r2, 0.0f);
    st[15].if_transition = 1u;
}

void build_closed_loop(closed_loop_model&        m,
                       const closed_loop_config& cfg) noexcept
{
    irt::fatal::ensure((m.temp_path.success()));

    auto dir_id = irt::dir_path_id{ 0 };

    m.mod.files.write([&](auto& fs) {
        const auto reg_id                   = fs.alloc_registred("temp", 0);
        fs.registred_paths.get(reg_id).path = m.temp_path.c_str();

        dir_id                          = fs.alloc_dir(reg_id);
        fs.dir_paths.get(dir_id).parent = reg_id;
        fs.dir_paths.get(dir_id).path   = "closed-loop";

        fs.create_directories(reg_id);
        fs.create_directories(dir_id);
    });

    m.top = build_closed_loop(m.mod, dir_id, cfg);
}

irt::component_id build_closed_loop(irt::modeling&            mod,
                                    const irt::dir_path_id    dir_id,
                                    const closed_loop_config& cfg) noexcept
{
    using P = closed_loop_parameters;
    using T = closed_loop_theta;

    const auto agent    = cfg.policy == closed_loop_policy::agent;
    const auto belief   = cfg.policy == closed_loop_policy::belief_threshold;
    const auto policy   = agent and cfg.policies;
    const auto gradient = cfg.theta != T::smoothing;

    // Psi + Delta: the supervisor.
    const irt::real mu[]   = { P::mu1, P::mu2 };
    const irt::real cost[] = { 0.0, 3.0 };

    const auto supervisor = agent and not policy
                              ? build_supervisor(
                                  mod, dir_id,
                                  { .mu       = mu,
                                    .cost     = cost,
                                    .horizon  = cfg.horizon,
                                    .criteria = irt::criteria_type::time_mean,
                                    .norm     = irt::norm_type::none,
                                    .replications    = cfg.replications,
                                    .initial_clients = cfg.initial_clients })
                              : supervisor_model{};

    // Only the machines of the configuration: the files of a directory are
    // the components of the experiment.
    const auto hsm = [&](const bool needed, const char* file,
                         const std::string_view description, auto&& fill) {
        return needed ? make_hsm_component(mod, dir_id, file, description, fill)
                      : irt::undefined<irt::component_id>();
    };

    const auto halving      = agent and cfg.halving;
    const auto with_counter = belief or
                              (agent and (policy or cfg.initial_clients));

    const auto omega_b = hsm(
      agent or belief, "omega-b.irt",
      "Omega_B, belief revision: counts the arrivals (port 0) during a "
      "window W; at its end, the empirical period p_w = W / count goes out "
      "on port 1 and the believed period r1 is replaced by p_w when "
      "|p_w - r1| > epsilon_0 (screened revision). The belief goes out on "
      "port 0 after each window; a window without arrival gives no "
      "information.",
      [&](auto& machine) { fill_omega_b(machine, cfg.window, cfg.epsilon); });
    const auto fusion = hsm(
      agent and not gradient, "fusion.irt",
      "Omega_theta and C: receives the belief (port 0) and p_w (port 1) "
      "in the same bag; the slow estimate r1 moves toward p_w "
      "(r1 += eta (p_w - r1)), the merge 0.8 belief + 0.2 r1 is projected "
      "on the admissible periods [0.2, 20] and goes out on port 0 as the "
      "period of the arrivals of the inner model.",
      [&](auto& machine) {
          fill_fusion(machine, cfg.eta, cfg.bounds ? P::period_min : 0.0,
                      cfg.bounds ? P::period_max : 1e30, cfg.w_belief,
                      cfg.w_slow);
      });
    const auto hysteresis = hsm(
      cfg.policy == closed_loop_policy::hysteresis, "hysteresis.irt",
      "Hysteresis policy (baseline without agent): i1 counts the "
      "clients (arrivals on port 0, departures on port 1) and i2 is the "
      "mode; the rate mu2 goes out when n > up in mu1, mu1 when n < down "
      "in mu2.",
      [&](auto& machine) { fill_hysteresis(machine, cfg.up, cfg.down); });
    const auto client_count = hsm(
      with_counter, "client-count.irt",
      "n_B: i1 counts the clients believed present (arrivals on "
      "port 0, departures on port 1) and goes out on port 0 after each "
      "change.",
      [](auto& machine) { fill_client_count(machine); });
    const auto inner_count = hsm(
      policy, "inner-count.irt",
      "Counter of the inner model of the policy agent: n starts from "
      "n_B (port 2, at t = 0), then counts the arrivals (port 0) and the "
      "departures (port 1), and goes out on port 0 after each change.",
      [](auto& machine) { fill_inner_count(machine); });
    const auto threshold_policy = hsm(
      policy or belief, "policy.irt",
      "Threshold policy: i1 is the number of clients (port 0), the "
      "thresholds (up, down) arrive on the ports 2 and 3, i2 is the mode "
      "(0 mu1, 1 mu2, -1 unknown). Each message evaluates the policy: mu2 "
      "goes out if n > up and the mode is not mu2, mu1 if n < down and the "
      "mode is not mu1; (1e9, 1e9) is always mu1, (-1, -2) always mu2.",
      [](auto& machine) { fill_policy(machine); });
    const auto selector = hsm(
      belief, "selector.irt",
      "Belief threshold (control without simulation): the believed "
      "period (port 0) selects the thresholds of the real policy, always "
      "mu2 (-1, -2) when the believed rate 1 / period exceeds mu1, "
      "otherwise (up, down); the thresholds go out on the ports 0 and 1.",
      [&](auto& machine) { fill_selector(machine, cfg.up, cfg.down); });
    const auto gradient_hsm = hsm(
      cfg.theta == T::gradient_without_c, "gradient.irt",
      "Omega_theta by gradient, without C: at each arrival (port 0), "
      "lambda -= eta 2 (a - 1 / lambda) / lambda^2 with the inter-arrival "
      "a measured by a stopwatch (a timer armed at 1e6); the new lambda "
      "goes out on port 0 and may become negative.",
      [](auto& machine) { fill_gradient(machine, 0.01); });
    const auto projected_gradient = hsm(
      cfg.theta == T::gradient_with_c, "projected-gradient.irt",
      "Omega_theta by gradient with C: at each inter-arrival a, "
      "lambda_o = theta - eta 2 (a - 1 / theta) / theta^2, then "
      "theta = proj([0.05, 5], 0.8 lambda_B + 0.2 lambda_o) with lambda_B "
      "the inverse of the belief (port 1). r1 is theta, i1 counts the "
      "active projections, lambda_o goes out on port 1 and the period "
      "1 / theta on port 0.",
      [](auto& machine) { fill_projected_gradient(machine, 0.01); });
    const auto inverse = hsm(
      cfg.theta == T::gradient_without_c, "inverse.irt",
      "Without C: the period 1 / lambda of the gradient (port 0) goes "
      "out as is, even when lambda is negative.",
      [](auto& machine) { fill_inverse(machine); });
    const auto clock_hsm = hsm(
      halving, "clock.irt",
      "Clock of the decisions with the period r1 = T_d: a tick of value 0 "
      "(d_r = 0) goes out on port 0 and T_d on port 1; a new T_d received "
      "on port 0 applies to the next period.",
      [](auto& machine) { fill_clock(machine); });
    const auto omega_pi = hsm(
      halving, "omega-pi.irt",
      "Omega_pi: at each tick (port 2 gives T_d), the anticipation "
      "error is |n (port 0) - L predicted by the last decision (port 1)|; "
      "its mean over blocks of 3 decisions halves T_d above 2 and doubles "
      "it below 0.5, and the new T_d, bounded by C in [1, 16] when C is "
      "present, goes out on port 0.",
      [&](auto& machine) {
          fill_omega_pi(machine, 2.0, 0.5, cfg.halving_bounds ? 1.0 : 0.0,
                        cfg.halving_bounds ? 16.0 : 1e300);
      });

    const auto policies   = policy ? build_policy_supervisor(
                                     mod, dir_id, inner_count, threshold_policy,
                                     cfg.actions_up, cfg.actions_down,
                                     cfg.horizon, cfg.replications)
                                   : policy_supervisor_model{};
    const auto lambda_pos = policy ? policies.lambda_pos
                                   : supervisor.lambda_pos;
    const auto sim_compo  = policy ? policies.sim_compo : supervisor.sim_compo;

    const auto top_file = mod.files.write([&](auto& fs) {
        return fs.alloc_file(dir_id, "closed-loop.irt",
                             irt::file_type::component_file);
    });

    return mod.ids.write([&](auto& ids) {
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

        constexpr auto never = irt::time_domain::infinity;

        using child_t = std::remove_reference_t<decltype(gen.alloc(
          irt::dynamics_type::constant))>;

        // The names show the children in the graphical interface; the
        // observable ones are plotted by the projects of generate().
        const auto name = [&](child_t& child, const std::string_view child_name,
                              const bool observable = false) {
            gen.children_names[gen.children.get_id(child)] = irt::name_str(
              child_name);
            if (observable)
                child.flags.set(irt::child_flags::observable);
        };

        // A state machine is not plotted: its sample holds its state and its
        // registers. The values it sends are recorded by counters.
        struct observed_output {
            child_t* from = nullptr;
            int      port = 0;
        };
        observed_output rate_out, belief_out, period_out, decision_period_out;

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
        name(gen_a, "gen-a");
        name(gen_b, "gen-b");

        // An exponential first delay at t = 500 keeps a Poisson process.
        auto& restart_b = gen.alloc(irt::dynamics_type::generator);
        param(restart_b).set_generator_ta(src[4]).set_generator_value(src[2]);
        name(restart_b, "restart-b");

        auto& stop_b0 = gen.alloc(irt::dynamics_type::constant);
        auto& stop_b1 = gen.alloc(irt::dynamics_type::constant);
        param(stop_b0).set_constant(1e9, 0.0);
        param(stop_b1).set_constant(1e9, 1000.0);
        name(stop_b0, "stop-b0");
        name(stop_b1, "stop-b1");

        auto& queue = gen.alloc(irt::dynamics_type::single_server_queue);
        param(queue)
          .set_single_server_queue_ta(src[3])
          .set_single_server_queue_rate(
            cfg.policy == closed_loop_policy::mu2 ? P::mu2 : P::mu1);
        name(queue, "queue", true);

        const auto connect = [&](auto& from, int out, auto& to,
                                 int in) noexcept {
            irt::fatal::ensure(
              gen.connect(from, { .model = out }, to, { .model = in })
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
            name(h, "hysteresis");
            rate_out = { &h, 0 };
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
            name(real, "policy");
            name(up0, "n-up0");
            name(down0, "n-down0");
            rate_out = { &real, 0 };
            connect(up0, 0, real, 2);
            connect(down0, 0, real, 3);
            connect(real, 0, queue, irt::single_server_queue::x_rate);
            return real;
        };

        const auto counter_of_clients = [&]() -> auto& {
            auto& count = hsm_wrapper(client_count, 0, 0, 0.0, 0.0);
            name(count, "client-count");
            arrivals_to(count, 0);
            connect(queue, 0, count, 1);
            return count;
        };

        // ---- The control without simulation.
        if (belief) {
            auto& omega = hsm_wrapper(omega_b, 0, 0, P::prior_period, 0.0);
            auto& sel   = hsm_wrapper(selector, 0, 0, 0.0, 0.0);
            name(omega, "omega-b");
            name(sel, "selector");
            belief_out  = { &omega, 0 };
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
            name(sim_w, "supervisor");
            name(decisions, "decisions", true);

            // The belief and the slow estimate.
            auto& omega = hsm_wrapper(omega_b, 0, 0, P::prior_period, 0.0);
            arrivals_to(omega, 0);
            name(omega, "omega-b");
            belief_out = { &omega, 0 };

            switch (cfg.theta) {
            case T::smoothing: {
                auto& c = hsm_wrapper(fusion, 0, 0, P::prior_period, 0.0);
                name(c, "c");
                period_out = { &c, 0 };
                connect(omega, 0, c, 0);
                connect(omega, 1, c, 1);
                connect(c, 0, sim_w, 2 + lambda_pos);
            } break;

            case T::gradient_with_c: {
                // The stopwatch starts at t = 0 with the timer of 1e6.
                auto& c = gen.alloc(irt::dynamics_type::hsm_wrapper);
                param(c).set_hsm_wrapper(ordinal(projected_gradient));
                param(c).set_hsm_wrapper(0, marker_fusion,
                                         1.0 / P::prior_period, 0.0,
                                         irt::time{ 1e6 });
                name(c, "c");
                period_out = { &c, 0 };
                arrivals_to(c, 0);
                connect(omega, 0, c, 1);
                connect(c, 0, sim_w, 2 + lambda_pos);
            } break;

            case T::gradient_without_c: {
                auto& g   = hsm_wrapper(gradient_hsm, 0, marker_gradient,
                                        1.0 / P::prior_period, 0.0);
                auto& inv = hsm_wrapper(inverse, 0, 0, 0.0, 0.0);
                name(g, "gradient");
                name(inv, "inverse");
                period_out = { &inv, 0 };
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
                name(clock, "clock");
                name(pi, "omega-pi");
                decision_period_out = { &pi, 0 };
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
                name(clock, "clock");
                connect(clock, 0, sim_w, 0);
                connect(clock, 0, sim_w, 1);
            }

            if (policy) {
                auto& real  = real_policy(cfg.actions_up[0],
                                          cfg.actions_down[0]);
                auto& count = counter_of_clients();

                connect(count, 0, real, 0);
                // Without n_B, the factor n-b keeps 0: the projections start
                // from an empty queue.
                if (cfg.initial_clients)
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
                rate_out = { &sim_w, supervisor.mu_pos };

                // n_B for the initial state of the projections.
                if (cfg.initial_clients) {
                    auto& count = counter_of_clients();
                    connect(count, 0, sim_w, 2 + supervisor.nb_pos);
                }
            }
        }

        // Allocated last: the models above keep their identifiers.
        const auto observed_counter = [&](const observed_output& out,
                                          const std::string_view counter_name) {
            if (not out.from)
                return;

            auto& c = gen.alloc(irt::dynamics_type::counter);
            param(c).integers[irt::counter_tag::i_obs_type] = ordinal(
              irt::counter::observation_type::last_value);
            name(c, counter_name, true);
            connect(*out.from, out.port, c, 0);
        };
        observed_counter(rate_out, "rate");
        observed_counter(belief_out, "belief");
        observed_counter(period_out, "period");
        observed_counter(decision_period_out, "decision-period");

        ids.component_descriptions[compo_id] = irt::description_str(
          cfg.description);
        ids.component_file_paths[compo_id].file = top_file;
        mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure(mod.save(ids, fs, compo_id).has_value());
        });
        return compo_id;
    });
}

/// The name of the errors of the experiment.
error_string error_name(const irt::error_code ec) noexcept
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

    char       buffer[error_string::capacity()];
    const auto ret = fmt::format_to_n(buffer, sizeof(buffer), "{}:{}:{}",
                                      irt::category_name(ec.cat()), ec.value(),
                                      name);
    return error_string(
      std::string_view(buffer, std::min(ret.size, sizeof(buffer))));
}

closed_loop_result run_closed_loop(closed_loop_model&        m,
                                   const closed_loop_config& cfg,
                                   const irt::u64            seed,
                                   const double              horizon,
                                   const closed_loop_guard   guard) noexcept
{
    using P = closed_loop_parameters;

    closed_loop_result r;

    irt::project pj;
    m.mod.ids.read([&](const auto& ids, auto) {
        m.mod.files.read([&](const auto& fs, auto) {
            irt::fatal::ensure((pj.set(ids, fs, m.top).has_value()));
        });
    });

    // The replication: the seed of the environment and of the projections.
    pj.sim.srcs.seed = 0x9E3779B97F4A7C15ull * (seed + 1u);
    pj.sim.limits.set_bound(irt::time_domain::zero,
                            irt::time_domain::from_real(horizon));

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
        if (mdl.type == irt::dynamics_type::counter) {
            const auto& c = irt::get_dyn<irt::counter>(mdl);
            if (c.type == irt::counter::observation_type::event_number)
                decisions = &c;
        }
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
    irt::fatal::ensure((queue != nullptr));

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
            r.failure_time = irt::time_domain::to_real(pj.sim.current_time());
            break;
        }

        ++r.steps;
        const auto t = std::min(
          irt::time_domain::to_real(pj.sim.current_time()), horizon);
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
            r.failure_time = irt::time_domain::to_real(pj.sim.current_time());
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

paired_test compare(std::span<const double> x,
                    std::span<const double> y) noexcept
{
    paired_test         r;
    irt::vector<double> d;
    for (std::size_t i = 0; i < std::min(x.size(), y.size()); ++i)
        if (not std::isnan(x[i]) and not std::isnan(y[i])) {
            d.push_back(x[i] - y[i]);
            r.wins += x[i] < y[i];
            r.losses += x[i] > y[i];
        }

    r.n = d.size();
    if (r.n < 2)
        return r;

    const auto s  = compute_mean_sd(d);
    const auto se = s.sd / std::sqrt(static_cast<double>(r.n));
    r.mean        = s.mean;
    r.half        = half_width_95(s);
    r.p_t         = se > 0 ? 2.0 * t_sf(std::abs(s.mean) / se, s.n - 1.0) : 1.0;
    r.p_sign      = sign_test(r.wins, r.wins + r.losses);

    return r;
}

void holm(std::span<paired_test> tests) noexcept
{
    irt::vector<double> p(tests.size(), irt::reserve_tag);
    for (const auto& t : tests)
        p.push_back(t.p_t);

    irt::vector<double> adjusted(tests.size(), 0.0);
    holm(p, adjusted);
    for (std::size_t i = 0; i < tests.size(); ++i)
        tests[i].p_t_holm = adjusted[i];
}

} // namespace irt::dama
