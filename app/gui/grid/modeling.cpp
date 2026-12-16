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
#include <memory>
#include <span>

namespace irt {

static const char* grid_wrap_names[] = {
    "none",
    "vertical (top and bottom rows joined)",
    "horizontal (left and right columns joined)",
    "torus (both)",
};

static const char* grid_port_names[] = {
    "single (out, in)",
    "cardinal (N, S, W, E, NW, ...)",
    "offset (45, 65, 54, 56, 44, ...)",
};

static const char* grid_neighborhood_names[] = {
    "four (N, S, W, E)",
    "eight (with the diagonals)",
    "six (hexagons)",
};

/// A combo of the names of an enumeration whose disabled values are grayed.
template<typename Enum, std::size_t N, typename IsEnabled>
static bool combo_enum(const char* label,
                       Enum&       value,
                       const char* const (&names)[N],
                       IsEnabled&& is_enabled) noexcept
{
    auto changed = false;

    if (ImGui::BeginCombo(label, names[ordinal(value)])) {
        for (std::size_t i = 0; i < N; ++i) {
            const auto e        = enum_cast<Enum>(i);
            const auto selected = e == value;
            const auto flags    = is_enabled(e) ? ImGuiSelectableFlags_None
                                                : ImGuiSelectableFlags_Disabled;

            if (ImGui::Selectable(names[i], selected, flags) and not selected) {
                value   = e;
                changed = true;
            }

            if (selected)
                ImGui::SetItemDefaultFocus();
        }

        ImGui::EndCombo();
    }

    return changed;
}

static small_string<64> join_ports(
  const std::span<const std::string_view> ports) noexcept
{
    small_string<64> ret;

    for (const auto port : ports) {
        if (not ret.empty())
            ret.append(" ");
        ret.append(port);
    }

    return ret;
}

/// The neighbor port of a cell port: `N` for `N` and `N_1`, as the grid
/// connects the ports with the same suffix.
static std::string_view port_base(const std::string_view port) noexcept
{
    const auto pos = port.find_last_of('_');

    return pos != std::string_view::npos and pos + 1 < port.size()
             ? port.substr(0, pos)
             : port;
}

static bool show_grid_menu(grid_component_editor_data& ed,
                           grid_component&             grid) noexcept
{
    ImGui::InputInt("Rows", &ed.rows);
    ImGui::InputInt("Columns", &ed.columns);

    ed.rows    = std::clamp(ed.rows, grid_component::slimit::lower_bound(),
                            grid_component::slimit::upper_bound());
    ed.columns = std::clamp(ed.columns, grid_component::slimit::lower_bound(),
                            grid_component::slimit::upper_bound());

    const auto same = ed.rows == grid.row() and ed.columns == grid.column();

    ImGui::BeginDisabled(same);
    const auto resize = ImGui::Button("Resize");
    ImGui::EndDisabled();

    ImGui::SameLine();
    HelpMarker("The cells inside both sizes are kept, the new cells get the "
               "paint component. The input and output connections of the "
               "removed cells are deleted.");

    if (resize)
        grid.reshape(ed.rows, ed.columns, ed.selected_id);

    return resize;
}

static bool show_connections_menu(grid_component& grid) noexcept
{
    using grid_t = grid_component;

    auto       u   = 0;
    const auto hex = grid.neighbors == grid_t::neighborhood::six;

    if (combo_enum("Neighbors", grid.neighbors, grid_neighborhood_names,
                   [](auto) { return true; })) {
        // A hexagonal grid has no offset ports: the cardinal ones replace
        // them.
        if (grid.neighbors == grid_t::neighborhood::six) {
            if (grid.out_ports == grid_t::port_names::offset)
                grid.out_ports = grid_t::port_names::cardinal;
            if (grid.in_ports == grid_t::port_names::offset)
                grid.in_ports = grid_t::port_names::cardinal;
        }

        ++u;
    }

    const auto port_enabled = [&](const grid_t::port_names p) {
        return not hex or p != grid_t::port_names::offset;
    };

    u += combo_enum("Output ports", grid.out_ports, grid_port_names,
                    port_enabled);
    u += combo_enum("Input ports", grid.in_ports, grid_port_names,
                    port_enabled);

    const auto odd_rows = grid.row() % 2 != 0;
    u += combo_enum("Wrap", grid.wrapping, grid_wrap_names, [&](auto w) {
        return not(hex and odd_rows and
                   any_equal(w, grid_t::wrap::vertical, grid_t::wrap::torus));
    });

    if (hex and odd_rows)
        ImGui::TextDisabled("A vertical wrap of hexagons needs an even number "
                            "of rows.");

    if (not grid.is_layout_valid())
        ImGui::TextColored(ImVec4(1.f, 0.4f, 0.4f, 1.f),
                           "This hexagonal grid cannot be built: choose other "
                           "ports or wrap.");

    ImGui::SeparatorText("Ports of each cell");
    const auto outs = grid.neighbor_output_ports();
    const auto ins  = grid.neighbor_input_ports();
    ImGui::TextFormat("Outputs: {}", join_ports(outs).sv());
    ImGui::TextFormat("Inputs:  {}", join_ports(ins).sv());
    ImGui::TextDisabled("A suffix joins the same suffix: N_1 to S_1.");

    return u > 0;
}

/// The ports to add to the components of the cells, applied by the modeling
/// write: the lambda of the write is too small to hold them.
struct neighbor_ports_to_add {
    small_vector<component_id, 16>    components;
    small_vector<std::string_view, 8> outputs;
    small_vector<std::string_view, 8> inputs;
};

static bool can_have_ports(const component& c) noexcept
{
    return any_equal(c.type, component_type::generic, component_type::grid,
                     component_type::graph);
}

static bool has_port(const auto& ports, const std::string_view name) noexcept
{
    auto found = false;
    ports.template for_each<port_str>([&](auto, const auto& str) noexcept {
        found = found or port_base(str.sv()) == name;
    });
    return found;
}

static bool show_cells_menu(application&                      app,
                            const grid_component_editor_data& ed,
                            const component_access&           ids,
                            grid_component&                   grid) noexcept
{
    auto u = 0;

    if (auto r = app.component_sel.combobox(
          "Fill all cells with", undefined<component_id>(),
          component_selector::options{}.inside(ed.id()));
        r) {
        grid.fill(r.id);
        ++u;
    }

    ImGui::SeparatorText("Neighbor ports");

    const auto outs = grid.neighbor_output_ports();
    const auto ins  = grid.neighbor_input_ports();

    small_vector<component_id, 16> components;

    for (const auto id : grid.children()) {
        if (not ids.exists(id) or
            std::ranges::find(components, id) != components.end())
            continue;

        if (components.full()) {
            ImGui::TextDisabled("More components are not listed.");
            break;
        }

        components.emplace_back(id);

        const auto&      c = ids.components[id];
        small_string<64> missing;
        for (const auto o : outs) {
            if (not has_port(c.y, o)) {
                missing.append(" ");
                missing.append(o);
            }
        }
        for (const auto i : ins) {
            if (not has_port(c.x, i)) {
                missing.append(" ");
                missing.append(i);
            }
        }

        if (missing.empty())
            ImGui::TextFormat("{}: complete", c.name.sv());
        else if (can_have_ports(c))
            ImGui::TextFormat("{}: misses{}", c.name.sv(), missing.sv());
        else
            ImGui::TextDisabled("%s: misses%s (its ports are fixed)",
                                c.name.c_str(), missing.c_str());
    }

    if (components.empty()) {
        ImGui::TextDisabled("Paint some cells first.");
    } else if (ImGui::Button("Add the missing ports")) {
        auto to_add        = std::make_unique<neighbor_ports_to_add>();
        to_add->components = components;
        to_add->outputs.assign(outs.begin(), outs.end());
        to_add->inputs.assign(ins.begin(), ins.end());

        app.post_modeling_write(
          [p = std::move(to_add)](auto&, auto& ids) noexcept {
              for (const auto id : p->components) {
                  if (not ids.exists(id) or
                      not can_have_ports(ids.components[id]))
                      continue;

                  auto& c = ids.components[id];
                  for (const auto o : p->outputs)
                      if (not has_port(c.y, o)) {
                          c.get_or_add_y(o);
                          c.file_status = component_file_status::modified;
                      }
                  for (const auto i : p->inputs)
                      if (not has_port(c.x, i)) {
                          c.get_or_add_x(i);
                          c.file_status = component_file_status::modified;
                      }
              }
          });
    }

    ImGui::SameLine();
    HelpMarker("Adds to the components of the cells the input and output "
               "ports their neighbors use, as shown in the Connections menu.");

    return u > 0;
}

static void show_toolbar(application&                app,
                         grid_component_editor_data& ed) noexcept
{
    ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.f);
    if (auto r = app.component_sel.combobox(
          "Paint", ed.selected_id,
          component_selector::options{}.inside(ed.id()));
        r)
        ed.selected_id = r.id;

