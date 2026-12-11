// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "node-editor.hpp"

#include <imgui_internal.h>

#include <algorithm>
#include <cmath>

namespace irt::node_editor {

bool editor::begin_canvas(const char* str_id, const u32 node_count) noexcept
{
    if (not ImGui::BeginChild(str_id, ImVec2(0.f, 0.f), ImGuiChildFlags_None,
                              ImGuiWindowFlags_NoScrollbar |
                                ImGuiWindowFlags_NoScrollWithMouse |
                                ImGuiWindowFlags_NoMove)) {
        ImGui::EndChild();
        return false;
    }

    const auto& style     = ImGui::GetStyle();
    m_layout.title_height = ImGui::GetFrameHeight();
    m_layout.row_height   = ImGui::GetTextLineHeightWithSpacing();
    m_layout.padding      = style.ItemSpacing.x;
    m_layout.pin_radius   = 4.f;
    m_layout.content_width = 12.f * ImGui::GetFontSize();

    const auto origin = ImGui::GetCursorScreenPos();
    const auto avail  = ImGui::GetContentRegionAvail();
    const auto size = ImVec2(std::max(avail.x, 50.f), std::max(avail.y, 50.f));
    m_canvas        = rect<ImVec2>{ origin,
                                    ImVec2(origin.x + size.x, origin.y + size.y) };

    // The button captures the clicks on the empty canvas: without it a click
    // drags the parent window. The widgets of the nodes, submitted after,
    // take the hover over it.
    ImGui::SetNextItemAllowOverlap();
    ImGui::InvisibleButton("##canvas", size,
                           ImGuiButtonFlags_MouseButtonLeft |
                             ImGuiButtonFlags_MouseButtonRight |
                             ImGuiButtonFlags_MouseButtonMiddle);
    m_mouse_enabled = ImGui::IsItemHovered() or ImGui::IsItemActive();

    // The wheel zooms the canvas: the parent windows must not scroll.
    (void)ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);

    const auto& io = ImGui::GetIO();
    if (ImGui::IsItemActive() and ImGui::IsMouseDown(ImGuiMouseButton_Middle)) {
        m_camera.scrolling.x += io.MouseDelta.x;
        m_camera.scrolling.y += io.MouseDelta.y;
    }

    if (ImGui::IsItemHovered() and io.MouseWheel != 0.f) {
        // Ctrl doubles the zoom per tick to cross the many decades between
        // the fit of a large graph and a readable node.
        const auto step = io.KeyCtrl ? 2.f : 1.1f;
        const auto zoom = std::clamp(m_camera.zoom *
                                       std::pow(step, io.MouseWheel),
                                     lowest_zoom(), max_zoom);
        m_camera.zoom_at(m_canvas.min, io.MousePos, zoom);
    }

    if (m_cache.size() != node_count) {
        m_cache.resize(node_count);
        m_node_selected.resize(node_count, u8{ 0 });
        positions_changed();
    }

    m_hovered_node.reset();
    m_hovered_link.reset();
    m_hovered_input.reset();
    m_hovered_output.reset();

    return true;
}

void editor::begin_content(const u32    node,
                           const ImVec2 pos,
                           const float  limit) noexcept
{
    auto* window = ImGui::GetCurrentWindow();

    m_saved_work_max_x    = window->WorkRect.Max.x;
    m_saved_content_max_x = window->ContentRegionRect.Max.x;

    window->WorkRect.Max.x          = pos.x + limit;
    window->ContentRegionRect.Max.x = pos.x + limit;

    ImGui::SetCursorScreenPos(pos);

    // EndGroup() includes the rectangle of the last item in the group bounds:
    // without an item in the content, a node would take the size of the
    // previous node or of the canvas.
    ImGui::GetCurrentContext()->LastItemData.Rect = ImRect(pos, pos);

    ImGui::PushID(static_cast<int>(node));
    ImGui::PushItemWidth(limit * 0.65f);
    ImGui::BeginGroup();
}

