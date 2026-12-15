// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <optional>

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <imgui_internal.h>

#include <irritator/core.hpp>
#include <irritator/helpers.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include "application.hpp"
#include "grid/grid-layout.hpp"
#include "internal.hpp"

namespace irt {

/// The values the grid observers of @a tn read in the cell, one per line.
static void show_observed_values(const project_editor& ed,
                                 const tree_node&      tn,
                                 const grid_component& grid,
                                 const int             row,
                                 const int             col) noexcept
{
    const auto index = static_cast<sz>(grid.pos(row, col));

    for (const auto id : tn.grid_observer_ids) {
        const auto* obs = ed.pj.grid_observers.try_to_get(id);
        if (not obs)
            continue;

        const auto values = obs->get_values();
        if (index < values.size() and index < obs->observers.size() and
            is_defined(obs->observers[index]))
            ImGui::TextFormat("{}: {:.6g}", obs->name.sv(), values[index]);
    }
}

static void display_grid_simulation(application&            app,
                                    project_editor&         ed,
                                    const component_access& ids,
                                    grid_simulation_editor& grid_sim,
                                    tree_node&              tn,
                                    const grid_component&   grid) noexcept
{
    HelpMarker("Hover a cell to read the values of the grid observers. Right "
               "click on a cell: selects its model in the project.");
    ImGui::SameLine();
    HelpMarker(canvas_navigation_help);

    ImVec2 canvas_p0 = ImGui::GetCursorScreenPos();
    ImVec2 canvas_sz = ImGui::GetContentRegionAvail();

    if (canvas_sz.x < 50.0f)
        canvas_sz.x = 50.0f;
    if (canvas_sz.y < 50.0f)
        canvas_sz.y = 50.0f;

    ImVec2 canvas_p1 =
      ImVec2(canvas_p0.x + canvas_sz.x, canvas_p0.y + canvas_sz.y);

    const ImGuiIO& io        = ImGui::GetIO();
    ImDrawList*    draw_list = ImGui::GetWindowDrawList();

    draw_list->AddRect(canvas_p0, canvas_p1, IM_COL32(255, 255, 255, 255));
    ImGui::InvisibleButton("Canvas",
                           canvas_sz,
                           ImGuiButtonFlags_MouseButtonLeft |
                             ImGuiButtonFlags_MouseButtonMiddle |
                             ImGuiButtonFlags_MouseButtonRight);
    // The wheel zooms the canvas: the parent windows must not scroll.
    (void)ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);

    const bool is_hovered = ImGui::IsItemHovered();
    const bool is_active  = ImGui::IsItemActive();

    const auto make_layout = [&](const ImVec2 o, const float zoom) {
        return grid_layout{
            .origin = { o.x, o.y },
            .size   = { grid_sim.size.x * zoom, grid_sim.size.y * zoom },
            .gap  = { grid_sim.distance.x * zoom, grid_sim.distance.y * zoom },
            .rows = grid.row(),
            .cols = grid.column(),
            .hexagon = grid.neighbors == grid_component::neighborhood::six,
        };
    };

    {
        const auto before = make_layout(
          ImVec2(canvas_p0.x + grid_sim.view.scrolling.x,
                 canvas_p0.y + grid_sim.view.scrolling.y),
          grid_sim.view.zoom);
        const auto on_cell = before.cell_at({ io.MousePos.x, io.MousePos.y });

        update_grid_view(grid_sim.view, canvas_p0, canvas_sz,
                         make_layout(ImVec2(), 1.f).extent(), is_hovered,
                         is_active, is_hovered and not on_cell.has_value());
    }

    const ImVec2 origin(canvas_p0.x + grid_sim.view.scrolling.x,
                        canvas_p0.y + grid_sim.view.scrolling.y);

    draw_list->PushClipRect(canvas_p0, canvas_p1, true);
    draw_grid_background(*draw_list, grid_sim.view, canvas_p0, canvas_p1,
                         IM_COL32(200, 200, 200, 40));

