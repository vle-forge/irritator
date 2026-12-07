// Copyright (c) 2025 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/format.hpp>

#include <chrono>

namespace irt {

/// Adds the wall clock duration of its life to a counter of nanoseconds.
class scoped_timer
{
public:
    explicit scoped_timer(u64& ns) noexcept
      : m_ns(ns)
      , m_start(std::chrono::steady_clock::now())
    {}

    scoped_timer(const scoped_timer&)            = delete;
    scoped_timer& operator=(const scoped_timer&) = delete;

    ~scoped_timer() noexcept
    {
        m_ns += static_cast<u64>(
          std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - m_start)
            .count());
    }

private:
    u64&                                  m_ns;
    std::chrono::steady_clock::time_point m_start;
};

static void update_observations(simulation& sim) noexcept
{
    if (not sim.immediate_observers.empty())
        sim.tick_resamplers();
}

/// Appends the new points to the observations: they are cleared when the
/// embedded simulation starts again. After this call the resamplers keep no
/// output, so a dump of the simulation loses nothing.
static status copy_history(
  simulation&                                  sim,
  embedded_simulation::simulation_observation& sim_obs) noexcept
{
    sim.tick_resamplers();

    return sim.drain_observations([&](const observation_batch& b) -> status {
        auto* vec = sim_obs.get(b.obs.model());

        if (vec == nullptr)
            return success();

        const auto n = static_cast<int>(b.points.size());
        if (not vec->values.can_alloc(n) and
            not vec->values.template grow<2, 1>(n))
            return make_error(
              simulation_errc::simulation_wrapper_not_enough_memory);

        vec->integrate(b.raws);
        if (vec->keep_values)
            vec->values.insert(vec->values.end(), b.points.begin(),
                               b.points.end());
        return success();
    });
}

/// A sub-simulation is over when it reaches its end or when no event remains:
/// it is then finalized once and never runs again.
static bool is_over(const simulation& sim) noexcept
{
    return sim.current_time_expired() or sim.models.size() == 0;
}

/// Without any more event the date is infinite, and simulation::finalize()
/// needs a date: the date of the last event (see simulation_player).
static status finish(
  simulation&                                  sim,
  embedded_simulation::simulation_observation& sim_obs) noexcept
{
    if (time_domain::is_infinity(sim.current_time()))
        sim.current_time(sim.last_time());

    if (not time_domain::is_infinity(sim.current_time()))
        irt_check(sim.finalize());

    return copy_history(sim, sim_obs);
}

/// Runs each sub-simulation while @a keep_running(sim, start, steps) is true,
/// where @a start is its date before the run and @a steps the number of
/// bags already run.
template<typename Predicate>
static status run_each(embedded_simulation& embed_sims,
                       Predicate&&          keep_running) noexcept
{
    const scoped_timer timer(embed_sims.stats.run_ns);

    auto& sims    = embed_sims.embedded_sims.get<simulation>();
    auto& sim_obs = embed_sims.embedded_sims
                      .get<embedded_simulation::simulation_observation>();

    for (const auto id : embed_sims.embedded_sims) {
        const auto idx   = get_index(id);
        auto&      sim   = sims[idx];
        auto&      sim_o = sim_obs[idx];

        if (is_over(sim))
            continue;

        // The resamplers are drained from time to time: they keep their
        // outputs until a drain.
        constexpr int drain_period = 1024;

        const auto start = sim.current_time();
        for (int steps = 0;
             not is_over(sim) and keep_running(sim, start, steps); ++steps) {
            irt_check(sim.run());
            update_observations(sim);

            ++embed_sims.stats.steps;
            embed_sims.stats.transitions += sim.immediate_models.size();

            if (steps % drain_period == drain_period - 1)
                irt_check(copy_history(sim, sim_o));
        }

        irt_check(is_over(sim) ? finish(sim, sim_o) : copy_history(sim, sim_o));
    }

    return success();
}

static status run_complete(embedded_simulation& embed_sims) noexcept
{
    return run_each(embed_sims,
                    [](const simulation&, time, int) noexcept { return true; });
}

static status run_bag(embedded_simulation& embed_sims) noexcept
{
    return run_each(embed_sims, [](const simulation&, time,
                                   int steps) noexcept { return steps == 0; });
}

static status run_time(embedded_simulation& embed_sims) noexcept
{
    return run_each(embed_sims,
                    [](const simulation& sim, time start, int) noexcept {
                        return sim.current_time() == start;
                    });
}

static status run_until(embedded_simulation& embed_sims,
                        const time           until) noexcept
{
    return run_each(embed_sims,
                    [until](const simulation& sim, time, int) noexcept {
                        return sim.current_time() < until;
                    });
}

static status run_during(embedded_simulation& embed_sims,
                         const time           during) noexcept
{
    return run_each(embed_sims,
                    [during](const simulation& sim, time start, int) noexcept {
                        return sim.current_time() < start + during;
                    });
}