ImVec2 editor::end_content() noexcept
{
    ImGui::EndGroup();
    const auto size = ImGui::GetItemRectSize();

    ImGui::PopItemWidth();
    ImGui::PopID();

    auto* window                    = ImGui::GetCurrentWindow();
    window->WorkRect.Max.x          = m_saved_work_max_x;
    window->ContentRegionRect.Max.x = m_saved_content_max_x;

    return size;
}

void editor::draw_grid() const noexcept
{
    auto*      dl   = ImGui::GetWindowDrawList();
    const auto step = 64.f * m_camera.zoom;

    dl->AddRectFilled(m_canvas.min, m_canvas.max,
                      ImGui::GetColorU32(ImGuiCol_FrameBg));

    // Too dense lines cost without helping.
    if (step < 8.f)
        return;

    const auto col = ImGui::GetColorU32(ImGuiCol_Border, 0.5f);
    for (auto x = std::fmod(m_camera.scrolling.x, step);
         x < m_canvas.max.x - m_canvas.min.x; x += step)
        dl->AddLine(ImVec2(m_canvas.min.x + x, m_canvas.min.y),
                    ImVec2(m_canvas.min.x + x, m_canvas.max.y), col);

    for (auto y = std::fmod(m_camera.scrolling.y, step);
         y < m_canvas.max.y - m_canvas.min.y; y += step)
        dl->AddLine(ImVec2(m_canvas.min.x, m_canvas.min.y + y),
                    ImVec2(m_canvas.max.x, m_canvas.min.y + y), col);
}

void editor::draw_link(const bezier<ImVec2>& b,
                       const bool            selected) const noexcept
{
    ImGui::GetWindowDrawList()->AddBezierCubic(
      b.p0, b.p1, b.p2, b.p3,
      selected ? ImGui::GetColorU32(ImGuiCol_PlotLinesHovered)
               : ImGui::GetColorU32(ImGuiCol_Text, 0.6f),
      selected ? 3.f : 1.5f);
}

void editor::draw_straight_link(const ImVec2 from,
                                const ImVec2 to,
                                const bool   selected,
                                const float  arrow_gap) const noexcept
{
    auto*      dl  = ImGui::GetWindowDrawList();
    const auto col = selected ? ImGui::GetColorU32(ImGuiCol_PlotLinesHovered)
                              : ImGui::GetColorU32(ImGuiCol_Text, 0.6f);

    dl->AddLine(from, to, col, selected ? 3.f : 1.5f);

    const auto dx  = to.x - from.x;
    const auto dy  = to.y - from.y;
    const auto len = std::sqrt(dx * dx + dy * dy);

    if (arrow_gap < 0.f or len <= arrow_gap + 1.f)
        return;

    // The arrow stops at the border of the destination, approximated by a
    // circle of the node half size.
    const auto ux  = dx / len;
    const auto uy  = dy / len;
    const auto tip = ImVec2(to.x - ux * arrow_gap, to.y - uy * arrow_gap);
    const auto a   = 8.f;
    dl->AddTriangleFilled(
      tip,
      ImVec2(tip.x - ux * a - uy * a * 0.5f, tip.y - uy * a + ux * a * 0.5f),
      ImVec2(tip.x - ux * a + uy * a * 0.5f, tip.y - uy * a - ux * a * 0.5f),
      col);
}

void editor::end_canvas(events& ev) noexcept
{
    const auto has_selection = not m_selected_nodes.empty() or
                               not m_selected_links.empty();

    if (has_selection and not read_only and
        ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) and
        not ImGui::GetIO().WantTextInput) {
        ev.delete_selection    = ImGui::IsKeyReleased(ImGuiKey_Delete);
        ev.duplicate_selection = ImGui::IsKeyReleased(ImGuiKey_D);
    }

    if (ImGui::BeginPopup(item_menu_id)) {
        if (ImGui::MenuItem("Delete", "Del"))
            ev.delete_selection = true;
        ImGui::EndPopup();
    }

    ImGui::EndChild();
}