    const auto layout = make_layout(origin, grid_sim.view.zoom);

    for (int row = 0; row < grid.row(); ++row)
        for (int col = 0; col < grid.column(); ++col)
            draw_grid_cell(
              *draw_list, layout, row, col,
              get_component_u32color(app, grid.children()[grid.pos(row, col)]));

    draw_list->PopClipRect();

    const auto mouse = layout.cell_at({ io.MousePos.x, io.MousePos.y });
    if (mouse and is_hovered and not ImGui::IsPopupOpen("##GridSimCell")) {
        const auto id = grid.children()[grid.pos(mouse->row, mouse->col)];

        if (ImGui::BeginTooltip()) {
            ImGui::TextFormat("{},{}: {}", mouse->row, mouse->col,
                              ids.exists(id) ? ids.components[id].name.sv()
                                             : std::string_view("empty"));
            show_observed_values(ed, tn, grid, mouse->row, mouse->col);
            ImGui::EndTooltip();
        }
    }

    if (ImGui::BeginPopupContextItem("##GridSimCell")) {
        if (ImGui::IsWindowAppearing()) {
            const auto click = ImGui::GetMousePosOnOpeningCurrentPopup();
            const auto c     = layout.cell_at({ click.x, click.y });

            grid_sim.cell_row = c ? c->row : -1;
            grid_sim.cell_col = c ? c->col : -1;
        }

        const auto uid   = grid_sim.cell_row >= 0
                             ? grid.make_unique_name_id(grid_sim.cell_row,
                                                        grid_sim.cell_col)
                             : name_str{};
        const auto tn_id = grid_sim.cell_row >= 0
                             ? tn.get_tree_node_id(uid.sv())
                             : std::nullopt;

        if (grid_sim.cell_row < 0) {
            if (ImGui::MenuItem("Fit", "F"))
                grid_sim.view.fit_requested = true;
        } else if (not tn_id) {
            ImGui::TextDisabled("No model in this cell.");
        } else {
            ImGui::TextDisabled("Cell %s", uid.c_str());
            ImGui::Separator();

            if (ImGui::MenuItem("Select in the project tree"))
                ed.select(app, *tn_id);
        }

        ImGui::EndPopup();
    }
}

void grid_simulation_editor::reset() noexcept
{
    current_id = undefined<grid_component_id>();
    view       = grid_view{};
    size       = ImVec2{ 30.f, 30.f };
    distance   = ImVec2{ 5.f, 5.f };
    cell_row   = -1;
    cell_col   = -1;
}

bool grid_simulation_editor::display(application&      app,
                                     project_editor&   ed,
                                     tree_node&        tn,
                                     grid_component_id grid_id) noexcept
{
    if (grid_id != current_id) {
        reset();
        current_id = grid_id;
    }

    return app.mod.read(
      [&](const auto&, const component_access& ids) noexcept -> bool {
          if (auto* g = ids.grid_components.try_to_get(grid_id)) {
              display_grid_simulation(app, ed, ids, *this, tn, *g);
              return true;
          }

          return false;
      });
}

