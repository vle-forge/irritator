// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/format.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>

#include "application.hpp"
#include "imgui.h"
#include "internal.hpp"

#include <optional>
#include <string_view>

namespace irt {

void component_selector::update() noexcept
{
    const auto& app = container_of(this, &application::component_sel);
    m_list.update(app.mod);
}

static small_string<160> entry_place(const component_entry& e) noexcept
{
    small_string<160> ret;

    if (e.is_saved())
        format(ret, "{}/{}/{}", e.registry.sv(), e.dir.sv(), e.file.sv());
    else
        ret = "unsaved";

    return ret;
}

static void color_square(const ImVec4& color) noexcept
{
    ImGui::ColorButton("##color", color,
                       ImGuiColorEditFlags_NoInputs |
                         ImGuiColorEditFlags_NoLabel |
                         ImGuiColorEditFlags_NoTooltip);
    ImGui::SameLine();
}

std::optional<component_id> component_selector::show_list(
  const component_id current,
  const options&     opts,
  const bool         in_menu) const noexcept
{
    const auto& app = container_of(this, &application::component_sel);
    m_list.update(app.mod);

    std::optional<component_id> ret;

    if (ImGui::IsWindowAppearing()) {
        m_filter.clear();
        ImGui::SetKeyboardFocusHere();
    }

    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 20.f);
    small_string<64> typed = m_filter;
    if (ImGui::InputTextWithHint(
          "##filter", "Search a name, a directory, a file", typed.begin(),
          static_cast<size_t>(typed.capacity())))
        m_filter.assign(std::string_view(typed.c_str()));

    if (not in_menu and opts.allow_none) {
        color_square(
          to_ImVec4(app.config.vars.colors[style_color::component_undefined]));
        if (ImGui::Selectable("(none)", is_undefined(current)))
            ret = undefined<component_id>();
    }

    const auto info_x = ImGui::GetFontSize() * 14.f;

    app.mod.read([&](const auto&, const auto& ids) noexcept {
        auto shown = 0;

        for (const auto& e : m_list.entries()) {
            if (not opts.accepts(e.type) or not ids.exists(e.id) or
                not matches(e, m_filter.sv()))
                continue;

            ++shown;
            const auto loop = m_list.makes_loop(ids, opts.parent, e.id);

            ImGui::PushID(static_cast<int>(get_index(e.id)));
            const auto col = get_component_color(app, e.id);
            color_square(ImVec4(col[0], col[1], col[2], col[3]));

            if (ImGui::Selectable(e.name.c_str(), e.id == current,
                                  loop ? ImGuiSelectableFlags_Disabled
                                       : ImGuiSelectableFlags_None))
                ret = e.id;

            ImGui::SameLine(info_x);
            if (loop)
                ImGui::TextDisabled("%s · contains this component",
                                    component_type_names[ordinal(e.type)]);
            else
                ImGui::TextDisabled("%s · %s",
                                    component_type_names[ordinal(e.type)],
                                    entry_place(e).c_str());

            ImGui::PopID();
        }

        if (shown == 0)
            ImGui::TextDisabled("No component matches.");
    });

    return ret;
}

component_selector::result_t component_selector::combobox(
  const char*        label,
  const component_id current,
  const options&     opts) const noexcept
{
    const auto&       app = container_of(this, &application::component_sel);
    small_string<160> preview("(none)");

    app.mod.read([&](const auto& fs, const auto& ids) noexcept {
        if (not ids.exists(current))
            return;

        const auto& c = ids.components[current];
        if (const auto* f = fs.file_paths.try_to_get(
              ids.component_file_paths[current].file)) {
            if (const auto* d = fs.dir_paths.try_to_get(f->parent))
                format(preview, "{} ({})", c.name.sv(), d->path.sv());
            else
                preview = c.name.sv();
        } else {
            format(preview, "{} (unsaved)", c.name.sv());
        }
    });

    result_t ret{ .id = undefined<component_id>(), .is_done = false };

    if (ImGui::BeginCombo(label, preview.c_str(),
                          ImGuiComboFlags_HeightLarge)) {
        if (const auto id = show_list(current, opts, false)) {
            ret = result_t{ .id = *id, .is_done = true };
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndCombo();
    }

    return ret;
}

component_selector::result_t component_selector::menu(
  const char*    label,
  const options& opts) const noexcept
{
    result_t ret{ .id = undefined<component_id>(), .is_done = false };

    if (ImGui::BeginMenu(label)) {
        if (const auto id = show_list(undefined<component_id>(), opts, true);
            id and is_defined(*id))
            ret = result_t{ .id = *id, .is_done = true };

        ImGui::EndMenu();
    }

    return ret;
}

} // namespace irt
