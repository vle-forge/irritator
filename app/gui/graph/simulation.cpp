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
#include "internal.hpp"
#include "observer-widgets.hpp"

namespace irt {

bool show_local_observers(application&            app,
                          project_editor&         ed,
                          const component_access& ids,
                          tree_node&              tn,
                          const component& /*compo*/,
                          const graph_component& /*cgraph*/) noexcept
{
    auto       to_del      = std::optional<graph_observer_id>();
    auto       is_modified = false;
    const auto can_alloc =
      ed.pj.graph_observers.can_alloc(1) or ed.pj.graph_observers.grow<3, 2>(8);

    if (ImGui::BeginTable("Graph observers", 7)) {
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("scale");
        ImGui::TableSetupColumn("colors");
        ImGui::TableSetupColumn("hide unobserved",
                                ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("time-step");
        ImGui::TableSetupColumn("model");
        ImGui::TableSetupColumn("", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();

        tn.graph_observer_ids.erase_if([&](const auto id) {
            return ed.pj.graph_observers.try_to_get(id) == nullptr;
        });

        for (const auto id : tn.graph_observer_ids) {
            auto& graph = ed.pj.graph_observers.get(id);
            ImGui::PushID(get_index(id));

            ImGui::TableNextRow();
            ImGui::TableNextColumn();

            is_modified = show_observer_name(graph) or is_modified;

            ImGui::TableNextColumn();
            is_modified = show_observer_scale(graph) or is_modified;

            ImGui::TableNextColumn();
            is_modified = show_observer_colormap(graph) or is_modified;

            ImGui::TableNextColumn();
            if (ImGui::Checkbox("##hide-unobserved", &graph.hide_unobserved))
                is_modified = true;
            ImGui::SetItemTooltip("Hide the nodes without observer");

            ImGui::TableNextColumn();
            is_modified = show_observer_timestep(graph) or is_modified;

            ImGui::TableNextColumn();
            const auto previous = observation_name(ids, ed.pj, graph.compo_id,
                                                   graph.tn_id, graph.mdl_id);
            if (show_select_model_box("Select model",
                                      "Choose model to observe",
                                      app,
                                      ed,
                                      tn,
                                      graph)) {
                rename_observation(graph.name, previous.sv(),
                                   observation_name(ids, ed.pj, graph.compo_id,
                                                    graph.tn_id, graph.mdl_id));
                is_modified = true;

                init_observer_scale(ed.pj, graph);
            }

            ImGui::SameLine();
            show_model_type(ed.pj, graph.mdl_id);

            ImGui::TableNextColumn();

            if (show_observer_delete(ed))
                to_del = id;

            ImGui::PopID();
        }

        ImGui::EndTable();
    }

    ImGui::BeginDisabled(ed.is_running());
    const auto add = can_alloc and ImGui::Button("+##graph");
    ImGui::EndDisabled();

    if (add) {
        auto&      graph    = ed.pj.alloc_graph_observer();
        const auto graph_id = ed.pj.graph_observers.get_id(graph);

        graph.parent_id = ed.pj.tree_nodes.get_id(tn);
        graph.compo_id  = undefined<component_id>();
        graph.tn_id     = undefined<tree_node_id>();
        graph.mdl_id    = undefined<model_id>();
        tn.graph_observer_ids.emplace_back(graph_id);

        is_modified = true;
    }

    if (to_del.has_value()) {
        is_modified = true;
        ed.pj.graph_observers.free(*to_del);
    }

    return is_modified;
}

} // namespace irt