bool show_local_observers(application&            app,
                          project_editor&         ed,
                          const component_access& ids,
                          tree_node&              tn,
                          const component& /*compo*/,
                          const grid_component& /*grid*/) noexcept
{
    auto to_del      = std::optional<grid_observer_id>();
    auto is_modified = false;

    if (ImGui::BeginTable("Grid observers", 6)) {
        ImGui::TableSetupColumn("Name");
        ImGui::TableSetupColumn("Scale");
        ImGui::TableSetupColumn("Colors");
        ImGui::TableSetupColumn("Time step");
        ImGui::TableSetupColumn("Model");
        ImGui::TableSetupColumn("");
        ImGui::TableHeadersRow();

        for_specified_data(
          ed.pj.grid_observers, tn.grid_observer_ids, [&](auto& grid) noexcept {
              const auto id = ed.pj.grid_observers.get_id(grid);
              ImGui::PushID(get_index(id));

              ImGui::TableNextRow();
              ImGui::TableNextColumn();

              ImGui::PushItemWidth(-1.0f);
              if (ImGui::InputFilteredString("##name", grid.name))
                  is_modified = true;
              ImGui::PopItemWidth();

              ImGui::TableNextColumn();
              if (ImGui::Checkbox("##auto-scale", &grid.auto_scale))
                  is_modified = true;
              ImGui::SetItemTooltip("Automatic scale");
              ImGui::SameLine();
              ImGui::PushItemWidth(-1);
              if (grid.auto_scale) {
                  const auto [min, max] = grid.color_range();
                  ImGui::TextFormat("{:.6g} .. {:.6g}", min, max);
              } else {
                  if (ImGui::DragFloatRange2("##scale", &grid.scale_min,
                                             &grid.scale_max, 0.01f))
                      is_modified = true;
              }
              ImGui::PopItemWidth();
              ImGui::TableNextColumn();
              if (ImPlot::ColormapButton(
                    ImPlot::GetColormapName(grid.color_map),
                    ImVec2(225, 0),
                    grid.color_map)) {
                  grid.color_map = (grid.color_map + 1) %
                                   ImPlot::GetColormapCount();
                  is_modified = true;
              }

              ImGui::TableNextColumn();
              ImGui::PushItemWidth(-1);
              if (ImGui::DragFraction("##timestep", &grid.timestep))
                  is_modified = true;
              ImGui::PopItemWidth();

              ImGui::TableNextColumn();
              const auto previous = observation_name(ids, ed.pj, grid.compo_id,
                                                     grid.tn_id, grid.mdl_id);
              if (show_select_model_box("Select model",
                                        "Choose model to observe",
                                        app,
                                        ed,
                                        tn,
                                        grid)) {
                  rename_observation(grid.name, previous.sv(),
                                     observation_name(ids, ed.pj, grid.compo_id,
                                                      grid.tn_id, grid.mdl_id));
                  is_modified = true;

                  if (auto* mdl = ed.pj.sim.models.try_to_get(grid.mdl_id)) {
                      grid.auto_scale = mdl->type != dynamics_type::hsm_wrapper;

                      if (mdl->type == dynamics_type::hsm_wrapper) {
                          const auto& hw = get_dyn<hsm_wrapper>(*mdl);

                          if (auto* hsm = ed.pj.sim.hsms.try_to_get(hw.id);
                              hsm) {
                              grid.scale_min = 0.f;
                              grid.scale_max = static_cast<float>(
                                hsm->compute_max_state_used());
                          } else {
                              grid.scale_min = 0.f;
                              grid.scale_max = 255.f;
                          }
                      }
                  }
              }

              if (auto* mdl = ed.pj.sim.models.try_to_get(grid.mdl_id); mdl) {
                  ImGui::SameLine();
                  ImGui::TextUnformatted(
                    dynamics_type_names[ordinal(mdl->type)]);
              }

              ImGui::TableNextColumn();

              if (ImGui::Button("Delete"))
                  to_del = id;

              ImGui::PopID();
          });

        ImGui::EndTable();
    }

    if (ed.pj.grid_observers.can_alloc() or ed.pj.grid_observers.grow<3, 2>()) {
        if (ImGui::Button("+##grid")) {
            auto&      grid    = ed.pj.alloc_grid_observer();
            const auto grid_id = ed.pj.grid_observers.get_id(grid);

            grid.parent_id = ed.pj.tree_nodes.get_id(tn);
            grid.compo_id  = undefined<component_id>();
            grid.tn_id     = undefined<tree_node_id>();
            grid.mdl_id    = undefined<model_id>();
            tn.grid_observer_ids.emplace_back(grid_id);

            is_modified = true;
        }
    }

    if (to_del.has_value()) {
        is_modified = true;
        ed.pj.grid_observers.free(*to_del);
    }

    return is_modified;
}

} // namespace irt