static status embedded_sims_alloc(embedded_simulation& embed_sims,
                                  const sz             nb_sims) noexcept
{
    debug::ensure(nb_sims >= 1);

    embed_sims.embedded_sims.clear();
    if (not embed_sims.embedded_sims.can_alloc(nb_sims) and
        not embed_sims.embedded_sims.grow<2, 1>(nb_sims))
        return make_error(
          simulation_errc::
            simulation_wrapper_too_many_embedded_simulation_error);

    embed_sims.input_parameters.clear();
    if (not embed_sims.input_parameters.reserve(embed_sims.factors.size()))
        return make_error(
          simulation_errc::
            simulation_wrapper_too_many_embedded_simulation_error);

    auto& sims    = embed_sims.embedded_sims.get<simulation>();
    auto& sim_obs = embed_sims.embedded_sims
                      .get<embedded_simulation::simulation_observation>();

    for (sz i = 0; i < nb_sims; ++i) {
        const auto id  = embed_sims.embedded_sims.alloc_id();
        const auto idx = get_index(id);

        sims[idx] = embed_sims.sim;
        sim_obs[idx].data.clear();

        for (const auto sel_id : embed_sims.selections) {
            const auto mdl_id = embed_sims.selections.get<model_id>(sel_id);

            // A model can be selected twice: the trajectory is needed if one
            // of its criteria is not the time mean.
            auto keep = false;
            for (const auto other : embed_sims.selections)
                if (embed_sims.selections.get<model_id>(other) == mdl_id and
                    embed_sims.selections.get<criteria_type>(other) !=
                      criteria_type::time_mean)
                    keep = true;

            embedded_simulation::embedded_model_observation obs;
            obs.keep_values = keep;
            sim_obs[idx].data.emplace_back(mdl_id, std::move(obs));
        }

        sim_obs[idx].sort();
    }

    return success();
}

/// The number of scenarios of a factor: the number of its values.
static sz factor_value_count(const embedded_simulation& embed_sims,
                             const factor_id            id) noexcept
{
    switch (embed_sims.factors.get<factor_type>(id)) {
    case factor_type::single:
    case factor_type::single_add:
    case factor_type::single_mult:
        return 1u;

    case factor_type::fixed:
    case factor_type::fixed_add:
    case factor_type::fixed_mult:
        return embed_sims.factors.get<fixed_factor>(id).values.size();

    case factor_type::random:
    case factor_type::random_add:
    case factor_type::random_mult:
        return embed_sims.factors.get<random_factor>(id).count;
    }

    unreachable();
}