    ImGui::SameLine();
    HelpMarker("Left button: paints the cells with this component, also by "
               "dragging. Right click on a cell: connects it to the ports of "
               "the grid.");

    ImGui::SameLine();
    HelpMarker(canvas_navigation_help);
}

void update_grid_view(grid_view&               view,
                      const ImVec2             canvas_p0,
                      const ImVec2             canvas_size,
                      const grid_layout::point extent,
                      const bool               is_hovered,
                      const bool               is_active,
                      const bool               background_hovered) noexcept
{
    const auto& io = ImGui::GetIO();

    if (is_active and ImGui::IsMouseDragging(ImGuiMouseButton_Middle, -1.f)) {
        view.scrolling.x += io.MouseDelta.x;
        view.scrolling.y += io.MouseDelta.y;
    }

    if (is_hovered and io.MouseWheel != 0.f)
        view.zoom_around(
          io.MouseWheel,
          { io.MousePos.x - canvas_p0.x, io.MousePos.y - canvas_p0.y },
          io.KeyCtrl);

    if ((is_hovered and is_fit_key_pressed()) or
        (background_hovered and
         ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)))
        view.fit_requested = true;

    if (view.fit_requested)
        view.fit({ canvas_size.x, canvas_size.y }, extent);
}

void draw_grid_background(ImDrawList&      draw_list,
                          const grid_view& view,
                          const ImVec2     canvas_p0,
                          const ImVec2     canvas_p1,
                          const ImU32      color) noexcept
{
    const float step = 64.f * view.zoom;

    for (float x = std::fmod(view.scrolling.x, step);
         x < canvas_p1.x - canvas_p0.x; x += step)
        draw_list.AddLine(ImVec2(canvas_p0.x + x, canvas_p0.y),
                          ImVec2(canvas_p0.x + x, canvas_p1.y), color);

    for (float y = std::fmod(view.scrolling.y, step);
         y < canvas_p1.y - canvas_p0.y; y += step)
        draw_list.AddLine(ImVec2(canvas_p0.x, canvas_p0.y + y),
                          ImVec2(canvas_p1.x, canvas_p0.y + y), color);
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
                             const ImVec2                      origin,
                             const float zoom) noexcept -> grid_layout
{
    return grid_layout{
        .origin  = { origin.x, origin.y },
        .size    = { ed.size.x * zoom, ed.size.y * zoom },
        .gap     = { ed.distance.x * zoom, ed.distance.y * zoom },
        .rows    = grid.row(),
        .cols    = grid.column(),
        .hexagon = grid.neighbors == grid_component::neighborhood::six,
    };
}

