// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "application.hpp"
#include "grid/grid-layout.hpp"
#include "internal.hpp"
#include "irritator/format.hpp"

#include <irritator/core.hpp>
#include <irritator/modeling.hpp>

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>

namespace irt {

static const char* grid_wrap_names[] = {
    "none",
    "vertical (top and bottom rows joined)",
    "horizontal (left and right columns joined)",
    "torus (both)",
};

static const char* grid_port_names[] = {
    "single (in[_*] and out[_*] ports)",
    "cardinal (N, S, W, E, NW, ... ports)",
    "offset (45, 54, 56, 65, 44, ... ports)",
};

static const char* grid_neighborhood_names[] = { "four", "eight",
                                                 "six (hexagon)" };

/// The component of every cell if they are all the same.
static auto get_default_component_id(const grid_component& g) noexcept
  -> component_id
{
    const auto children = g.children();

    if (children.empty() or std::ranges::any_of(children, [&](const auto id) {
            return id != children.front();
        }))
        return undefined<component_id>();

    return children.front();
}

static bool show_row_column_widgets(grid_component_editor_data& data) noexcept
{
    int u = 0;

    u += ImGui::InputInt("rows", &data.rows);
    u += ImGui::InputInt("columns", &data.columns);

    data.rows    = std::clamp(data.rows, grid_component::slimit::lower_bound(),
                              grid_component::slimit::upper_bound());
    data.columns = std::clamp(data.columns,
                              grid_component::slimit::lower_bound(),
                              grid_component::slimit::upper_bound());

    return u > 0;
}

template<typename Enum, std::size_t N>
static bool combo_enum(const char* label,
                       Enum&       value,
                       const char* const (&names)[N]) noexcept
{
    int selected = ordinal(value);
    if (ImGui::Combo(label, &selected, names, static_cast<int>(N)) and
        selected != ordinal(value)) {
        value = enum_cast<Enum>(selected);
        return true;
    }

    return false;
}

static bool show_grid_component_options(grid_component& grid) noexcept
{
    int u = 0;

    u += combo_enum("Wrap", grid.wrapping, grid_wrap_names);
    u += combo_enum("Neighbors", grid.neighbors, grid_neighborhood_names);
    u += combo_enum("Output ports", grid.out_ports, grid_port_names);
    u += combo_enum("Input ports", grid.in_ports, grid_port_names);

    if (grid.neighbors == grid_component::neighborhood::six) {
        if (any_equal(grid_component::port_names::offset, grid.in_ports,
                      grid.out_ports))
            ImGui::TextColored(ImVec4(1.f, 0.4f, 0.4f, 1.f),
                               "A hexagonal grid has no offset ports.");

        if (any_equal(grid.wrapping, grid_component::wrap::vertical,
                      grid_component::wrap::torus) and
            grid.row() % 2)
            ImGui::TextColored(ImVec4(1.f, 0.4f, 0.4f, 1.f),
                               "A vertically wrapped hexagonal grid needs an "
                               "even number of rows.");
    }

    return u > 0;
}

static bool show_grid_editor_options(application&                app,
                                     grid_component_editor_data& ed,
                                     grid_component&             grid) noexcept
{
    auto id = get_default_component_id(grid);
    auto u  = 0;

    {
        if (auto r = app.component_sel.combobox("Default component", id); r) {
            id = r.id;
            ++u;
        }

        ImGui::SameLine();
        HelpMarker(
          "Reset the content of the grid with the selected component.");

        if (u > 0)
            std::fill_n(grid.children().data(), grid.children().size(), id);
    }

    {
        if (auto r =
              app.component_sel.combobox("Paint component", ed.selected_id);
            r) {
            ed.selected_id = r.id;
            ++u;
        }
        ImGui::SameLine();
        HelpMarker("Select a component in the list and draw the grid using the "
                   "left button of your mouse.");
    }

    ImGui::TextUnformatted("Create input/outputs ports compatible "
                           "component:");

    ImGui::SameLine();
    if (ImGui::Button("+ generic")) {
        app.component_ed.add_generic_component_data();
    }

    ImGui::SameLine();
    if (ImGui::Button("+ grid")) {
        app.component_ed.add_grid_component_data();
    }

    ImGui::SameLine();
    if (ImGui::Button("+ graph")) {
        app.component_ed.add_graph_component_data();
    }

    return u > 0;
}

void draw_grid_cell(ImDrawList&        draw_list,
                    const grid_layout& layout,
                    const int          row,
                    const int          col,
                    const ImU32        color) noexcept
{
    if (layout.hexagon) {
        std::array<ImVec2, 6> points;
        const auto            hexagon = layout.hexagon_of(row, col);
        for (std::size_t i = 0; i < points.size(); ++i)
            points[i] = ImVec2(hexagon[i].x, hexagon[i].y);

        draw_list.AddConvexPolyFilled(points.data(),
                                      static_cast<int>(points.size()), color);
    } else {
        const auto p = layout.top_left(row, col);
        draw_list.AddRectFilled(
          ImVec2(p.x, p.y), ImVec2(p.x + layout.size.x, p.y + layout.size.y),
          color);
    }
}

static auto make_grid_layout(const grid_component_editor_data& ed,
                             const grid_component&             grid,
                             const ImVec2 origin) noexcept -> grid_layout
{
    return grid_layout{
        .origin  = { origin.x, origin.y },
        .size    = { ed.size.x * ed.zoom[0], ed.size.y * ed.zoom[1] },
        .gap     = { ed.distance.x * ed.zoom[0], ed.distance.y * ed.zoom[1] },
        .rows    = grid.row(),
        .cols    = grid.column(),
        .hexagon = grid.neighbors == grid_component::neighborhood::six,
    };
}

static bool show_grid(const component_access&     ids,
                      application&                app,
                      component&                  compo,
                      grid_component_editor_data& ed,
                      grid_component&             data) noexcept
{
    auto u = 0;

    if (ImGui::InputFloat2("Zoom", ed.zoom)) {
        ed.zoom[0] = ImClamp(ed.zoom[0], 0.1f, 10.f);
        ed.zoom[1] = ImClamp(ed.zoom[1], 0.1f, 10.f);
    }

    const auto outer_border = to_ImU32(
      app.config.vars.colors[style_color::outer_border]);
    const auto inner_border = to_ImU32(
      app.config.vars.colors[style_color::inner_border]);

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

    draw_list->AddRect(canvas_p0, canvas_p1, outer_border);

    ImGui::InvisibleButton("Canvas",
                           canvas_sz,
                           ImGuiButtonFlags_MouseButtonLeft |
                             ImGuiButtonFlags_MouseButtonMiddle |
                             ImGuiButtonFlags_MouseButtonRight);
    // The wheel zooms the canvas: the parent windows must not scroll.
    (void)ImGui::SetItemKeyOwner(ImGuiKey_MouseWheelY);

    const bool is_hovered = ImGui::IsItemHovered();
    const bool is_active  = ImGui::IsItemActive();

    const ImVec2 origin(canvas_p0.x + ed.scrolling.x,
                        canvas_p0.y + ed.scrolling.y);
    const ImVec2 mouse_pos_in_canvas(io.MousePos.x - origin.x,
                                     io.MousePos.y - origin.y);

    const float mouse_threshold_for_pan = -1.f;
    if (is_active && ImGui::IsMouseDragging(ImGuiMouseButton_Middle,
                                            mouse_threshold_for_pan)) {
        ed.scrolling.x += io.MouseDelta.x;
        ed.scrolling.y += io.MouseDelta.y;
    }

    if (is_hovered and io.MouseWheel != 0.f) {
        ed.zoom[0] = ed.zoom[0] + (io.MouseWheel * ed.zoom[0] * 0.1f);
        ed.zoom[1] = ed.zoom[1] + (io.MouseWheel * ed.zoom[1] * 0.1f);
        ed.zoom[0] = ImClamp(ed.zoom[0], 0.1f, 10.f);
        ed.zoom[1] = ImClamp(ed.zoom[1], 0.1f, 10.f);
    }

    draw_list->PushClipRect(canvas_p0, canvas_p1, true);
    const float GRID_STEP = 64.0f;

    for (float x = fmodf(ed.scrolling.x, GRID_STEP); x < canvas_sz.x;
         x += GRID_STEP)
        draw_list->AddLine(ImVec2(canvas_p0.x + x, canvas_p0.y),
                           ImVec2(canvas_p0.x + x, canvas_p1.y),
                           inner_border);

    for (float y = fmodf(ed.scrolling.y, GRID_STEP); y < canvas_sz.y;
         y += GRID_STEP)
        draw_list->AddLine(ImVec2(canvas_p0.x, canvas_p0.y + y),
                           ImVec2(canvas_p1.x, canvas_p0.y + y),
                           inner_border);

    const auto layout = make_grid_layout(ed, data, origin);
    const auto mouse  = layout.cell_at({ io.MousePos.x, io.MousePos.y });

    if (mouse and is_hovered and
        ImGui::IsMouseReleased(ImGuiMouseButton_Left)) {
        data.children()[data.pos(mouse->row, mouse->col)] = ed.selected_id;
        ++u;
    }

    for (int row = 0; row < data.row(); ++row)
        for (int col = 0; col < data.column(); ++col)
            draw_grid_cell(
              *draw_list, layout, row, col,
              get_component_u32color(app, data.children()[data.pos(row, col)]));

    draw_list->PopClipRect();

    if (ImGui::BeginPopupContextItem("##GridComponentEditConnection")) {
        if (ImGui::IsWindowAppearing()) {
            const auto click = ImGui::GetMousePosOnOpeningCurrentPopup();
            const auto c     = layout.cell_at({ click.x, click.y });

            ed.hovered_component = undefined<component_id>();
            if (c) {
                ed.cell_row          = c->row;
                ed.cell_col          = c->col;
                ed.hovered_component = data
                                         .children()[data.pos(c->row, c->col)];
            }
        }

        if (const auto* hovered = ids.exists(ed.hovered_component)
                                    ? &ids.components[ed.hovered_component]
                                    : nullptr) {
            small_string<32> ss;
            format(ss, "Edit cell {},{}", ed.cell_row, ed.cell_col);

            if (ImGui::BeginMenu(ss.c_str())) {
                if (ImGui::BeginMenu("Connect to grid input port")) {
                    compo.x.for_each<port_str>(
                      [&](const auto s_id, const auto& s_name) noexcept {
                          ImGui::PushID(ordinal(s_id));

                          hovered->x.for_each<port_str>(
                            [&](auto id, auto& name) noexcept {
                                ImGui::PushID(ordinal(id));
                                small_string<128> str;

                                format(str,
                                       "Connect X port {} grid input port {}",
                                       s_name.sv(),
                                       name.sv());

                                if (ImGui::MenuItem(str.c_str())) {
                                    auto ret = data.connect_input(
                                      s_id, ed.cell_row, ed.cell_col, id);
                                    if (!ret) {
                                        log(log_level::error, [](auto& m) {
                                            m = "Fail to connect input ";
                                        });
                                    }
                                    ++u;
                                }
                                ImGui::PopID();
                            });

                          ImGui::PopID();
                      });
                    ImGui::EndMenu();
                }

                if (ImGui::BeginMenu("Connect from grid output port")) {
                    hovered->y.for_each<port_str>(
                      [&](const auto s_id, const auto& s_name) noexcept {
                          ImGui::PushID(ordinal(s_id));

                          compo.y.for_each<port_str>(
                            [&](const auto id, const auto& name) noexcept {
                                ImGui::PushID(ordinal(id));
                                small_string<128> str;

                                format(str,
                                       "{} to grid port {}",
                                       s_name.sv(),
                                       name.sv());

                                if (ImGui::MenuItem(str.c_str())) {
                                    auto ret = data.connect_output(
                                      id, ed.cell_row, ed.cell_col, s_id);
                                    if (!ret) {
                                        log(log_level::error, [](auto& m) {
                                            m = "Fail to connect output ";
                                        });
                                    }
                                    ++u;
                                }
                                ImGui::PopID();
                            });

                          ImGui::PopID();
                      });

                    ImGui::EndMenu();
                }

                ImGui::EndMenu();
            }
        }
        ImGui::EndPopup();
    } else {
        ed.hovered_component = undefined<component_id>();
    }

    return u > 0;
}

grid_component_editor_data::grid_component_editor_data(
  const component_id      id_,
  const grid_component_id grid_id_) noexcept
  : grid_id(grid_id_)
  , m_id(id_)
{}

bool grid_component_editor_data::show(component_editor&       ed,
                                      const component_access& ids,
                                      component&              compo) noexcept
{
    auto& app = container_of(&ed, &application::component_ed);
    auto  u   = 0;

    read(app, compo);
    if (ImGui::BeginChild("##grid-ed",
                          ImVec2(0, 0),
                          ImGuiChildFlags_None,
                          ImGuiWindowFlags_MenuBar)) {
        if (ImGui::BeginMenuBar()) {
            if (ImGui::BeginMenu("Model")) {
                u += show_row_column_widgets(*this);
                if (ImGui::Button("generate")) {
                    m_grid.resize(rows, columns, undefined<component_id>());
                    ++u;
                    ImGui::CloseCurrentPopup();
                }
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("Options")) {
                u += show_grid_component_options(m_grid);
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("Edit")) {
                u += show_grid_editor_options(app, *this, m_grid);
                ImGui::EndMenu();
            }

            ImGui::EndMenuBar();
        }

        u += show_grid(ids, app, compo, *this, m_grid);
    }

    ImGui::EndChild();

    if (u > 0) {
        write(app, compo);
        return true;
    }

    return false;
}

static bool display_input_output_connections(const component_access& ids,
                                             component&              compo,
                                             grid_component& grid) noexcept
{
    auto u = 0;

    if (not grid.input_connections.empty()) {
        if (ImGui::CollapsingHeader("Input connections",
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::BeginTable("In", 4)) {
                ImGui::TableSetupColumn("Grid port");
                ImGui::TableSetupColumn("Cell");
                ImGui::TableSetupColumn("Cell port");
                ImGui::TableSetupColumn("Action");
                ImGui::TableHeadersRow();

                auto to_del = undefined<input_connection_id>();

                for (const auto& con : grid.input_connections) {
                    const auto con_id = grid.input_connections.get_id(con);
                    std::optional<std::string_view> grid_port;
                    std::optional<std::string_view> child_port;

                    if (compo.x.exists(con.x))
                        grid_port =
                          compo.x.get<port_str>()[get_index(con.x)].sv();

                    auto id = grid.children()[grid.pos(con.row, con.col)];
                    if (not ids.exists(id))
                        break;

                    auto& c = ids.components[id];
                    if (c.x.exists(con.id)) {
                        child_port =
                          c.x.template get<port_str>()[get_index(con.id)].sv();
                    }

                    if (not(grid_port.has_value() and child_port.has_value())) {
                        to_del = con_id;
                    } else {
                        ImGui::PushID(ordinal(con_id));
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextFormat("{}", grid_port.value());

                        ImGui::TableNextColumn();
                        ImGui::TextFormat("({},{})", con.row, con.col);

                        ImGui::TableNextColumn();
                        ImGui::TextFormat("{}", child_port.value());

                        ImGui::TableNextColumn();
                        if (ImGui::Button("del"))
                            to_del = grid.input_connections.get_id(con);
                        ImGui::PopID();
                    }
                }

                if (is_defined(to_del)) {
                    ++u;
                    grid.input_connections.free(to_del);
                }

                ImGui::EndTable();
            }
        }
    }

    if (not grid.output_connections.empty()) {
        if (ImGui::CollapsingHeader("Output connections",
                                    ImGuiTreeNodeFlags_DefaultOpen)) {
            if (ImGui::BeginTable("Out", 4)) {
                ImGui::TableSetupColumn("Grid port");
                ImGui::TableSetupColumn("Cell");
                ImGui::TableSetupColumn("Cell port");
                ImGui::TableSetupColumn("Action");
                ImGui::TableHeadersRow();

                auto to_del = undefined<output_connection_id>();

                for (const auto& con : grid.output_connections) {
                    const auto con_id = grid.output_connections.get_id(con);
                    std::optional<std::string_view> grid_port;
                    std::optional<std::string_view> child_port;

                    if (compo.y.exists(con.y))
                        grid_port =
                          compo.y.get<port_str>()[get_index(con.y)].sv();

                    auto id = grid.children()[grid.pos(con.row, con.col)];
                    if (not ids.exists(id))
                        break;

                    auto& c = ids.components[id];
                    if (c.y.exists(con.id)) {
                        child_port =
                          c.y.template get<port_str>()[get_index(con.id)].sv();
                    }

                    if (not(grid_port.has_value() and child_port.has_value())) {
                        to_del = con_id;
                    } else {
                        ImGui::PushID(ordinal(con_id));
                        ImGui::TableNextRow();
                        ImGui::TableNextColumn();
                        ImGui::TextFormat("{}", grid_port.value());

                        ImGui::TableNextColumn();
                        ImGui::TextFormat("({},{})", con.row, con.col);

                        ImGui::TableNextColumn();
                        ImGui::TextFormat("{}", child_port.value());

                        ImGui::TableNextColumn();
                        if (ImGui::Button("del"))
                            to_del = grid.output_connections.get_id(con);
                        ImGui::PopID();
                    }
                }

                if (is_defined(to_del)) {
                    grid.output_connections.free(to_del);
                    ++u;
                }

                ImGui::EndTable();
            }
        }
    }

    return u > 0;
}

bool grid_component_editor_data::show_selected_nodes(
  component_editor&       ed,
  const component_access& ids,
  component&              compo) noexcept
{
    auto& app = container_of(&ed, &application::component_ed);

    read(app, compo);
    if (display_input_output_connections(ids, compo, m_grid)) {
        write(app, compo);
        return true;
    }

    return false;
}

void grid_component_editor_data::read(application& app,
                                      component&   compo) noexcept
{
    app.mod.read([&](const auto&, const auto& ids) noexcept {
        const auto version = app.mod.version();

        if (m_version == version or not ids.exists(m_id))
            return;

        debug::ensure(compo.type == component_type::grid);

        if (auto* g = ids.grid_components.try_to_get(compo.id.grid_id)) {
            m_grid    = *g;
            m_version = version;
        }
    });
}

void grid_component_editor_data::write(application& app,
                                       component&   compo) noexcept
{
    auto c_ptr = std::make_unique<component>(compo);
    auto g_ptr = std::make_unique<grid_component>(m_grid);

    // The editor keeps its copy until the write is applied: the reads skip the
    // modeling until its version changes, and the first change applies this
    // write (the main thread applies all the posted writes at once).
    m_version = app.mod.version();

    app.post_modeling_write([c = std::move(c_ptr), g = std::move(g_ptr),
                             id = m_id](auto&, auto& ids) {
        if (not ids.exists(id))
            return;

        const auto type    = c->type;
        ids.components[id] = std::move(*c);

        if (type == component_type::grid) {
            const auto grid_id = ids.components[id].id.grid_id;

            if (auto* grid = ids.grid_components.try_to_get(grid_id))
                *grid = std::move(*g);
        }
    });
}

} // namespace irt