/// The seed of the replication @a r: a splitmix64 step of the seed of the
/// wrapper mixed with @a r.
static u64 replication_seed(const u64 seed, const u32 r) noexcept
{
    auto z = seed + (static_cast<u64>(r) + 1u) * 0x9E3779B97F4A7C15ull;
    z      = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z      = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

/// A term of the cartesian product of the scenarios: a factor without group
/// or all the factors of a group, which advance together.
struct factor_unit {
    u32 group    = 0u;
    sz  count    = 0u;
    sz  position = 0u;
};

/// Fills @a units in the order of the factors and @a unit_of, the unit of each
/// factor in the order of the factors.
static status build_factor_units(const embedded_simulation& embed_sims,
                                 vector<factor_unit>&       units,
                                 vector<u32>&               unit_of) noexcept
{
    units.clear();
    unit_of.clear();

    const auto n = embed_sims.factors.size();
    if (not units.reserve(n) or not unit_of.reserve(n))
        return make_error(
          simulation_errc::simulation_wrapper_not_enough_memory);

    for (const auto id : embed_sims.factors) {
        const auto group = embed_sims.factors.get<factor_link>(id).group;
        const auto count = factor_value_count(embed_sims, id);

        auto found = units.size();
        if (group != 0u)
            for (sz u = 0; u < units.size(); ++u)
                if (units[u].group == group)
                    found = u;

        if (found == units.size()) {
            units.push_back(factor_unit{ .group = group, .count = count });
        } else if (units[found].count != count) {
            return make_error(
              simulation_errc::simulation_wrapper_factor_link_error);
        }

        unit_of.push_back(static_cast<u32>(found));
    }

    return success();
}

static status embedded_sims_copy_parameters(
  embedded_simulation& embed_sims) noexcept
{
    auto& sims = embed_sims.embedded_sims.get<simulation>();

    vector<factor_unit> units;
    vector<u32>         unit_of;
    irt_check(build_factor_units(embed_sims, units, unit_of));

    embed_sims.input_parameters.resize(embed_sims.factors.size());
    vector<factor_id> params(embed_sims.input_parameters.size());

    if (params.capacity() < embed_sims.factors.size() or
        embed_sims.input_parameters.size() < embed_sims.factors.size())
        return make_error(
          simulation_errc::
            simulation_wrapper_embedded_simulation_initialization_error);

    const auto& types  = embed_sims.factors.get<factor_type>();
    const auto& models = embed_sims.factors.get<model_id>();

    sz i = 0;
    for (const auto f_id : embed_sims.factors) {
        const auto f_idx = get_index(f_id);

        auto values = vector<real>{};

        switch (types[f_idx]) {
        case factor_type::single:
        case factor_type::single_add:
        case factor_type::single_mult:
            values.resize(1, embed_sims.factors.get<single_factor>(f_id).value);
            break;

        case factor_type::fixed:
        case factor_type::fixed_add:
        case factor_type::fixed_mult:
            values = embed_sims.factors.get<fixed_factor>(f_id).values;
            break;

        case factor_type::random:
        case factor_type::random_add:
        case factor_type::random_mult:
            values = embed_sims.factors.get<random_factor>(f_id).gen(
              embed_sims.seed);
            break;

        default:
            unreachable();
        }

        // The random generation may fail to allocate its values.
        if (values.size() != units[unit_of[i]].count)
            return make_error(
              simulation_errc::simulation_wrapper_not_enough_memory);

        params[i] = f_id;

        embed_sims.input_parameters[i].mdl_id = models[f_idx];
        embed_sims.input_parameters[i].values = std::move(values);

        ++i;
    }

    const auto replications = std::max(embed_sims.replications, 1u);
    u32        replication  = 0u;

    const auto scenarios = embed_sims.embedded_sims.size() / replications;
    embed_sims.scenario_factors.clear();
    if (not embed_sims.scenario_factors.resize(scenarios * params.size(), zero))
        return make_error(
          simulation_errc::simulation_wrapper_not_enough_memory);

    sz scenario = 0u;
    for (const auto id : embed_sims.embedded_sims) {
        // Common random numbers: the replication r of every scenario uses
        // the same seed.
        sims[id].srcs.seed = replication_seed(embed_sims.seed[0], replication);

        // First, copy the multiple parameters values into embedded simulation
        // parameters.

        for (sz i = 0, e = params.size(); i < e; ++i) {
            const auto mdl_id  = embed_sims.input_parameters[i].mdl_id;
            const auto mdl_idx = get_index(mdl_id);

            const auto f_id  = params[i];
            const auto type  = embed_sims.factors.get<factor_type>(f_id);
            const auto pos   = units[unit_of[i]].position;
            const auto value = embed_sims.input_parameters[i].values[pos];

            debug::ensure(embed_sims.factors.exists(f_id));

            const auto new_value = [&]() {
                switch (type) {
                case factor_type::single:
                case factor_type::fixed:
                case factor_type::random:
                    return embed_sims.input_parameters[i].value.has_value()
                             ? *embed_sims.input_parameters[i].value
                             : value;

                case factor_type::single_add:
                case factor_type::fixed_add:
                case factor_type::random_add:
                    return value +
                           (embed_sims.input_parameters[i].value.has_value()
                              ? *embed_sims.input_parameters[i].value
                              : 0.0);

                case factor_type::single_mult:
                case factor_type::fixed_mult:
                case factor_type::random_mult:
                    return value *
                           (embed_sims.input_parameters[i].value.has_value()
                              ? *embed_sims.input_parameters[i].value
                              : 1.0);

                default:
                    unreachable();
                }
            }();

            sims[id].parameters[mdl_idx].reals[0] = new_value;

            if (replication == 0u and scenario < scenarios)
                embed_sims
                  .scenario_factors[scenario * params.size() + i] = new_value;
        }

        // Second we advance the cross product of the units (the linked
        // factors share a position). For example for 3 units of 3 values:
        // step -> cross-product-vector
        // 0    -> [0 0 0]
        // 1    -> [1 0 0]
        // 2    -> [2 0 0]
        // 3    -> [0 1 0]
        // ...
        // 24    -> [0 2 2]
        // 25    -> [1 2 2]
        // 26    -> [2 2 2]

        // The replications of a scenario share its factor values.
        if (++replication < replications)
            continue;

        replication = 0u;
        ++scenario;

        for (auto& unit : units) {
            ++unit.position;

            if (unit.position < unit.count)
                break;

            unit.position = 0u;
        }
    }

    return success();
}

static status embedded_sims_init(embedded_simulation& embed_sims) noexcept
{
    auto& sims    = embed_sims.embedded_sims.get<simulation>();
    auto& sim_obs = embed_sims.embedded_sims
                      .get<embedded_simulation::simulation_observation>();

    for (const auto id : embed_sims.embedded_sims) {
        const auto idx = get_index(id);

        for (auto i = 0, e = length(sim_obs[idx].data); i != e; ++i)
            sim_obs[idx].data[i].value.reset(sims[idx].limits.begin());
    }

    for (const auto id : embed_sims.embedded_sims) {
        const auto idx = get_index(id);
        sims[idx].observers.clear();

        for (const auto sel_id : embed_sims.selections) {
            const auto mdl_id = embed_sims.selections.get<model_id>(sel_id);
            debug::ensure(sims[idx].models.exists(mdl_id));

            irt_check(sims[idx].observe(sims[idx].models.get(mdl_id)));
        }

        if (sims[idx].srcs.prepare().has_error())
            return make_error(
              simulation_errc::
                simulation_wrapper_embedded_simulation_source_error);

        if (sims[idx].initialize().has_error())
            return make_error(
              simulation_errc::
                simulation_wrapper_embedded_simulation_initialization_error);
    }

    return success();
}

simulation_wrapper::simulation_wrapper(const simulation_wrapper& other) noexcept
  : sim_id{ undefined<embedded_simulation_id>() }
  , run{ other.run }
{}

static auto compute_simulation_number(
  const embedded_simulation& embed_sims) noexcept -> expected<sz>
{
    vector<factor_unit> units;
    vector<u32>         unit_of;
    irt_check(build_factor_units(embed_sims, units, unit_of));

    auto nb = sz{ std::max(embed_sims.replications, 1u) };
    for (const auto& unit : units)
        nb *= unit.count;

    return nb;
}

/// The ports and the objective must match the component: the selections of
/// the objective and the ports of the factors and the selections.
static bool is_valid_objective(const embedded_simulation& embed_sims) noexcept
{
    const auto& obj = embed_sims.objective;
    const auto  n   = embed_sims.selections.size();

    switch (obj.method) {
    case optimization_method::simple:
        return embed_sims.selections.exists(obj.simple_params.primary);

    case optimization_method::epsilon_constrained:
        return embed_sims.selections.exists(
                 obj.epsilon_constrained_params.primary) and
               std::cmp_equal(obj.epsilon_constrained_params.epsilons.size(),
                              n) and
               std::cmp_equal(obj.epsilon_constrained_params.operations.size(),
                              n);

    case optimization_method::weighted_sum:
        return std::cmp_equal(obj.weighted_sum_params.types.size(), n) and
               std::cmp_equal(obj.weighted_sum_params.weights.size(), n);
    }

    return false;
}

status simulation_wrapper::initialize(simulation& sim) noexcept
{
    auto* embed_sims = sim.sims.try_to_get(sim_id);

    if (not embed_sims)
        return make_error(
          simulation_errc::simulation_wrapper_embedded_simulation_search_error);

    if (std::cmp_not_equal(x.size(), embed_sims->factors.size() + 2))
        return make_error(simulation_errc::simulation_wrapper_input_error);

    if (embed_sims->selections.empty() or
        std::cmp_not_equal(y.size(), embed_sims->factors.size() +
                                       embed_sims->selections.size()))
        return make_error(simulation_errc::simulation_wrapper_output_error);

    if (not is_valid_objective(*embed_sims))
        return make_error(
          simulation_errc::
            simulation_wrapper_embedded_simulation_initialization_error);

    // A factor without value (empty fixed values or random count) leaves no
    // scenario to simulate.
    const auto nb_sims = compute_simulation_number(*embed_sims);
    if (not nb_sims)
        return nb_sims.error();

    if (*nb_sims == 0)
        return make_error(simulation_errc::simulation_wrapper_input_error);

    embed_sims->stats = embedded_simulation::statistics{};
    {
        const scoped_timer timer(embed_sims->stats.alloc_ns);
        irt_check(embedded_sims_alloc(*embed_sims, *nb_sims)
                    .and_then(embedded_sims_copy_parameters, *embed_sims)
                    .and_then(embedded_sims_init, *embed_sims));
    }

    state = run_state::initialized;

    return success();
}

status simulation_wrapper::transition(simulation&           sim,
                                      [[maybe_unused]] time t,
                                      [[maybe_unused]] time e,
                                      time                  r) noexcept
{
    auto* embed_sims = sim.sims.try_to_get(sim_id);

    if (not embed_sims)
        return make_error(
          simulation_errc::simulation_wrapper_embedded_simulation_search_error);

    // The results were just sent (r == 0): wait for the next run message.
    // Otherwise the pending results keep their date.
    sigma = time_domain::is_zero(r) ? time_domain::infinity : r;

    const auto init_msg = get_message(sim, x[ordinal(input_init)]);
    const auto run_msg  = get_message(sim, x[ordinal(input_run)]);

    for (sz i = 0; i < embed_sims->input_parameters.size(); ++i) {
        const auto i_param_msg = get_message(sim, x[i + 2]);

        if (not i_param_msg.empty()) {
            embed_sims->input_parameters[i].value = i_param_msg.back()[0];
            state                                 = run_state::input_changed;
        }
    }

    if (not init_msg.empty()) {
        const scoped_timer timer(embed_sims->stats.reset_ns);
        const auto ret = embedded_sims_copy_parameters(*embed_sims)
                           .and_then(embedded_sims_init, *embed_sims);

        if (ret.has_error())
            return ret.error();

        state = run_state::initialized;
        sigma = time_domain::infinity;
    }

    if (run_msg.empty())
        return success();

    // The factors are copied into the sub-simulations at their
    // initialization: a new factor value restarts them.
    if (state == run_state::input_changed) {
        const scoped_timer timer(embed_sims->stats.reset_ns);
        const auto ret = embedded_sims_copy_parameters(*embed_sims)
                           .and_then(embedded_sims_init, *embed_sims);

        if (ret.has_error())
            return ret.error();

        state = run_state::initialized;
    }

    const auto time_param = time_domain::from_real(get_min_message(run_msg));

    // The value of the message delays the results except for the until run
    // type where it is a date of the sub-simulations.
    sigma = time_domain::is_infinity(time_param) or run == run_type::until
              ? time_domain::zero
              : time_param;

    switch (run) {
    case run_type::complete:
        if (state == run_state::initialized) {
            state   = run_state::running;
            auto st = run_complete(*embed_sims);
            state   = run_state::finish;
            return st;
        }
        return success();

    case run_type::bag:
        return run_bag(*embed_sims);

    case run_type::time:
        return run_time(*embed_sims);

    case run_type::until:
        return run_until(*embed_sims, time_param);

    case run_type::during:
        return run_during(*embed_sims, time_param);
    }

    return success();
}

/*

  Function to search the min, max, last min, last max

 */

/* * * * *
 *
 * compute result of a embedded_model_observation
 *
 * * * * */

void embedded_simulation::embedded_model_observation::reset(
  const time t) noexcept
{
    values.clear();
    integral = zero;
    start    = t;
    last_t   = t;
}

void embedded_simulation::embedded_model_observation::integrate(
  std::span<const raw_sample> raws) noexcept
{
    for (const auto& s : raws) {
        integral += s.value * time_domain::to_real(s.t - last_t);
        last_t = s.t;
    }
}

real embedded_simulation::embedded_model_observation::compute_result(
  const criteria_type type) const noexcept
{
    if (type == criteria_type::time_mean)
        return last_t > start ? integral / time_domain::to_real(last_t - start)
               : values.empty() ? std::numeric_limits<real>::quiet_NaN()
                                : values.back().value;

    if (values.empty())
        return std::numeric_limits<real>::quiet_NaN();

    auto ret = real{};

    switch (type) {
    case criteria_type::min_last:
        ret = values.back().value;
        break;

    case criteria_type::max_last:
        ret = values.back().value;
        break;

    case criteria_type::min:
        ret = std::numeric_limits<real>::max();

        for (auto i = 0, e = length(values); i != e; ++i)
            ret = std::min(ret, values[i].value);

        break;

    case criteria_type::max:
        ret = std::numeric_limits<real>::lowest();

        for (auto i = 0, e = length(values); i != e; ++i)
            ret = std::max(ret, values[i].value);

        break;

    case criteria_type::time_mean:
        unreachable();
    }

    return ret;
}

struct pos_in_objective_function {

    pos_in_objective_function(u32 objective_fn_size_) noexcept
      : objective_fn_size{ objective_fn_size_ }
    {}

    u32 operator()(const embedded_simulation::sub_id sub_id,
                   const selection_id                obj_fn_id) const noexcept
    {
        return static_cast<u32>(get_index(sub_id) * objective_fn_size +
                                get_index(obj_fn_id));
    }

    const u32 objective_fn_size;
};

static auto send(const embedded_simulation&        embed_sims,
                 const simulation_wrapper&         wrapper,
                 const embedded_simulation::sub_id best_sub_id,
                 const std::span<const real>       objective_fn,
                 simulation&                       sim) noexcept -> status
{
    if (not embed_sims.embedded_sims.exists(best_sub_id))
        return success();

    const pos_in_objective_function pos(embed_sims.selections.size());
    auto                            output_port_index = 0;

    // Same order as the output ports shown by the component editor: the
    // factors values, then the selections values.
    const auto& sub_sims = embed_sims.embedded_sims.get<simulation>();
    for (const auto factor_id : embed_sims.factors) {
        const auto id  = embed_sims.factors.get<model_id>(factor_id);
        const auto idx = get_index(id);
        const auto msg = message{
            sub_sims[best_sub_id].parameters[idx].reals[0],
            sub_sims[best_sub_id].parameters[idx].reals[1],
            sub_sims[best_sub_id].parameters[idx].reals[2]
        };

        if (auto ret = send_message(sim, wrapper.y[output_port_index], msg[0],
                                    msg[1], msg[2]);
            ret.has_error())
            return ret.error();

        ++output_port_index;
    }

    for (const auto obj_fn_id : embed_sims.selections) {
        const auto idx = pos(best_sub_id, obj_fn_id);
        const auto val = objective_fn[idx];

        if (auto ret = send_message(sim, wrapper.y[output_port_index], val);
            ret.has_error())
            return ret.error();

        ++output_port_index;
    }

    return success();
}

// A vector of reals models the objectives functions. The size equals the
// multiplication of the numbers of embedded simulations and objective
// function element.
//
// The form is:
// -------------------------------------------------------------------------
// | obj_1 | obj_2 | obj_3 | obj_1 | obj_2 | obj_3 | obj_1 | obj_2 | obj_3 |
// -------------------------------------------------------------------------
// | sub_simulation_1      | sub_simulation_2      | sub_simulation_3      |
// -------------------------------------------------------------------------
static auto compute_embedded_simulation_results(
  const embedded_simulation& embed_sims) noexcept -> expected<vector<real>>
{
    const auto objective_fn_size = embed_sims.selections.size();
    const auto simulation_size   = embed_sims.embedded_sims.size();
    const auto size              = objective_fn_size * simulation_size;
    auto       objective_fn      = vector<real>();

    // NaN marks a selection without observation: the comparisons then never
    // select its sub-simulation.
    if (not objective_fn.resize(size, std::numeric_limits<real>::quiet_NaN()))
        return make_error(
          simulation_errc::simulation_wrapper_not_enough_memory);

    const pos_in_objective_function pos(objective_fn_size);

    // For each embedded simulation, for each objective function element,
    // computes result of the observation trajectory according to the
    // criteria_type and fill the objective function.

    auto& sim_obs = embed_sims.embedded_sims
                      .get<embedded_simulation::simulation_observation>();

    for (const auto sub_id : embed_sims.embedded_sims) {
        for (const auto obj_fn_id : embed_sims.selections) {
            const auto type = embed_sims.selections.get<criteria_type>(
              obj_fn_id);
            const auto mdl_id = embed_sims.selections.get<model_id>(obj_fn_id);

            if (const auto* ptr = sim_obs[sub_id].get(mdl_id)) {
                const auto val = ptr->compute_result(type);
                const auto idx = pos(sub_id, obj_fn_id);

                objective_fn[idx] = val;
            }
        }
    }

    return objective_fn;
}

/* * * * * *
 *
 * weighted_sum
 *
 * * * * * */

/// The scale of a selection in a weighted sum: a greater scaled value is
/// always better and the selections share the same scale.
struct selection_scale {
    real center = zero;
    real div    = one;
    bool is_max = true;
    bool raw    = true; //!< norm_type::none: only the direction.

    real operator()(const real v) const noexcept
    {
        if (raw)
            return is_max ? v : -v;

        return is_max ? (v - center) / div : (center - v) / div;
    }
};

/// The scales of the selections computed from the values of all the
/// sub-simulations. The NaN values (selections without observation) are
/// ignored and stay NaN.
static auto weighted_sum_scales(const embedded_simulation&  embed_sims,
                                const std::span<const real> objective_fn,
                                vector<selection_scale>&    scales) noexcept
  -> status
{
    const pos_in_objective_function pos(embed_sims.selections.size());
    const auto& params = embed_sims.objective.weighted_sum_params;

    if (not scales.resize(embed_sims.selections.size()))
        return make_error(
          simulation_errc::simulation_wrapper_not_enough_memory);

    for (const auto obj_fn_id : embed_sims.selections) {
        auto& scale  = scales[get_index(obj_fn_id)];
        scale.is_max = params.types[get_index(obj_fn_id)] ==
                       optimization_type::maximize;
        scale.raw = params.norm == norm_type::none;

        if (scale.raw)
            continue;

        auto n       = 0;
        auto sum     = 0.0;
        auto sq_sum  = 0.0;
        auto min_val = std::numeric_limits<real>::max();
        auto max_val = std::numeric_limits<real>::lowest();

        for (const auto sub_id : embed_sims.embedded_sims) {
            const auto val = objective_fn[pos(sub_id, obj_fn_id)];
            if (std::isnan(val))
                continue;

            ++n;
            sum += val;
            sq_sum += val * val;
            min_val = std::min(min_val, val);
            max_val = std::max(max_val, val);
        }

        if (n == 0)
            continue;

        const auto mean    = sum / n;
        const auto [center,
                    width] = params.norm == norm_type::min_max
                               ? std::pair{ scale.is_max ? min_val : max_val,
                                            max_val - min_val }
                               : std::pair{ mean,
                                            std::sqrt(std::max(
                                              0.0, sq_sum / n - mean * mean)) };

        scale.center = center;
        scale.div    = width < 1e-10 ? 1e-10 : width;
    }

    return success();
}

/// The weighted sum of the scaled values of a sub-simulation: the score to
/// maximize.
static real weighted_sum_score(
  const embedded_simulation&        embed_sims,
  std::span<const selection_scale>  scales,
  const std::span<const real>       objective_fn,
  const embedded_simulation::sub_id sub_id) noexcept
{
    const pos_in_objective_function pos(embed_sims.selections.size());

    auto value = 0.0;
    for (const auto obj_fn_id : embed_sims.selections) {
        const auto i = get_index(obj_fn_id);
        const auto w = embed_sims.objective.weighted_sum_params.weights[i];

        value += w * scales[i](objective_fn[pos(sub_id, obj_fn_id)]);
    }

    return value;
}

/// Selects the sub-simulation with the best weighted sum of the scaled
/// values. The values sent on the ports stay the observed ones.
static auto compute_weighted_sum_objective(
  const embedded_simulation&       embed_sims,
  std::span<const selection_scale> scales,
  const std::span<const real>      objective_fn) noexcept
  -> embedded_simulation::sub_id
{
    // The scales already turned each selection into a greater is better
    // value: the global optimization type does not apply here.
    auto best_sub_id = undefined<embedded_simulation::sub_id>();
    auto best_value  = std::numeric_limits<real>::lowest();

    for (const auto sub_id : embed_sims.embedded_sims) {
        const auto value = weighted_sum_score(embed_sims, scales, objective_fn,
                                              sub_id);

        if (value > best_value) {
            best_value  = value;
            best_sub_id = sub_id;
        }
    }

    return best_sub_id;
}

/* * * * * *
 *
 * replications
 *
 * * * * * */

/// Replaces the values of each sub-simulation by the means of the
/// replications of its scenario: the optimizations compare the scenarios and
/// the first replication of the best one wins. Fills the means and the
/// standard deviations of @c embedded_simulation::results.
/// @return The values of each replication.
static auto aggregate_replications(embedded_simulation&  embed_sims,
                                   const std::span<real> objective_fn) noexcept
  -> expected<vector<real>>
{
    const pos_in_objective_function pos(embed_sims.selections.size());

    const auto replications = std::max(embed_sims.replications, 1u);
    const auto selections   = embed_sims.selections.size();
    const auto scenarios    = embed_sims.embedded_sims.size() / replications;

    auto raw = vector<real>();
    if (not raw.resize(objective_fn.size()))
        return make_error(
          simulation_errc::simulation_wrapper_not_enough_memory);
    std::copy_n(objective_fn.data(), objective_fn.size(), raw.data());

    embed_sims.results.clear();
    if (not embed_sims.results.resize(scenarios))
        return make_error(
          simulation_errc::simulation_wrapper_not_enough_memory);

    for (auto& result : embed_sims.results)
        if (not result.means.resize(selections, zero) or
            not result.stddevs.resize(selections, zero))
            return make_error(
              simulation_errc::simulation_wrapper_not_enough_memory);

    // The sub-simulation k belongs to the scenario k / replications.
    const auto for_each_sub = [&](auto&& fn) noexcept {
        sz k = 0;
        for (const auto sub_id : embed_sims.embedded_sims) {
            fn(embed_sims.results[k / replications], k % replications, sub_id);
            ++k;
        }
    };

    for_each_sub([&](auto& result, const sz r, const auto sub_id) noexcept {
        if (r == 0)
            result.first = sub_id;

        for (const auto sel : embed_sims.selections)
            result.means[get_index(sel)] += raw[pos(sub_id, sel)];
    });

    for (auto& result : embed_sims.results)
        for (auto& mean : result.means)
            mean /= static_cast<real>(replications);

    for_each_sub([&](auto& result, const sz, const auto sub_id) noexcept {
        for (const auto sel : embed_sims.selections) {
            const auto j = get_index(sel);
            const auto d = raw[pos(sub_id, sel)] - result.means[j];

            result.stddevs[j] += d * d;
            objective_fn[pos(sub_id, sel)] = result.means[j];
        }
    });

    for (auto& result : embed_sims.results)
        for (auto& sd : result.stddevs)
            sd = replications > 1 ? std::sqrt(sd / (replications - 1)) : zero;

    return raw;
}

/// Fills the objective of @c embedded_simulation::results with the @a score
/// of each replication, and the scenario of @a best_sub_id.
template<typename Score>
static void record_objective(embedded_simulation&              embed_sims,
                             const std::span<const real>       raw,
                             const embedded_simulation::sub_id best_sub_id,
                             Score&&                           score) noexcept
{
    const auto replications = std::max(embed_sims.replications, 1u);

    for (auto& result : embed_sims.results) {
        result.objective_mean   = zero;
        result.objective_stddev = zero;
    }

    // Two passes: the mean, then the squared deviations.
    sz k = 0;
    for (const auto sub_id : embed_sims.embedded_sims) {
        if (sub_id == best_sub_id)
            embed_sims.best_scenario = k / replications;

        embed_sims.results[k / replications]
          .objective_mean += score(raw, sub_id) /
                             static_cast<real>(replications);
        ++k;
    }

    k = 0;
    for (const auto sub_id : embed_sims.embedded_sims) {
        auto&      result = embed_sims.results[k / replications];
        const auto d      = score(raw, sub_id) - result.objective_mean;
        result.objective_stddev += d * d;
        ++k;
    }

    for (auto& result : embed_sims.results)
        result.objective_stddev = replications > 1
                                    ? std::sqrt(result.objective_stddev /
                                                (replications - 1))
                                    : zero;
}

static auto do_weighted_sum_optimization(embedded_simulation&      embed_sims,
                                         const simulation_wrapper& wrapper,
                                         simulation& sim) noexcept -> status
{
    debug::ensure(embed_sims.objective.method ==
                  optimization_method::weighted_sum);

    auto objective_fn_ret = compute_embedded_simulation_results(embed_sims);

    if (objective_fn_ret.has_error())
        return objective_fn_ret.error();

    const auto raw = aggregate_replications(embed_sims, *objective_fn_ret);
    if (not raw)
        return raw.error();

    auto scales = vector<selection_scale>();
    irt_check(weighted_sum_scales(embed_sims, *objective_fn_ret, scales));

    const auto best_sub_id = compute_weighted_sum_objective(embed_sims, scales,
                                                            *objective_fn_ret);

    record_objective(
      embed_sims, *raw, best_sub_id, [&](const auto values, const auto sub) {
          return weighted_sum_score(embed_sims, scales, values, sub);
      });

    return embed_sims.embedded_sims.exists(best_sub_id)
             ? send(embed_sims, wrapper, best_sub_id, *objective_fn_ret, sim)
             : success();
}

/// The value of the primary selection of a sub-simulation.
static auto primary_score(const embedded_simulation& embed_sims,
                          const selection_id         primary) noexcept
{
    return [&embed_sims, primary](const std::span<const real>       values,
                                  const embedded_simulation::sub_id sub) {
        const pos_in_objective_function pos(embed_sims.selections.size());
        return values[pos(sub, primary)];
    };
}

/* * * * * *
 *
 * compute epsilon constrained optimization
 *
 * * * * * */

static auto filter(const embedded_simulation& embed_sims,
                   const std::span<real>      objective_fn) noexcept
  -> vector<embedded_simulation::sub_id>
{
    const pos_in_objective_function pos(embed_sims.selections.size());
    const auto                      max_size = embed_sims.embedded_sims.size();

    auto ret = vector<embedded_simulation::sub_id>(max_size, reserve_tag);

    for (const auto sub_id : embed_sims.embedded_sims) {
        auto all_obj_valid = true;

        for (const auto obj_fn_id : embed_sims.selections) {
            const auto idx = pos(sub_id, obj_fn_id);
            const auto val = objective_fn[idx];

            if (std::isnan(val) or
                not embed_sims.objective.epsilon_constrained_params.valid(
                  get_index(obj_fn_id), val)) {
                all_obj_valid = false;
                break;
            }
        }

        if (all_obj_valid)
            ret.push_back(sub_id);
    }

    return ret;
}

static auto select(
  const embedded_simulation&                   embed_sims,
  const std::span<real>                        objective_fn,
  const std::span<embedded_simulation::sub_id> candidates) noexcept
  -> embedded_simulation::sub_id
{
    const pos_in_objective_function pos(embed_sims.selections.size());
    const auto prim_id = embed_sims.objective.epsilon_constrained_params
                           .primary;

    debug::ensure(embed_sims.selections.exists(prim_id));

    const auto is_max      = embed_sims.objective.type ==
                             optimization_type::maximize;
    auto       best_sub_id = undefined<embedded_simulation::sub_id>();
    auto       best_value  = is_max ? std::numeric_limits<real>::lowest()
                                    : std::numeric_limits<real>::max();

    for (const auto sub_id : candidates) {
        const auto idx = pos(sub_id, prim_id);
        const auto val = objective_fn[idx];

        if (is_max) {
            if (val > best_value) {
                best_value  = val;
                best_sub_id = sub_id;
            }
        } else {
            if (val < best_value) {
                best_value  = val;
                best_sub_id = sub_id;
            }
        }
    }

    return best_sub_id;
}

static auto do_epsilon_constrained_optimization(
  embedded_simulation&      embed_sims,
  const simulation_wrapper& wrapper,
  simulation&               sim) noexcept -> status
{
    debug::ensure(embed_sims.objective.method ==
                  optimization_method::epsilon_constrained);
    debug::ensure(
      embed_sims.objective.epsilon_constrained_params.epsilons.size() ==
      embed_sims.selections.size());
    debug::ensure(
      embed_sims.objective.epsilon_constrained_params.operations.size() ==
      embed_sims.selections.size());
    debug::ensure(embed_sims.selections.exists(
      embed_sims.objective.epsilon_constrained_params.primary));

    auto objective_fn_ret = compute_embedded_simulation_results(embed_sims);

    if (objective_fn_ret.has_error())
        return objective_fn_ret.error();

    const auto raw = aggregate_replications(embed_sims, *objective_fn_ret);
    if (not raw)
        return raw.error();

    auto filtered    = filter(embed_sims, *objective_fn_ret);
    auto best_sub_id = select(embed_sims, *objective_fn_ret, filtered);

    record_objective(
      embed_sims, *raw, best_sub_id,
      primary_score(embed_sims,
                    embed_sims.objective.epsilon_constrained_params.primary));

    return embed_sims.embedded_sims.exists(best_sub_id)
             ? send(embed_sims, wrapper, best_sub_id, *objective_fn_ret, sim)
             : success();
}

/* * * * * *
 *
 * compute simple optimization for a single @c selection_id
 *
 * * * * * */

static auto do_simple_optimization(embedded_simulation&      embed_sims,
                                   const simulation_wrapper& wrapper,
                                   simulation& sim) noexcept -> status
{
    debug::ensure(embed_sims.objective.method == optimization_method::simple);
    debug::ensure(
      embed_sims.selections.exists(embed_sims.objective.simple_params.primary));

    const pos_in_objective_function pos(embed_sims.selections.size());

    auto objective_fn_ret = compute_embedded_simulation_results(embed_sims);

    if (objective_fn_ret.has_error())
        return objective_fn_ret.error();

    const auto raw = aggregate_replications(embed_sims, *objective_fn_ret);
    if (not raw)
        return raw.error();

    auto&      objective_fn = *objective_fn_ret;
    const auto sel_id       = embed_sims.objective.simple_params.primary;
    const auto is_max       = embed_sims.objective.type ==
                              optimization_type::maximize;
    auto       best_sub_id  = undefined<embedded_simulation::sub_id>();
    auto       best_value   = is_max ? std::numeric_limits<real>::lowest()
                                     : std::numeric_limits<real>::max();

    for (const auto sub_id : embed_sims.embedded_sims) {
        const auto idx = pos(sub_id, sel_id);
        const auto val = objective_fn[idx];

        if (is_max) {
            if (val > best_value) {
                best_value  = val;
                best_sub_id = sub_id;
            }
        } else {
            if (val < best_value) {
                best_value  = val;
                best_sub_id = sub_id;
            }
        }
    }

    record_objective(embed_sims, *raw, best_sub_id,
                     primary_score(embed_sims, sel_id));

    return embed_sims.embedded_sims.exists(best_sub_id)
             ? send(embed_sims, wrapper, best_sub_id, objective_fn, sim)
             : success();
}

status simulation_wrapper::lambda(simulation& sim) noexcept
{
    auto* embed_sims = sim.sims.try_to_get(sim_id);

    if (not embed_sims)
        return make_error(
          simulation_errc::simulation_wrapper_embedded_simulation_search_error);

    auto& stats = embed_sims->stats;
    ++stats.decisions;

    const auto ret = [&]() noexcept -> status {
        const scoped_timer timer(stats.eval_ns);

        switch (embed_sims->objective.method) {
        case optimization_method::epsilon_constrained:
            return do_epsilon_constrained_optimization(*embed_sims, *this, sim);

        case optimization_method::simple:
            return do_simple_optimization(*embed_sims, *this, sim);

        case optimization_method::weighted_sum:
            return do_weighted_sum_optimization(*embed_sims, *this, sim);
        }

        return success();
    }();

    const auto total      = stats.reset_ns + stats.run_ns + stats.eval_ns;
    const auto d          = total - stats.decision_mark;
    stats.decision_mark   = total;
    stats.decision_max_ns = std::max(stats.decision_max_ns, d);
    stats.decision_sq_ns += static_cast<double>(d) * static_cast<double>(d);

    return ret;
}

status simulation_wrapper::finalize(simulation& sim) noexcept
{
    auto* embed_sims = sim.sims.try_to_get(sim_id);

    // Nothing to finalize after a failed initialization.
    if (not embed_sims)
        return success();

    auto& sims    = embed_sims->embedded_sims.get<simulation>();
    auto& sim_obs = embed_sims->embedded_sims
                      .get<embedded_simulation::simulation_observation>();

    for (const auto id : embed_sims->embedded_sims) {
        const auto idx   = get_index(id);
        auto&      sim   = sims[idx];
        auto&      sim_o = sim_obs[idx];

        // An over sub-simulation is already finalized by its last run.
        if (is_over(sim))
            continue;

        if (finish(sim, sim_o).has_error())
            return make_error(
              simulation_errc::
                simulation_wrapper_embedded_simulation_finalization_error);
    }

    return success();
}

void print_last_decision(std::FILE*                 out,
                         const embedded_simulation& embed_sims) noexcept
{
    const auto& st = embed_sims.stats;
    if (embed_sims.results.empty() or st.decisions == 0u) {
        fmt::print(out, "no decision\n");
        return;
    }

    const auto replications = std::max(embed_sims.replications, 1u);
    const auto factors      = embed_sims.factors.size();

    fmt::print(out,
               "decision {}: {} scenarios x {} replications, scenario {} "
               "chosen\n",
               st.decisions, embed_sims.results.size(), replications,
               embed_sims.best_scenario);

    fmt::print(out, "  {:>8}", "scenario");
    for (const auto f_id : embed_sims.factors)
        fmt::print(out, " {:>12}", embed_sims.factors.get<name_str>(f_id).sv());
    for (const auto s_id : embed_sims.selections)
        fmt::print(out, " {:>21}",
                   embed_sims.selections.get<name_str>(s_id).sv());
    fmt::print(out, " {:>21}\n", "objective");

    for (sz k = 0, e = embed_sims.results.size(); k < e; ++k) {
        const auto& r = embed_sims.results[k];

        fmt::print(out, "{} {:>8}", k == embed_sims.best_scenario ? '*' : ' ',
                   k);
        for (sz f = 0; f < factors; ++f)
            if (k * factors + f < embed_sims.scenario_factors.size())
                fmt::print(out, " {:>12.6g}",
                           embed_sims.scenario_factors[k * factors + f]);
        for (sz i = 0, n = r.means.size(); i < n; ++i)
            fmt::print(out, " {:>10.6g} +- {:<7.3g}", r.means[i], r.stddevs[i]);
        fmt::print(out, " {:>10.6g} +- {:.3g}\n", r.objective_mean,
                   r.objective_stddev);
    }

    const auto total_ns = st.reset_ns + st.run_ns + st.eval_ns;
    fmt::print(out, "  {} transitions, {:.3f} ms by decision (max {:.3f} ms)\n",
               st.transitions,
               static_cast<double>(total_ns) /
                 static_cast<double>(st.decisions) / 1e6,
               static_cast<double>(st.decision_max_ns) / 1e6);
}

} // namespace irt
