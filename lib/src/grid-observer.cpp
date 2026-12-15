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

#include <fmt/format.h>

namespace irt {

static auto init_or_reuse_observer(project&       pj,
                                   model&         mdl,
                                   const fraction timestep) noexcept
  -> observer_id
{
    if (auto* obs = pj.sim.observers.try_to_get(mdl.obs_id)) {
        obs->reset();
    } else {
        if (const auto ret = pj.sim.observe(
              mdl, time_domain::from_real(timestep.to_double()));
            ret.has_error()) {
            using namespace std::string_view_literals;

            log(log_level::error,
                "grid-observation: Fail to observe a model\n"sv);
        }
    }

    return mdl.obs_id;
}

std::optional<std::pair<int, int>> get_row_column(
  const std::string_view str) noexcept
{
    int row = 0, col = 0;

    const auto begin = str.data();
    const auto end   = str.data() + str.size();

    if (const auto ret_1 = std::from_chars(begin, end, row);
        ret_1.ec == std::errc{} and ret_1.ptr != str.data() + str.size()) {
        const auto begin_2 = ret_1.ptr + 1;

        if (const auto ret_2 = std::from_chars(begin_2, end, col);
            ret_2.ec == std ::errc{}) {
            return std::make_pair(row, col);
        }
    }

    return std::nullopt;
}

static void build_grid_observer(grid_observer&        grid_obs,
                                project&              pj,
                                tree_node&            grid_parent,
                                const grid_component& grid_compo) noexcept
{
    const auto* to = pj.tree_nodes.try_to_get(grid_obs.tn_id);
    if (not to)
        return;

    const auto relative_path =
      pj.build_relative_path(grid_parent, *to, grid_obs.mdl_id);

    for (const auto* child = grid_parent.tree.get_child(); child;
         child             = child->tree.get_sibling()) {
        if (child->id == grid_obs.compo_id) {
            const auto  tn_mdl = pj.get_model(*child, relative_path);
            const auto* tn     = pj.tree_nodes.try_to_get(tn_mdl.first);
            auto*       mdl    = pj.sim.models.try_to_get(tn_mdl.second);

            if (not(tn and mdl))
                continue;

            if (const auto w_opt = get_row_column(child->unique_id.sv());
                w_opt.has_value()) {
                // The tree of the project may come from a larger grid.
                const auto [row, col] = *w_opt;
                if (row < 0 or col < 0 or row >= grid_compo.row() or
                    col >= grid_compo.column())
                    continue;

                const auto index = grid_compo.pos(row, col);
                if (std::cmp_greater_equal(index, grid_obs.observers.size()))
                    continue;

                grid_obs.observers[index] =
                  init_or_reuse_observer(pj, *mdl, grid_obs.timestep);
            } else {
                log(log_level::warning, [&](auto& m) noexcept {
                    format(m, "grid-observation: unique_id {} is not found",
                           child->unique_id.sv());
                });
            }
        }
    }
}

status grid_observer::init(project& pj, const component_access& ids) noexcept
{
    auto* tn = pj.tree_nodes.try_to_get(parent_id);

    if (not tn or not ids.exists(tn->id) or
        ids.components[tn->id].type != component_type::grid)
        return success();

    observers.clear();
    values.clear();

    if (auto* grid = ids.grid_components.try_to_get(
          ids.components[tn->id].id.grid_id)) {

        const auto len = grid->cells_number();

        debug::ensure(len);

        if (not observers.resize(len) or not values.resize(len))
            return make_error(simulation_errc::observers_container_full);

        std::ranges::fill(observers, undefined<observer_id>());
        std::ranges::fill(values, zero);

        rows    = grid->row();
        cols    = grid->column();
        hexagon = grid->neighbors == grid_component::neighborhood::six;

        build_grid_observer(*this, pj, *tn, *grid);
    }

    return success();
}

void grid_observer::update(const project& pj) noexcept
{
    const auto len        = static_cast<std::size_t>(rows * cols);
    const auto obs_len    = observers.size();
    const auto values_len = values.size();

    if (len != obs_len or len != values_len)
        return;

    // The cells without observer keep their zero out of the range.
    auto min = std::numeric_limits<real>::infinity();
    auto max = -std::numeric_limits<real>::infinity();

    for (int row = 0; row < rows; ++row) {
        for (int col = 0; col < cols; ++col) {
            const auto  pos    = col * rows + row;
            const auto  obs_id = observers[pos];
            const auto* obs    = pj.sim.observers.try_to_get(obs_id);

            if (obs) {
                values[pos] = obs->last_value();
                if (std::isfinite(values[pos])) {
                    min = std::min(min, values[pos]);
                    max = std::max(max, values[pos]);
                }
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