ImVec2 editor::node_size(const u32 node,
                         const u32 inputs,
                         const u32 outputs) const noexcept
{
    const auto& c = m_cache[node];

    return ImVec2(c.width,
                  m_layout.title_height +
                    static_cast<float>(inputs + outputs) * m_layout.row_height +
                    c.content_height + m_layout.padding);
}

ImVec2 editor::input_pin(const ImVec2 node_pos, const u32 port) const noexcept
{
    return ImVec2(node_pos.x, node_pos.y + (m_layout.title_height +
                                            (static_cast<float>(port) + 0.5f) *
                                              m_layout.row_height) *
                                             m_camera.zoom);
}

ImVec2 editor::output_pin(const ImVec2 node_pos,
                          const u32    node,
                          const u32    inputs,
                          const u32    port) const noexcept
{
    const auto& c = m_cache[node];

    return ImVec2(node_pos.x + c.width * m_camera.zoom,
                  node_pos.y +
                    (m_layout.title_height +
                     static_cast<float>(inputs) * m_layout.row_height +
                     c.content_height +
                     (static_cast<float>(port) + 0.5f) * m_layout.row_height) *
                      m_camera.zoom);
}

void editor::select_node(const u32 node, const bool add) noexcept
{
    ++m_selection_version;

    if (not add)
        clear_selection();

    if (is_selected(node)) {
        m_node_selected[node] = 0;
        if (auto it = std::ranges::find(m_selected_nodes, node);
            it != m_selected_nodes.end())
            m_selected_nodes.erase(it);
    } else if (node < m_node_selected.size()) {
        m_node_selected[node] = 1;
        m_selected_nodes.push_back(node);
    }
}

void editor::select_link(const u32 link, const bool add) noexcept
{
    if (not add)
        clear_selection();

    if (link >= m_link_selected.size())
        m_link_selected.resize(link + 1u, u8{ 0 });

    if (m_link_selected[link]) {
        m_link_selected[link] = 0;
        if (auto it = std::ranges::find(m_selected_links, link);
            it != m_selected_links.end())
            m_selected_links.erase(it);
    } else {
        m_link_selected[link] = 1;
        m_selected_links.push_back(link);
    }
}

void editor::clear_selection() noexcept
{
    ++m_selection_version;

    for (const auto node : m_selected_nodes)
        if (node < m_node_selected.size())
            m_node_selected[node] = 0;

    for (const auto link : m_selected_links)
        m_link_selected[link] = 0;

    m_selected_nodes.clear();
    m_selected_links.clear();
}

void editor::reset() noexcept
{
    clear_selection();
    m_cache.clear();
    m_node_selected.clear();
    m_drag          = drag_type::none;
    positions_changed();
}

editor::cell_range editor::index_cells(const ImVec2 min,
                                       const ImVec2 max) const noexcept
{
    const auto to_cell = [&](const float v, const u32 count) noexcept {
        const auto c = std::floor(v / m_index_cell);
        return static_cast<u32>(
          std::clamp(c, 0.f, static_cast<float>(count - 1u)));
    };

    return cell_range{ to_cell(min.x - m_index_world.min.x, m_index_columns),
                       to_cell(min.y - m_index_world.min.y, m_index_rows),
                       to_cell(max.x - m_index_world.min.x, m_index_columns),
                       to_cell(max.y - m_index_world.min.y, m_index_rows) };
}

bool editor::mark_cell(const ImVec2 p, const bool selected) noexcept
{
    const auto x = (p.x - m_canvas.min.x) / cell_pixels;
    const auto y = (p.y - m_canvas.min.y) / cell_pixels;

    if (x < 0.f or y < 0.f)
        return false;

    const auto cx = static_cast<u32>(x);
    const auto cy = static_cast<u32>(y);
    if (cx >= m_cells_columns or cy >= m_cells_rows)
        return false;

    constexpr u8 unselected_node = 1;
    constexpr u8 selected_node   = 2;

    auto& cell = m_cells[static_cast<sz>(cy) * m_cells_columns + cx];
    if ((cell & selected_node) or (not selected and cell != 0))
        return false;

    cell |= selected ? selected_node : unselected_node;
    return true;
}

} // namespace irt::node_editor
