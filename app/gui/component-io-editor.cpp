// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/format.hpp>
#include <irritator/io.hpp>

#include "application.hpp"
#include "component-io-editor.hpp"
#include "imgui.h"
#include "internal.hpp"

namespace irt {

static constexpr io_side sides[] = { io_side::input, io_side::output };

static constexpr const char* side_names[] = { "Input", "Output" };

static const char* name_of(const io_side side) noexcept
{
    return side_names[ordinal(side)];
}

static bool port_combo(const char*                 label,
                       const component::port_type& ports,
                       port_id&                    selected) noexcept
{
    const auto  old     = selected;
    const char* preview = ports.exists(selected)
                            ? ports.get<port_str>(selected).c_str()
                            : "-";

    if (ImGui::BeginCombo(label, preview)) {
        for (const auto id : ports) {
            ImGui::PushID(get_index(id));
            if (ImGui::Selectable(ports.get<port_str>(id).c_str(),
                                  id == selected))
                selected = id;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    return selected != old;
}

static void post_connection(application&       app,
                            const component_id id,
                            const io_side      side,
                            const port_id      parent,
                            const io_target&   target) noexcept
{
    app.post_modeling_write(
      [id, side, parent, target](auto&, auto& ids) noexcept {
          if (not ids.exists(id))
              return;

          if (connect(ids, id, side, parent, target).has_error())
              log(log_level::error,
                  std::string_view("component: fail to add the connection"));
          else
              ids.components[id].file_status = component_file_status::modified;
      });
}

static void post_disconnection(application&       app,
                               const component_id id,
                               const io_side      side,
                               const u32          con) noexcept
{
    app.post_modeling_write([id, side, con](auto&, auto& ids) noexcept {
        if (not ids.exists(id))
            return;

        disconnect(ids, id, side, con);
        ids.components[id].file_status = component_file_status::modified;
    });
}

bool component_io_editor::show(application&       app,
                               const component_id id,
                               component&         compo) noexcept
{
    auto changed = false;

    if (ImGui::CollapsingHeader("Ports")) {
        if (compo.type == component_type::hsm) {
            ImGui::TextWrapped(
              "HSM component have four input and four output ports. You can "
              "select input ports from the state conditions and the output "
              "ports from the state actions.");
        } else {
            ImGui::PushID("ports");
            for (const auto side : sides) {
                ImGui::PushID(ordinal(side));
                changed = show_ports(compo, side) or changed;
                ImGui::PopID();
            }
            ImGui::PopID();
        }
    }

    if (not has_children(compo.type))
        return changed;

    app.mod.read([&](const auto&, const auto& ids) noexcept {
        if (ImGui::CollapsingHeader("Connections")) {
            ImGui::PushID("connections");
            for (const auto side : sides) {
                ImGui::PushID(ordinal(side));
                show_connections(app, ids, id, compo, side);
                ImGui::PopID();
            }
            ImGui::PopID();
        }

        if (ImGui::CollapsingHeader("Connection packs")) {
            list_child_components(ids, compo, m_children);

            ImGui::PushID("packs");
            for (const auto side : sides) {
                ImGui::PushID(ordinal(side));
                changed = show_packs(ids, compo, side) or changed;
                ImGui::PopID();
            }
            ImGui::PopID();
        }
    });

    return changed;
}

bool component_io_editor::show_ports(component&    compo,
                                     const io_side side) noexcept
{
    auto& ports   = ports_of(compo, side);
    auto  to_del  = undefined<port_id>();
    auto  changed = false;

    ImGui::SeparatorText(name_of(side));

    for (const auto id : ports) {
        ImGui::PushID(get_index(id));

        if (ImGui::Button("x"))
            to_del = id;

        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.5f);
        auto name = ports.get<port_str>(id);
        if (ImGui::InputFilteredString("##name", name) and not name.empty()) {
            if (is_port_name_used(ports, name.sv(), id)) {
                log(log_level::error, [&](auto& msg) noexcept {
                    format(msg, "component: a port is already named {}",
                           name.sv());
                });
            } else {
                ports.get<port_str>(id) = name;
                changed                 = true;
            }
        }

        ImGui::SameLine();
        ImGui::SetNextItemWidth(-FLT_MIN);
        auto option = static_cast<int>(ordinal(ports.get<port_option>(id)));
        if (ImGui::Combo("##option", &option, port_option_names,
                         length(port_option_names))) {
            ports.get<port_option>(id) = enum_cast<port_option>(option);
            changed                    = true;
        }

        ImGui::PopID();
    }

    if (is_defined(to_del)) {
        ports.free(to_del);
        changed = true;
    }

    if (ImGui::Button("Add a port"))
        changed = is_defined(
                    add_port(ports, side == io_side::input ? "in" : "out")) or
                  changed;

    return changed;
}

void component_io_editor::show_connections(application&            app,
                                           const component_access& ids,
                                           const component_id      id,
                                           const component&        compo,
                                           const io_side side) noexcept
{
    ImGui::SeparatorText(name_of(side));

    list_connections(ids, compo, side, m_connections);

    if (not m_connections.empty()) {
        const auto rows   = std::min<i64>(m_connections.ssize(), 10);
        const auto height = ImGui::GetFrameHeightWithSpacing() *
                            static_cast<float>(rows);

        if (ImGui::BeginChild("##connections", ImVec2(0.f, height))) {
            ImGuiListClipper clipper;
            clipper.Begin(m_connections.ssize(),
                          ImGui::GetFrameHeightWithSpacing());

            while (clipper.Step()) {
                for (auto i = clipper.DisplayStart; i < clipper.DisplayEnd;
                     ++i) {
                    const auto& con = m_connections[i];

                    ImGui::PushID(static_cast<int>(con.id));
                    if (ImGui::Button("x"))
                        post_disconnection(app, id, side, con.id);

                    ImGui::SameLine();
                    if (const auto text = describe(ids, compo, side, con);
                        text.empty())
                        ImGui::TextDisabled("broken connection, not saved");
                    else
                        ImGui::TextUnformatted(text.c_str());
                    ImGui::PopID();
                }
            }
        }
        ImGui::EndChild();
    }

    show_new_connection(app, ids, id, compo, side);
}

void component_io_editor::show_target(const component_access& ids,
                                      const component&        compo,
                                      io_target&              target) noexcept
{
    const auto old = target;

    if (compo.type == component_type::grid) {
        if (const auto* g = ids.grid_components.try_to_get(compo.id.grid_id)) {
            ImGui::SliderInt("Row", &target.row, 0, g->row() - 1, "%d",
                             ImGuiSliderFlags_AlwaysClamp);
            ImGui::SliderInt("Column", &target.col, 0, g->column() - 1, "%d",
                             ImGuiSliderFlags_AlwaysClamp);
            target.row = std::clamp(target.row, 0, g->row() - 1);
            target.col = std::clamp(target.col, 0, g->column() - 1);
        }
    } else {
        const auto is_graph = compo.type == component_type::graph;
        const auto chosen   = is_graph ? is_defined(target.node)
                                       : is_defined(target.child);
        const auto name     = chosen ? target_name(ids, compo, target)
                                     : small_string<128>("-");

        if (ImGui::BeginCombo(is_graph ? "Node" : "Child", name.c_str(),
                              ImGuiComboFlags_HeightLarge)) {
            if (ImGui::IsWindowAppearing()) {
                m_filter.clear();
                ImGui::SetKeyboardFocusHere();
            }

            ImGui::SetNextItemWidth(-FLT_MIN);
            FilterInput("Search a name", m_filter);

            list_targets(ids, compo, m_filter.sv(), m_targets);

            ImGuiListClipper clipper;
            clipper.Begin(m_targets.ssize());
            while (clipper.Step()) {
                for (auto i = clipper.DisplayStart; i < clipper.DisplayEnd;
                     ++i) {
                    const auto& t = m_targets[i];

                    ImGui::PushID(i);
                    if (ImGui::Selectable(target_name(ids, compo, t).c_str(),
                                          t.child == old.child and
                                            t.node == old.node)) {
                        target.child = t.child;
                        target.node  = t.node;
                    }
                    ImGui::PopID();
                }
            }

            ImGui::EndCombo();
        }
    }

    if (target != old)
        target.port.clear();
}

void component_io_editor::show_new_connection(application&            app,
                                              const component_access& ids,
                                              const component_id      id,
                                              const component&        compo,
                                              const io_side side) noexcept
{
    const auto& parents = ports_of(compo, side);
    auto&       state   = m_sides[ordinal(side)];

    if (parents.empty()) {
        ImGui::TextDisabled("Add a port to connect it");
        return;
    }

    port_combo("Port", parents, state.parent);
    show_target(ids, compo, state.target);
    list_ports(ids, compo, side, state.target, m_ports);

    const auto it = std::ranges::find_if(m_ports, [&](const auto& p) noexcept {
        return p.port == state.target.port;
    });
    if (it == m_ports.end())
        state.target.port.clear();

    const auto preview = small_string<128>(
      it == m_ports.end() ? std::string_view("-") : it->name);

    ImGui::BeginDisabled(m_ports.empty());
    if (ImGui::BeginCombo("Target", preview.c_str())) {
        for (auto i = 0; i < m_ports.ssize(); ++i) {
            ImGui::PushID(i);
            if (ImGui::Selectable(small_string<128>(m_ports[i].name).c_str(),
                                  m_ports[i].port == state.target.port))
                state.target.port = m_ports[i].port;
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }
    ImGui::EndDisabled();

    const auto exists = std::ranges::any_of(
      m_connections, [&](const auto& con) noexcept {
          return con.parent == state.parent and con.target == state.target;
      });

    ImGui::BeginDisabled(exists or not parents.exists(state.parent) or
                         not state.target.has_port());
    if (ImGui::Button("Connect"))
        post_connection(app, id, side, state.parent, state.target);
    ImGui::EndDisabled();

    if (exists) {
        ImGui::SameLine();
        ImGui::TextDisabled("already connected");
    }
}

/// The text of a pack, empty if one of its ports no longer exists.
static small_string<254> describe(const component_access& ids,
                                  const component&        compo,
                                  const io_side           side,
                                  const connection_pack&  pack) noexcept
{
    const auto& parents = ports_of(compo, side);
    if (not parents.exists(pack.parent_port))
        return {};

    const auto parent = parents.get<port_str>(pack.parent_port).sv();

    if (is_undefined(pack.child_component))
        return pack.child_port_name.empty()
                 ? small_string<254>{}
                 : format_n<254>("{} to the port {} of every child", parent,
                                 pack.child_port_name.sv());

    if (not ids.exists(pack.child_component))
        return {};

    const auto& child = ids.components[pack.child_component];
    const auto& ports = ports_of(child, side);
    if (not ports.exists(pack.child_port))
        return {};

    return format_n<254>("{} to component {} port {}", parent, child.name.sv(),
                         ports.get<port_str>(pack.child_port).sv());
}

bool component_io_editor::show_packs(const component_access& ids,
                                     component&              compo,
                                     const io_side           side) noexcept
{
    auto& packs   = packs_of(compo, side);
    auto& pack    = m_sides[ordinal(side)].pack;
    auto  to_del  = -1;
    auto  changed = false;

    ImGui::SeparatorText(name_of(side));

    for (auto i = 0; i < packs.ssize(); ++i) {
        ImGui::PushID(i);
        if (ImGui::Button("x"))
            to_del = i;
        ImGui::SameLine();
        if (const auto text = describe(ids, compo, side, packs[i]);
            text.empty())
            ImGui::TextDisabled("broken pack");
        else
            ImGui::TextWrapped("%s", text.c_str());
        ImGui::PopID();
    }

    if (to_del >= 0) {
        packs.erase(packs.begin() + to_del);
        changed = true;
    }

    if (ports_of(compo, side).empty()) {
        ImGui::TextDisabled("Add a port to connect it");
        return changed;
    }

    port_combo("Port", ports_of(compo, side), pack.parent_port);

    const auto by_name = is_undefined(pack.child_component);
    const auto preview = by_name ? "every child"
                         : ids.exists(pack.child_component)
                           ? ids.components[pack.child_component].name.c_str()
                           : "-";

    if (ImGui::BeginCombo("Children", preview)) {
        if (ImGui::Selectable("every child", by_name)) {
            pack.child_component = undefined<component_id>();
            pack.child_port      = undefined<port_id>();
        }

        for (const auto child : m_children) {
            ImGui::PushID(get_index(child));
            if (ImGui::Selectable(ids.components[child].name.c_str(),
                                  child == pack.child_component)) {
                pack.child_component = child;
                pack.child_port      = undefined<port_id>();
                pack.child_port_name.clear();
            }
            ImGui::PopID();
        }
        ImGui::EndCombo();
    }

    if (is_undefined(pack.child_component))
        ImGui::InputSmallString("Target", pack.child_port_name);
    else if (ids.exists(pack.child_component))
        port_combo("Target",
                   ports_of(ids.components[pack.child_component], side),
                   pack.child_port);

    const auto complete = not describe(ids, compo, side, pack).empty();
    const auto exists   = std::ranges::find(packs, pack) != packs.end();

    ImGui::BeginDisabled(exists or not complete);
    if (ImGui::Button("Connect")) {
        packs.push_back(pack);
        changed = true;
    }
    ImGui::EndDisabled();

    if (exists) {
        ImGui::SameLine();
        ImGui::TextDisabled("already connected");
    }

    return changed;
}

} // namespace irt
