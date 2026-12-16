// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/container.hpp>
#include <irritator/core.hpp>
#include <irritator/format.hpp>
#include <irritator/helpers.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling.hpp>

namespace irt {

bool simulation_component::can_be_factor(const dynamics_type type) noexcept
{
    // A factor writes the first real of the parameter: the rate of a single
    // server queue.
    return any_equal(
      type, dynamics_type::constant, dynamics_type::queue,
      dynamics_type::single_server_queue, dynamics_type::generator,
      dynamics_type::qss1_integrator, dynamics_type::qss2_integrator,
      dynamics_type::qss3_integrator, dynamics_type::qss1_bounded_integrator,
      dynamics_type::qss2_bounded_integrator,
      dynamics_type::qss3_bounded_integrator);
}

status simulation_component::assign(project&& pj_to_move) noexcept
{
    pj = std::move(pj_to_move);

    {
        factors.clear();

        const auto& names = pj.parameters.get<name_str>();
        const auto& tns   = pj.parameters.get<tree_node_id>();
        const auto& mdls  = pj.parameters.get<model_id>();

        for (const auto id : pj.parameters) {
            const auto idx = get_index(id);

            if (not pj.tree_nodes.exists(tns[idx]) or
                not pj.sim.models.exists(mdls[idx]))
                continue;

            if (not can_be_factor(pj.sim.models.get(mdls[idx]).type))
                continue;

            if (not factors.can_alloc(1) and not factors.grow<2, 1>(1))
                return make_error(modeling_errc::component_container_full);

            const auto new_id = factors.alloc_id();

            factors.get<unique_id_path>(new_id) = pj.build_unique_id_path(
              tns[idx], mdls[idx]);
            factors.get<tree_node_id>(new_id)        = tns[idx];
            factors.get<model_id>(new_id)            = mdls[idx];
            factors.get<name_str>(new_id)            = names[idx];
            factors.get<factor_type>(new_id)         = factor_type::single;
            factors.get<single_factor>(new_id).value = 0;
            factors.get<fixed_factor>(new_id).values.clear();
            factors.get<random_factor>(new_id) = random_factor{};
            factors.get<factor_link>(new_id)   = factor_link{};
        }
    }

    {
        selections.clear();

        const auto& names = pj.observables.get<name_str>();
        const auto& tns   = pj.observables.get<tree_node_id>();
        const auto& mdls  = pj.observables.get<model_id>();

        for (const auto g_obs_id : pj.observables) {
            const auto g_obs_idx = get_index(g_obs_id);

            if (not pj.tree_nodes.exists(tns[g_obs_idx]) or
                not pj.sim.models.exists(mdls[g_obs_idx]))
                continue;

            if (not selections.can_alloc(1) and not selections.grow<2, 1>(1))
                return make_error(modeling_errc::component_container_full);

            const auto new_id = selections.alloc_id();

            selections.get<unique_id_path>(new_id) = pj.build_unique_id_path(
              tns[g_obs_idx], mdls[g_obs_idx]);
            selections.get<tree_node_id>(new_id)  = tns[g_obs_idx];
            selections.get<model_id>(new_id)      = mdls[g_obs_idx];
            selections.get<name_str>(new_id)      = names[g_obs_idx];
            selections.get<criteria_type>(new_id) = criteria_type::max;
        }
    }

    {
        objective.clear();

        if (not selections.empty()) {
            objective.weighted_sum_params.types.resize(
              selections.size(), optimization_type::maximize);
            objective.weighted_sum_params.weights.resize(
              selections.size(), 1.0 / selections.size());
            objective.epsilon_constrained_params.epsilons.resize(
              selections.size(), 0.0);
            objective.epsilon_constrained_params.operations.resize(
              selections.size(), operation_type::greater_equal);
            objective.epsilon_constrained_params.primary = *selections.begin();
            objective.simple_params.primary              = *selections.begin();
        }
    }

    return success();
}

status simulation_component::copy_to(
  embedded_simulation& embed_sims) const noexcept
{
    embed_sims.sim          = pj.sim;
    embed_sims.replications = std::max(replications, 1u);
    embed_sims.seed[0]      = seed;

    embed_sims.factors.clear();
    embed_sims.selections.clear();

    if (not embed_sims.factors.can_alloc(factors.size()) and
        not embed_sims.factors.grow<2, 1>(factors.size()))
        return make_error(
          simulation_errc::simulation_wrapper_not_enough_memory);

    if (not embed_sims.selections.can_alloc(selections.size()) and
        not embed_sims.selections.grow<2, 1>(selections.size()))
        return make_error(
          simulation_errc::simulation_wrapper_not_enough_memory);

    for (const auto id : factors) {
        const auto path       = factors.get<unique_id_path>(id);
        const auto type       = factors.get<factor_type>(id);
        const auto tn_mdl_opt = pj.get_model_path(path);

        if (not tn_mdl_opt.has_value())
            return make_error(simulation_errc::simulation_wrapper_input_error);

        const auto new_id = embed_sims.factors.alloc_id();

        embed_sims.factors.get<model_id>(new_id)    = tn_mdl_opt->second;
        embed_sims.factors.get<name_str>(new_id)    = factors.get<name_str>(id);
        embed_sims.factors.get<factor_type>(new_id) = type;
        embed_sims.factors.get<factor_link>(new_id) = factors.get<factor_link>(
          id);

        switch (type) {
        case factor_type::single:
        case factor_type::single_add:
        case factor_type::single_mult:
            embed_sims.factors.get<single_factor>(
              new_id) = factors.get<single_factor>(id);
            break;

        case factor_type::fixed:
        case factor_type::fixed_add:
        case factor_type::fixed_mult:
            embed_sims.factors.get<fixed_factor>(
              new_id) = factors.get<fixed_factor>(id);
            break;

        case factor_type::random:
        case factor_type::random_add:
        case factor_type::random_mult:
            embed_sims.factors.get<random_factor>(
              new_id) = factors.get<random_factor>(id);
            break;
        }
    }

    vector<std::pair<selection_id, selection_id>> copied_ids(selections.ssize(),
                                                             reserve_tag);

    for (const auto id : selections) {
        const auto& path       = selections.get<unique_id_path>(id);
        const auto  tn_mdl_opt = pj.get_model_path(path);

        if (not tn_mdl_opt.has_value())
            return make_error(simulation_errc::simulation_wrapper_output_error);

        // The project of the component is never initialized, so its
        // simulation observes nothing: the selections need their trajectory.
        irt_check(embed_sims.sim.observe(
          embed_sims.sim.models.get(tn_mdl_opt->second)));

        const auto new_id = embed_sims.selections.alloc_id();
        copied_ids.emplace_back(id, new_id);

        // The objective vectors (weights, epsilons...) are indexed by the
        // index of the selections.
        debug::ensure(get_index(new_id) == get_index(id));

        embed_sims.selections.get<model_id>(new_id) = tn_mdl_opt->second;
        embed_sims.selections.get<name_str>(new_id) = selections.get<name_str>(
          id);
        embed_sims.selections.get<criteria_type>(
          new_id) = selections.get<criteria_type>(id);
    }

    embed_sims.objective = objective;

    // A cleared container keeps on incrementing its keys: the identifiers of
    // the copied selections differ from those of the component.
    embed_sims.objective.simple_params.primary = undefined<selection_id>();
    embed_sims.objective.epsilon_constrained_params
      .primary = undefined<selection_id>();

    for (const auto& [id, new_id] : copied_ids) {
        if (id == objective.simple_params.primary)
            embed_sims.objective.simple_params.primary = new_id;
        if (id == objective.epsilon_constrained_params.primary)
            embed_sims.objective.epsilon_constrained_params.primary = new_id;
    }

    return success();
}

} // namespace irt