static small_string<32> cell_name(const component_access& ids,
                                  const component_id      id) noexcept
{
    return ids.exists(id) ? small_string<32>(ids.components[id].name.sv())
                          : small_string<32>("empty");
}

static void log_connection_error(const char* what) noexcept
{
    log(log_level::error,
        [&](auto& m) { format(m, "Grid: the {} connections are full", what); });
}

/// The context menu of a cell: the connections between the ports of the grid
/// and the ports of the cell.
static bool show_cell_menu(const component&            compo,
                           const component&            cell,
                           grid_component_editor_data& ed,
                           grid_component&             grid) noexcept
{
    auto u = 0;

    if (ImGui::BeginMenu("Grid input to this cell")) {
        if (compo.x.empty())
            ImGui::TextDisabled("Add an input port to the grid first.");

        compo.x.for_each<port_str>([&](const auto gid, const auto& gname) {
            cell.x.for_each<port_str>([&](const auto cid, const auto& cname) {
                small_string<128> str;
                format(str, "grid {} -> cell {}", gname.sv(), cname.sv());

                ImGui::PushID(
                  static_cast<int>(ordinal(gid) * 4099u + ordinal(cid)));
                if (ImGui::MenuItem(str.c_str())) {
                    if (grid.connect_input(gid, ed.cell_row, ed.cell_col, cid))
                        ++u;
                    else
                        log_connection_error("input");
                }
                ImGui::PopID();
            });
        });

        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("This cell to a grid output")) {
        if (compo.y.empty())
            ImGui::TextDisabled("Add an output port to the grid first.");

        cell.y.for_each<port_str>([&](const auto cid, const auto& cname) {
            compo.y.for_each<port_str>([&](const auto gid, const auto& gname) {
                small_string<128> str;
                format(str, "cell {} -> grid {}", cname.sv(), gname.sv());

                ImGui::PushID(
                  static_cast<int>(ordinal(gid) * 4099u + ordinal(cid)));
                if (ImGui::MenuItem(str.c_str())) {
                    if (grid.connect_output(gid, ed.cell_row, ed.cell_col, cid))
                        ++u;
                    else
                        log_connection_error("output");
                }
                ImGui::PopID();
            });
        });

        ImGui::EndMenu();
    }

    return u > 0;
}

