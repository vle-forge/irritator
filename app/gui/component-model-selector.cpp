// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "application.hpp"
#include "internal.hpp"

#include <irritator/core.hpp>
#include <irritator/format.hpp>
#include <irritator/helpers.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

namespace irt {

bool component_model_selector::is_in_cell(const project&     pj,
                                          const tree_node_id tn) const noexcept
{
    for (const auto* cur = pj.tree_nodes.try_to_get(tn); cur;
         cur             = cur->tree.get_parent())
        if (pj.tree_nodes.get_id(*cur) == m_cell_tn)
            return true;

    return false;
}

bool component_model_selector::is_choice_valid(const project& pj) const noexcept
{
    const auto* tn = pj.tree_nodes.try_to_get(m_choice.tn_id);
    if (not tn or not is_in_cell(pj, m_choice.tn_id) or
        not pj.sim.models.try_to_get(m_choice.mdl_id))
        return false;

    auto found = false;
    for_each_model(pj.sim, *tn, [&](const auto, const auto& mdl) noexcept {
        found = found or pj.sim.models.get_id(mdl) == m_choice.mdl_id;
    });

    return found;
}

void component_model_selector::update(const project&     pj,
                                      const tree_node_id parent_id,
                                      const component_id compo_id,
                                      const tree_node_id tn_id,
                                      const model_id     mdl_id) noexcept
{
    auto& app = container_of(this, &application::component_model_sel);

    app.mod.read([&](const auto&, const auto& ids) noexcept {
        build_cell_entries(pj, ids, parent_id, m_cells);
    });

    m_choice  = access{ .parent_id = parent_id,
                        .compo_id  = undefined<component_id>(),
                        .tn_id     = undefined<tree_node_id>(),
                        .mdl_id    = undefined<model_id>() };
    m_cell_tn = undefined<tree_node_id>();

    const auto it = std::ranges::find_if(
      m_cells, [&](const auto& c) noexcept { return c.id == compo_id; });
    if (it == m_cells.end())
        return;

    m_choice.compo_id = compo_id;
    m_cell_tn         = it->tn;
    m_choice.tn_id    = tn_id;
    m_choice.mdl_id   = mdl_id;

    if (not is_choice_valid(pj)) {
        m_choice.tn_id  = undefined<tree_node_id>();
        m_choice.mdl_id = undefined<model_id>();
    }
}

void component_model_selector::show_tree(const project&          pj,
                                         const component_access& ids,
                                         const tree_node&        tn) noexcept
{
    const auto tn_id   = pj.tree_nodes.get_id(tn);
    const auto is_root = tn_id == m_cell_tn;
    const auto name    = ids.exists(tn.id) ? ids.components[tn.id].name.sv()
                                           : std::string_view("?");

    small_string<96> label;
    if (is_root)
        format(label, "{} (first cell)", name);
    else
        format(label, "{} ({})", tn.unique_id.sv(), name);

    ImGui::PushID(static_cast<int>(get_index(tn_id)));

    if (ImGui::TreeNodeEx(label.c_str(), is_root
                                           ? ImGuiTreeNodeFlags_DefaultOpen
                                           : ImGuiTreeNodeFlags_None)) {
        auto models = 0;
        for_each_model(
          pj.sim, tn,
          [&](const std::string_view uid, const auto& mdl) noexcept {
              const auto id = pj.sim.models.get_id(mdl);
              ++models;

              small_string<96> item;
              format(item, "{}##{}", uid, get_index(id));

              if (ImGui::Selectable(item.c_str(),
                                    m_choice.tn_id == tn_id and
                                      m_choice.mdl_id == id,
                                    ImGuiSelectableFlags_DontClosePopups)) {
                  m_choice.tn_id  = tn_id;
                  m_choice.mdl_id = id;
              }

              ImGui::SameLine();
              ImGui::TextDisabled("%s", dynamics_type_names[ordinal(mdl.type)]);
          });

        auto children = 0;
        for (const auto* ch = tn.tree.get_child(); ch;
             ch             = ch->tree.get_sibling()) {
            ++children;
            show_tree(pj, ids, *ch);
        }

        if (models == 0 and children == 0)
            ImGui::TextDisabled("No model to observe.");

        ImGui::TreePop();
    }

    ImGui::PopID();
}

void component_model_selector::show_choice(const project& pj) const noexcept
{
    const auto* tn  = pj.tree_nodes.try_to_get(m_choice.tn_id);
    const auto* mdl = pj.sim.models.try_to_get(m_choice.mdl_id);

    if (not tn or not mdl) {
        ImGui::TextDisabled("Choose a model in the tree.");
        return;
    }

    // The path from the cell down to the model, read bottom up.
    small_vector<const tree_node*, max_component_stack_size> path;
    for (const auto* cur = tn; cur and pj.tree_nodes.get_id(*cur) != m_cell_tn;
         cur             = cur->tree.get_parent())
        if (not path.full())
            path.emplace_back(cur);

    small_string<254> text("cell");
    for (auto i = path.size(); i > 0; --i) {
        text.append(" > ");
        text.append(path[i - 1]->unique_id.sv());
    }

    if (const auto* uid = tn->model_id_to_unique_id.get(m_choice.mdl_id)) {
        text.append(" > ");
        text.append(uid->sv());
    }

    ImGui::TextFormat("Observed: {} ({})", text.sv(),
                      dynamics_type_names[ordinal(mdl->type)]);
}

std::optional<component_model_selector::access>
component_model_selector::combobox(const char*    label,
                                   const project& pj) noexcept
{
    auto& app = container_of(this, &application::component_model_sel);

    small_string<96> preview("(choose a component)");
    for (const auto& c : m_cells)
        if (c.id == m_choice.compo_id)
            format(preview, "{} ({}, x{})", c.name.sv(),
                   component_type_names[ordinal(c.type)], c.count);

    if (ImGui::BeginCombo(label, preview.c_str())) {
        for (const auto& c : m_cells) {
            small_string<96> item;
            format(item, "{}##{}", c.name.sv(), ordinal(c.id));

            if (ImGui::Selectable(item.c_str(), c.id == m_choice.compo_id) and
                c.id != m_choice.compo_id) {
                m_choice.compo_id = c.id;
                m_choice.tn_id    = undefined<tree_node_id>();
                m_choice.mdl_id   = undefined<model_id>();
                m_cell_tn         = c.tn;
            }

            ImGui::SameLine();
            ImGui::TextDisabled("%s, used %d times",
                                component_type_names[ordinal(c.type)], c.count);
        }

        if (m_cells.empty())
            ImGui::TextDisabled("No child to observe.");

        ImGui::EndCombo();
    }

    if (const auto* cell = pj.tree_nodes.try_to_get(m_cell_tn)) {
        if (ImGui::BeginChild(
              "##models",
              ImVec2(ImGui::GetFontSize() * 30.f, ImGui::GetFontSize() * 16.f),
              ImGuiChildFlags_Borders)) {
            app.mod.read([&](const auto&, const auto& ids) noexcept {
                show_tree(pj, ids, *cell);
            });
        }
        ImGui::EndChild();
    }

    show_choice(pj);

    if (is_defined(m_choice.compo_id) and is_defined(m_choice.tn_id) and
        is_defined(m_choice.mdl_id))
        return m_choice;

    return std::nullopt;
}

} // namespace irt
