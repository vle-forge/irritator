// Copyright (c) 2023 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/format.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <limits>

namespace irt {

static auto init_or_reuse_observer(project&               pj,
                                   model&                 mdl,
                                   const fraction         timestep,
                                   const std::string_view str) noexcept
  -> observer_id
{
    if (auto* obs = pj.sim.observers.try_to_get(mdl.obs_id)) {
        obs->reset();
    } else {
        if (const auto ret = pj.sim.observe(
              mdl, time_domain::from_real(timestep.to_double()));
            ret.has_error()) {
            log(log_level::error, [&](auto& m) {
                format(m, "graph-observation: fail to observe a model {}\n",
                       str);
            });
        }
    }

    return mdl.obs_id;
}

static void build_graph(graph_observer&  graph_obs,
                        project&         pj,
                        tree_node&       graph_parent,
                        graph_component& graph_compo) noexcept
{
    debug::ensure(pj.tree_nodes.try_to_get(graph_obs.tn_id) != nullptr);

    const auto* to = pj.tree_nodes.try_to_get(graph_obs.tn_id);

    if (to) {
        const auto relative_path =
          pj.build_relative_path(graph_parent, *to, graph_obs.mdl_id);

        for (const auto* child = graph_parent.tree.get_child(); child;
             child             = child->tree.get_sibling()) {
            if (child->id == graph_obs.compo_id) {
                const auto  tn_mdl = pj.get_model(*child, relative_path);
                const auto* tn     = pj.tree_nodes.try_to_get(tn_mdl.first);
                auto*       mdl    = pj.sim.models.try_to_get(tn_mdl.second);

                if (not(tn and mdl))
                    continue;

                std::size_t index = 0;
                const auto  ret   = std::from_chars(
                  child->unique_id.begin(), child->unique_id.end(), index);

                if (ret.ec == std::errc{}) {
                    debug::ensure(graph_obs.observers.size() ==
                                  graph_compo.g.nodes.size());
                    debug::ensure(index < graph_obs.observers.size());

                    graph_obs.observers[index] = init_or_reuse_observer(
                      pj, *mdl, graph_obs.timestep, child->unique_id.sv());
                } else {
                    log(log_level::warning, [&](auto& m) noexcept {
                        format(m,
                               "graph-observation: unique_id {} is not found",
                               child->unique_id.sv());
                    });
                }
            }
        }
    }
}

status graph_observer::init(project& pj, const modeling& mod) noexcept
{
    return mod.ids.read([&](const auto& ids, auto) noexcept -> status {
        auto* tn = pj.tree_nodes.try_to_get(parent_id);

        if (not tn or not ids.exists(tn->id) or
            ids.components[tn->id].type != component_type::graph)
            return success();

        observers.clear();
        values.clear();

        if (auto* graph = ids.graph_components.try_to_get(
              ids.components[tn->id].id.graph_id)) {
            const auto len = graph->g.nodes.ssize();

            debug::ensure(len > 0);

            if (not observers.resize(len) or not values.resize(len))
                return make_error(simulation_errc::observers_container_full);

            std::ranges::fill(observers, undefined<observer_id>());
            std::ranges::fill(values, zero);

            build_graph(*this, pj, *tn, *graph);
        }

        return success();
    });
}

void graph_observer::update(const project& pj) noexcept
{
    if (values.size() != observers.size())
        return;

    // The vertices without observer keep their zero out of the range.
    auto min = std::numeric_limits<real>::infinity();
    auto max = -std::numeric_limits<real>::infinity();

    for (sz i = 0, e = observers.size(); i < e; ++i) {
        const auto  obs_id = observers[i];
        const auto* obs    = pj.sim.observers.try_to_get(obs_id);

        if (obs) {
            values[i] = obs->last_value();
            if (std::isfinite(values[i])) {
                min = std::min(min, values[i]);
                max = std::max(max, values[i]);
            }
        }
    }

    if (min <= max) {
        m_value_min = min;
        m_value_max = max;
    } else {
        m_value_min = zero;
        m_value_max = zero;
    }
}

} // namespace irt