static bool show_grid(const component_access&     ids,
                      application&                app,
                      component&                  compo,
                      grid_component_editor_data& ed,
                      grid_component&             data) noexcept
{
    auto u = 0;

    show_toolbar(app, ed);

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

    {
        const auto before = make_grid_layout(
          ed, data,
          ImVec2(canvas_p0.x + ed.view.scrolling.x,
                 canvas_p0.y + ed.view.scrolling.y),
          ed.view.zoom);
        const auto on_cell = before.cell_at({ io.MousePos.x, io.MousePos.y });

        update_grid_view(ed.view, canvas_p0, canvas_sz,
                         make_grid_layout(ed, data, ImVec2(), 1.f).extent(),
                         is_hovered, is_active,
                         is_hovered and not on_cell.has_value());
    }

    const ImVec2 origin(canvas_p0.x + ed.view.scrolling.x,
                        canvas_p0.y + ed.view.scrolling.y);

    draw_list->PushClipRect(canvas_p0, canvas_p1, true);
    draw_grid_background(*draw_list, ed.view, canvas_p0, canvas_p1,
                         inner_border);

    const auto layout = make_grid_layout(ed, data, origin, ed.view.zoom);
    const auto mouse  = layout.cell_at({ io.MousePos.x, io.MousePos.y });

    // A drag paints every cell it crosses. The modeling receives the cells at
    // the release: one write for the whole stroke.
    if (mouse and is_active and ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        const auto pos = data.pos(mouse->row, mouse->col);
        if (data.children()[pos] != ed.selected_id) {
            data.set_child(pos, ed.selected_id);
            ed.painted = true;
        }
    }

    if (ed.painted and not ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
        ed.painted = false;
        ++u;
    }

    for (int row = 0; row < data.row(); ++row)
        for (int col = 0; col < data.column(); ++col)
            draw_grid_cell(
              *draw_list, layout, row, col,
              get_component_u32color(app, data.children()[data.pos(row, col)]));

    if (mouse and is_hovered and
        not ImGui::IsMouseDown(ImGuiMouseButton_Left) and
        not ImGui::IsPopupOpen("##GridCell")) {
        const auto id = data.children()[data.pos(mouse->row, mouse->col)];
        ImGui::SetTooltip("%d,%d: %s", mouse->row, mouse->col,
                          cell_name(ids, id).c_str());
    }

    draw_list->PopClipRect();

    if (ImGui::BeginPopupContextItem("##GridCell")) {
        if (ImGui::IsWindowAppearing()) {
            const auto click = ImGui::GetMousePosOnOpeningCurrentPopup();
            const auto c     = layout.cell_at({ click.x, click.y });

            ed.hovered_component = undefined<component_id>();
            ed.cell_row          = -1;
            if (c) {
                ed.cell_row          = c->row;
                ed.cell_col          = c->col;
                ed.hovered_component = data
                                         .children()[data.pos(c->row, c->col)];
            }
        }

        if (ed.cell_row < 0) {
            if (ImGui::MenuItem("Fit", "F"))
                ed.view.fit_requested = true;
        } else {
            ImGui::TextDisabled("Cell %d,%d: %s", ed.cell_row, ed.cell_col,
                                cell_name(ids, ed.hovered_component).c_str());
            ImGui::Separator();

            if (ids.exists(ed.hovered_component))
                u += show_cell_menu(compo, ids.components[ed.hovered_component],
                                    ed, data);
            else
                ImGui::TextDisabled("Paint the cell to connect it.");
        }

        ImGui::EndPopup();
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
            if (ImGui::BeginMenu("Grid")) {
                u += show_grid_menu(*this, m_grid);
                ImGui::EndMenu();
            } else {
                rows    = m_grid.row();
                columns = m_grid.column();
            }

            if (ImGui::BeginMenu("Connections")) {
                u += show_connections_menu(m_grid);
                ImGui::EndMenu();
            }

            if (ImGui::BeginMenu("Cells")) {
                u += show_cells_menu(app, *this, ids, m_grid);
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
                        if (ImGui::Button("Delete"))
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
                        if (ImGui::Button("Delete"))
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

        if (const auto bad = find_recursive_use(ids, id, g->uses());
            is_defined(bad)) {
            log_recursive_use(ids, id, bad);
            return;
        }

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
