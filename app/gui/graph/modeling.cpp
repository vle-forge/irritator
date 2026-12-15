// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "application.hpp"
#include "internal.hpp"

#include <irritator/core.hpp>
#include <irritator/dot-parser.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#define IMGUI_DEFINE_MATH_OPERATORS
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>

namespace irt {

void show_project_params_menu(graph_component& graph) noexcept
{
    static const char* names[] = { "in-out", "name", "name+suffix" };

    int type = ordinal(graph.type);
    if (ImGui::Combo("connection type", &type, names, length(names))) {
        graph.type = enum_cast<graph_component::connection_type>(type);
    }

    ImGui::SameLine();
    HelpMarker(
      "- in-out: only connect output port `out' to input port `in'.\n"
      "- name: only connect output port to input port with the same name.\n"
      "- name+suffix: connect output port to input port with the same "
      "prefix. The suffix, an integer, is used to allow connection of "
      "output port from varius models to input ports with suffix (ie. two "
      "models m1 and m2 with output port M connect to input port M_0 and "
      "M_1 of a thrid model.");
}

/// The view of a graph component for the @c node_editor: the vertices are
/// compact nodes sized by their area, the edges link their centers.
struct graph_component_editor_data::view {
    application&                  app;
    graph_component_editor_data&  ed;
    graph&                        data;
    mutable component_color_cache colors;

    graph_node_id id(const u32 node) const noexcept { return ed.m_nodes[node]; }

    u32 node_count() const noexcept
    {
        return static_cast<u32>(ed.m_nodes.size());
    }

    ImVec2& position(const u32 node) noexcept
    {
        const auto idx = get_index(id(node));

        if (ed.m_position_ids[idx] != id(node)) {
            const auto& p    = data.node_positions[idx];
            const auto  half = data.node_areas[idx] / 2.f;
            const auto  r = ed.m_proj.compute(p[0] + half, p[1] + half, p[2]);

            ed.m_position_ids[idx] = id(node);
            ed.m_positions[idx]    = ImVec2(r[0] - half, r[1] - half);
        }

        return ed.m_positions[idx];
    }

    std::optional<float> compact_size(const u32 node) const noexcept
    {
        return std::max(data.node_areas[get_index(id(node))], 1e-3f);
    }

    u32 link_count() const noexcept
    {
        return static_cast<u32>(ed.m_edges.size());
    }

    bool directed() const noexcept
    {
        return data.flags[graph::option_flags::directed];
    }

    ImU32 title_color(const u32 node, const bool /*selected*/) const noexcept
    {
        return colors.get(app, data.node_components[get_index(id(node))]);
    }

    std::string_view title(const u32 node) const noexcept
    {
        return data.node_names[get_index(id(node))];
    }

    u32 input_count(const u32 /*node*/) const noexcept { return 0; }
    u32 output_count(const u32 /*node*/) const noexcept { return 0; }

    std::string_view input_name(const u32 /*node*/,
                                const u32 /*port*/) const noexcept
    {
        return {};
    }

    std::string_view output_name(const u32 /*node*/,
                                 const u32 /*port*/) const noexcept
    {
        return {};
    }

    void content(const u32 /*node*/) const noexcept {}

    template<typename Fn>
    void for_each_link(Fn&& fn) const noexcept
    {
        for (const auto e : ed.m_edges) {
            const auto& nodes = data.edges_nodes[get_index(e)];
            fn(ed.m_node_indices[get_index(nodes[0].first)], 0u,
               ed.m_node_indices[get_index(nodes[1].first)], 0u);
        }
    }
};

/// The center of the bounding box of the vertices: the rotation keeps the
/// graph in place in the canvas.
static projection_3d::vec3 rotation_center(const graph& g) noexcept
{
    constexpr auto inf = std::numeric_limits<float>::infinity();
    std::array     min{ inf, inf, inf };
    std::array     max{ -inf, -inf, -inf };

    for (const auto id : g.nodes) {
        const auto  i    = get_index(id);
        const auto& p    = g.node_positions[i];
        const auto  half = g.node_areas[i] / 2.f;

        for (int axis = 0; axis < 3; ++axis) {
            const auto c = axis < 2 ? p[axis] + half : p[axis];
            min[axis]    = std::min(min[axis], c);
            max[axis]    = std::max(max[axis], c);
        }
    }

    if (g.nodes.empty())
        return { 0.f, 0.f, 0.f };

    return { (min[0] + max[0]) / 2.f, (min[1] + max[1]) / 2.f,
             (min[2] + max[2]) / 2.f };
}

void graph_component_editor_data::build_graph(const graph& data) noexcept
{
    constexpr auto none = std::numeric_limits<u32>::max();

    vector<graph_node_id> nodes;
    nodes.reserve(data.nodes.size());
    for (const auto id : data.nodes)
        nodes.push_back(id);

    if (not std::ranges::equal(nodes, m_nodes)) {
        m_nodes = std::move(nodes);
        m_editor.reset();

        m_node_indices.clear();
        m_node_indices.resize(data.nodes.capacity(), none);
        for (u32 i = 0, e = static_cast<u32>(m_nodes.size()); i != e; ++i)
            m_node_indices[get_index(m_nodes[i])] = i;
    }

    if (std::cmp_less(m_positions.size(), data.nodes.capacity())) {
        m_positions.resize(data.nodes.capacity(), ImVec2());
        m_position_ids.resize(data.nodes.capacity(),
                              undefined<graph_node_id>());
    }

    const auto old_size = m_edges.size();
    m_edges.clear();
    for (const auto id : data.edges) {
        const auto& ends = data.edges_nodes[get_index(id)];

        if (data.nodes.exists(ends[0].first) and
            data.nodes.exists(ends[1].first))
            m_edges.push_back(id);
    }

    if (m_edges.size() != old_size)
        m_editor.clear_selection();

    m_editor.positions_changed();
}

bool graph_component_editor_data::show_graph(application& app,
                                             component& /*compo*/,
                                             graph& data) noexcept
{
    auto update = 0;

    if (std::exchange(m_graph_changed, false))
        build_graph(data);

    auto       v  = view{ .app = app, .ed = *this, .data = data, .colors = {} };
    const auto ev = m_editor.show("graph-editor", v);

    selected_nodes.clear();
    for (const auto i : m_editor.selected_nodes())
        selected_nodes.emplace_back(m_nodes[i]);

    selected_edges.clear();
    for (const auto i : m_editor.selected_links())
        selected_edges.emplace_back(m_edges[i]);

    // A right drag on the background rotates the graph and a right click
    // without drag opens the menu.
    if (m_editor.is_background_hovered() and
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        m_rotating = true;
        m_proj.update_matrices(m_proj.angles(), rotation_center(data));
        std::ranges::fill(m_position_ids, undefined<graph_node_id>());
    }

    if (m_rotating) {
        if (ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
            const auto& io     = ImGui::GetIO();
            auto        angles = m_proj.angles();
            angles[0] += io.MouseDelta.y * 0.01f;
            angles[1] += io.MouseDelta.x * 0.01f;
            m_proj.update_matrices(angles, m_proj.center());
            std::ranges::fill(m_position_ids, undefined<graph_node_id>());
            m_editor.positions_moving();
        }

        if (ImGui::IsMouseReleased(ImGuiMouseButton_Right)) {
            m_editor.positions_changed();
            // The delta is null below the drag threshold of ImGui.
            const auto delta = ImGui::GetMouseDragDelta(ImGuiMouseButton_Right);
            if (delta.x == 0.f and delta.y == 0.f)
                ImGui::OpenPopup("Canvas-Context");
            m_rotating = false;
        }
    }

    if (ImGui::BeginPopup("Canvas-Context")) {
        const auto click = m_editor.to_world(
          ImGui::GetMousePosOnOpeningCurrentPopup());

        if (ImGui::BeginMenu("Actions")) {
            if (ImGui::MenuItem("New node")) {
                if (auto id = data.alloc_node(); id.has_value()) {
                    // The new vertex lies in the plane of the screen through
                    // the center of the rotation.
                    data.node_positions[get_index(*id)] = m_proj.inverse(
                      click.x, click.y, m_proj.center()[2]);
                    ++update;
                } else {
                    log(
                      log_level::error,
                      [](auto& m, auto& id) {
                          format(m, "graph-editor: fail to add more node {}",
                                 id.error());
                      },
                      id);
                }
            }

            if (not selected_nodes.empty() and ImGui::MenuItem("Connect")) {
                const auto e = selected_nodes.size();
                for (sz i = 0; i < e; ++i) {
                    for (sz j = i + 1; j < e; ++j) {
                        if (data.exists_edge(selected_nodes[i],
                                             selected_nodes[j]))
                            continue;

                        if (const auto ret = data.alloc_edge(selected_nodes[i],
                                                             selected_nodes[j]);
                            ret.has_error()) {
                            log(log_level::error, [ret](auto& m) {
                                format(m,
                                       "graph-editor: fail to add more edge {}",
                                       ret.error());
                            });
                            break;
                        } else {
                            ++update;
                        }
                    }
                }
                m_editor.clear_selection();
            }

            if (not selected_nodes.empty() and
                ImGui::MenuItem("Delete nodes", "Del")) {
                for (auto id : selected_nodes)
                    if (data.nodes.exists(id)) {
                        data.nodes.free(id);
                        ++update;
                    }
                m_editor.clear_selection();
            }

            if (not selected_edges.empty() and
                ImGui::MenuItem("Delete edges", "Del")) {
                for (auto id : selected_edges)
                    if (data.edges.exists(id)) {
                        data.edges.free(id);
                        ++update;
                    }
                m_editor.clear_selection();
            }

            ImGui::EndMenu();
        }

        if (ImGui::MenuItem("Reset rotation")) {
            m_proj.update_matrices({ 0.f, 0.f, 0.f }, m_proj.center());
            std::ranges::fill(m_position_ids, undefined<graph_node_id>());
            m_editor.positions_changed();
            m_editor.request_fit();
        }

        if (ImGui::MenuItem("Fit", "F"))
            m_editor.request_fit();
        ImGui::MenuItem("Show minimap", "", &m_editor.show_minimap);
        ImGui::TextDisabled("Shift + drag a node: new edge");
        ImGui::TextDisabled("Right drag: rotate the graph");

        ImGui::EndPopup();
    }

    if (ev.link_created and
        not data.exists_edge(m_nodes[ev.link_created->out.node],
                             m_nodes[ev.link_created->in.node])) {
        if (const auto ret = data.alloc_edge(m_nodes[ev.link_created->out.node],
                                             m_nodes[ev.link_created->in.node]);
            ret.has_error())
            log(log_level::error, [ret](auto& m) {
                format(m, "graph-editor: fail to add more edge {}",
                       ret.error());
            });
        else
            ++update;
    }

    if (ev.delete_selection) {
        for (const auto id : selected_edges)
            if (data.edges.exists(id)) {
                data.edges.free(id);
                ++update;
            }

        for (const auto id : selected_nodes)
            if (data.nodes.exists(id)) {
                data.nodes.free(id);
                ++update;
            }

        m_editor.clear_selection();
    }

    if (ev.nodes_moved) {
        for (const auto id : m_nodes) {
            const auto idx = get_index(id);
            if (m_position_ids[idx] == id) {
                // The vertex moves in the plane of the screen: it keeps its
                // depth in the rotated view.
                auto&      p    = data.node_positions[idx];
                const auto half = data.node_areas[idx] / 2.f;
                const auto r = m_proj.compute(p[0] + half, p[1] + half, p[2]);

                // The vertices left in place keep their exact positions.
                if (r[0] - half == m_positions[idx].x and
                    r[1] - half == m_positions[idx].y)
                    continue;

                const auto q = m_proj.inverse(m_positions[idx].x + half,
                                              m_positions[idx].y + half, r[2]);
                p            = { q[0] - half, q[1] - half, q[2] };
            }
        }
        ++update;
    }

    return update > 0;
}

void graph_component_editor_data::receive_graph(
  std::unique_ptr<graph> g) noexcept
{
    generating  = false;
    m_new_graph = std::move(g);
}

static void post_new_graph(application&               app,
                           const graph_editor_data_id id,
                           std::unique_ptr<graph>     g) noexcept
{
    app.post_to_frame([&app, id, g = std::move(g)]() mutable noexcept {
        if (auto* ed = app.graphs.try_to_get(id))
            ed->receive_graph(std::move(g));
    });
}

bool graph_component_editor_data::show_scale_free_menu(
  application& app) noexcept
{
    auto u = 0;

    if (ImGui::BeginMenu("Generate scale free graph")) {
        HelpMarker("scale_free: graph typically has a very skewed degree "
                   "distribution, where few vertices have a very high "
                   "degree and a large number of vertices have a very "
                   "small degree. Many naturally evolving networks, such as "
                   "the World Wide Web, are scale-free graphs, making these "
                   "graphs a good model for certain networking.");

        if (ImGui::InputInt("size", &m_scale.nodes)) {
            m_scale.nodes = std::clamp(m_scale.nodes, 1,
                                       random_graph_nodes_max);
            ++u;
        }

        if (ImGui::InputDouble("alpha", &m_scale.alpha)) {
            m_scale.alpha = std::clamp(m_scale.alpha, 0.0, 1000.0);
            ++u;
        }

        if (ImGui::InputDouble("beta", &m_scale.beta)) {
            m_scale.beta = std::clamp(m_scale.beta, 0.0, 1000.0);
            ++u;
        }

        if (auto r = app.component_sel.combobox(
              "component", m_scale.id,
              component_selector::options{}.inside(m_id));
            r) {
            m_scale.id = r.id;
            ++u;
        }

        const auto size = ImGui::ComputeButtonSize(2);
        ImGui::BeginDisabled(generating);
        if (ImGui::Button("generate", size)) {
            clear_selected_nodes();

            if (not generating) {
                generating = true;
                app.add_gui_task([&app, id = app.graphs.get_id(*this),
                                  param = m_scale, stream = m_generated++,
                                  d = distance]() noexcept {
                    auto g   = std::make_unique<graph>();
                    auto rng = philox_64(random_graph_seed, stream);
                    auto ret = make_scale_free_graph(param, rng);

                    if (ret.has_error()) {
                        log(log_level::error, [ret](auto& m) {
                            format(m,
                                   "graph-editor: fail to generate scale "
                                   "free graph {}",
                                   ret.error());
                        });
                        g.reset();
                    } else {
                        *g = std::move(*ret);
                        assign_grid_position(*g, d.x, d.y);
                    }

                    post_new_graph(app, id, std::move(g));
                });
            }

            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Button("cancel", size)) {
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndMenu();
    }

    return u > 0;
}

bool graph_component_editor_data::show_small_world_menu(
  application& app) noexcept
{
    auto u = 0;

    if (ImGui::BeginMenu("Generate Small world graph")) {
        HelpMarker(
          "small_world: consists of a ring graph (where each vertex is "
          "connected to its k nearest neighbors).Edges in the graph are "
          "randomly rewired to different vertices with a probability p.");

        if (ImGui::InputInt("size", &m_small.nodes)) {
            ++u;
            m_small.nodes = std::clamp(m_small.nodes, 1,
                                       random_graph_nodes_max);
        }

        if (ImGui::InputDouble("probability", &m_small.probability)) {
            ++u;
            m_small.probability = std::clamp(m_small.probability, 0.0, 1.0);
        }

        if (ImGui::InputInt("k", &m_small.k, 1, 2)) {
            ++u;
            m_small.k = std::clamp(m_small.k, 1, 8);
        }

        if (auto r = app.component_sel.combobox(
              "component", m_small.id,
              component_selector::options{}.inside(m_id));
            r) {
            ++u;
            m_small.id = r.id;
        }

        const auto size = ImGui::ComputeButtonSize(2);
        ImGui::BeginDisabled(generating);
        if (ImGui::Button("generate", size)) {
            clear_selected_nodes();

            if (not generating) {
                generating = true;
                app.add_gui_task([&app, id = app.graphs.get_id(*this),
                                  param = m_small, stream = m_generated++,
                                  d = distance]() noexcept {
                    auto g   = std::make_unique<graph>();
                    auto rng = philox_64(random_graph_seed, stream);
                    auto ret = make_small_world_graph(param, rng);

                    if (ret.has_error()) {
                        log(log_level::error, [ret](auto& m) {
                            format(m,
                                   "graph-editor: fail to generate small "
                                   "world graph {}",
                                   ret.error());
                        });
                        g.reset();
                    } else {
                        *g = std::move(*ret);
                        assign_grid_position(*g, d.x, d.y);
                    }

                    post_new_graph(app, id, std::move(g));
                });
            }

            ImGui::CloseCurrentPopup();
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Button("cancel", size)) {
            ImGui::CloseCurrentPopup();
        }

        ImGui::EndMenu();
    }

    return u > 0;
}

bool graph_component_editor_data::show_dot_file_menu(application& app) noexcept
{
    auto u = 0;

    if (ImGui::BeginMenu("Read Dot graph")) {
        HelpMarker("dot: consists of a file defining the graph "
                   "according to the dot file format.");

        auto close = app.mod.read(
          [&](const auto& fs, const auto&) noexcept -> bool {
              const auto selected = file_select.combobox_ro(
                fs, file_type::dot_file,
                file_selector::flags(file_selector::flag::show_load_button,
                                     file_selector::flag::show_cancel_button));

              if (selected.save and not generating) {
                  generating = true;

                  app.add_gui_task([&app, id = app.graphs.get_id(*this),
                                    file = selected.file_id]() noexcept {
                      auto g = std::make_unique<graph>();

                      const auto read = app.mod.read(
                        [&](const auto& fs, const auto& ids) noexcept {
                            auto path = fs.get_fs_path(file);
                            if (not path)
                                return false;

                            auto dot_graph = parse_dot_file(
                              fs, ids, *path, fs.registry_of(file));
                            if (not dot_graph)
                                return false;

                            *g      = std::move(*dot_graph);
                            g->file = file;
                            return true;
                        });

                      if (not read) {
                          log(log_level::error, [file](auto& m) {
                              format(m,
                                     "graph-editor: fail to read dot file {}",
                                     ordinal(file));
                          });
                          g.reset();
                      }

                      post_new_graph(app, id, std::move(g));
                  });
              }

              return selected.close;
          });

        if (close)
            ImGui::CloseCurrentPopup();

        ImGui::EndMenu();
    }

    return u > 0;
}

void save_dot_file(application&       app,
                   const graph&       g,
                   const file_path_id file_id) noexcept
{
    auto g_ptr = std::make_unique<graph>(g);

    app.add_gui_task([&app, g = std::move(g_ptr), file_id]() {
        app.mod.read([&](const auto& fs, const auto& ids) {
            const auto file = fs.get_fs_path(file_id);
            if (file.has_error()) {
                log(log_level::error, [&](auto& m) {
                    format(m, "graph-editor: Fail to open file {}\n",
                           ordinal(file_id));
                });

                return;
            }

            const auto ret = write_dot_file(fs, ids, *g, *file,
                                            fs.registry_of(file_id));
            if (ret.has_error()) {
                log(log_level::error, [&](auto& m) {
                    format(m, "graph-editor: Fail to write file {}\n",
                           file->sv());
                });
            }
        });
    });
}

bool graph_component_editor_data::graph_component_editor_data::show(
  application& app,
  component&   compo) noexcept
{
    int u = 0;

    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu("Model")) {
            u += show_scale_free_menu(app);
            u += show_small_world_menu(app);
            u += show_dot_file_menu(app);
            ImGui::Separator();

            const auto already_saved_defined = is_defined(m_g.file);
            auto       close                 = false;

            ImGui::BeginDisabled(not already_saved_defined);
            if (ImGui::MenuItem("Save")) {
                save_dot_file(app, m_g, m_g.file);
            }
            ImGui::EndDisabled();

            if (ImGui::BeginMenu("Save as...")) {
                close = app.mod.read(
                  [&](const auto& fs, const auto&) noexcept -> bool {
                      const auto selected = file_select.combobox(
                        app, fs, file_type::dot_file,
                        file_selector::flags(
                          file_selector::flag::show_save_button,
                          file_selector::flag::show_cancel_button));

                      // The component takes the graph of the new file.
                      if (selected.save) {
                          m_g.file       = selected.file_id;
                          m_attach_graph = true;
                          ++u;
                          save_dot_file(app, m_g, m_g.file);
                      }

                      return selected.close;
                  });

                if (close)
                    ImGui::CloseCurrentPopup();

                ImGui::EndMenu();
            }

            ImVec2 center = ImGui::GetMainViewport()->GetCenter();
            ImGui::SetNextWindowPos(center, ImGuiCond_Appearing,
                                    ImVec2(0.5f, 0.5f));

            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Display##Menu")) {
            if (ImGui::MenuItem("Grid layout"))
                m_editor.request_grid_layout();

            if (ImGui::MenuItem("Automatic layout"))
                m_editor.request_force_layout();

            if (ImGui::MenuItem("Auto-fit"))
                m_editor.request_fit();

            ImGui::SeparatorText("Drawing settings");

            float wdistance[2] = { distance.x, distance.y };
            if (ImGui::InputFloat2("Distance between node", wdistance)) {
                distance.x = ImClamp(wdistance[0], 0.1f, 100.f);
                distance.y = ImClamp(wdistance[0], 0.1f, 100.f);
            }

            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Connectivity")) {
            show_project_params_menu(m_graph);
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }

    u += show_graph(app, compo, m_g);

    return u > 0;
}

graph_component_editor_data::graph_component_editor_data(
  const component_id       id_,
  const graph_component_id graph_id_) noexcept
  : graph_id(graph_id_)
  , m_id(id_)
{
    // The vertices have a unit area: the layouts place them in a small world.
    m_editor.min_zoom = 0.01f;
    m_editor.max_zoom = 1000.f;
    m_editor.indexed  = true;
}

bool graph_component_editor_data::show(component_editor& ed,
                                       const component_access& /*ids*/,
                                       component& compo) noexcept
{
    auto& app = container_of(&ed, &application::component_ed);
    int   u   = 0;

    if (m_new_graph) {
        m_g = std::move(*m_new_graph);
        m_new_graph.reset();
        m_graph_changed = true;
        m_attach_graph  = true;

        // The positions of the view are read again from the new graph.
        std::ranges::fill(m_position_ids, undefined<graph_node_id>());
        m_editor.request_fit();

        ++u;
    } else {
        read(app, compo);
    }

    if (ImGui::BeginChild("##graph-ed", ImVec2(0, 0), ImGuiChildFlags_None,
                          ImGuiWindowFlags_MenuBar)) {
        u += show(app, compo);
    }
    ImGui::EndChild();

    if (u > 0) {
        write(app, compo);
        return true;
    }

    return false;
}

bool graph_component_editor_data::show_selected_nodes(
  component_editor&       ed,
  const component_access& ids,
  component&              compo) noexcept
{
    auto& app = container_of(&ed, &application::component_ed);

    read(app, compo);

    int u = 0;
    if (ImGui::TreeNodeEx("selected nodes")) {
        // A selection of a large graph holds thousands of nodes, each with
        // its widgets: the first ones are enough, "apply for all selected"
        // changes the others.
        constexpr sz shown = 64;
        const auto   count = std::min(selected_nodes.size(), shown);

        if (selected_nodes.size() > shown)
            ImGui::TextFormat("{} first of {} selected nodes", shown,
                              selected_nodes.size());

        for (sz row = 0; row < count; ++row) {
            const auto id = selected_nodes[row];
            if (m_g.nodes.exists(id)) {
                const auto idx = get_index(id);
                ImGui::PushID(idx);

                name_str name = m_g.node_names[idx];
                if (ImGui::InputFilteredString("name", name)) {
                    ++u;
                    m_g.node_names[idx] = m_g.buffer.append(name.sv());
                }

                if (auto area = m_g.node_areas[idx];
                    ImGui::DragFloat("area", &area, 0.001f, 0.f, FLT_MAX)) {
                    m_g.node_areas[idx] = area;
                    ++u;
                }

                if (auto r = app.component_sel.combobox(
                      "component", m_g.node_components[idx],
                      component_selector::options{}.inside(m_id));
                    r) {
                    m_g.node_components[idx] = r.id;
                    ++u;
                }

                ImGui::LabelFormat("position", "x: {} y: {}",
                                   m_g.node_positions[idx][0],
                                   m_g.node_positions[idx][1]);

                if (ids.exists(m_g.node_components[idx])) {
                    auto& compo = ids.components[m_g.node_components[idx]];
                    if (not compo.x.empty()) {
                        if (ImGui::TreeNodeEx("input ports")) {
                            const auto& xnames = compo.x
                                                   .template get<port_str>();
                            for (const auto id : compo.x) {
                                ImGui::TextFormat("{}", xnames[id].sv());
                            }
                            ImGui::TreePop();
                        }
                    }

                    if (not compo.y.empty()) {
                        if (ImGui::TreeNodeEx("output ports")) {
                            const auto& ynames = compo.y
                                                   .template get<port_str>();
                            for (const auto id : compo.y) {
                                ImGui::TextFormat("{}", ynames[id].sv());
                            }
                            ImGui::TreePop();
                        }
                    }
                }

                ImGui::PopID();
            }
        }

        ImGui::TreePop();
    }

    ImGui::Spacing();

    if (ImGui::TreeNodeEx("apply for all selected")) {
        if (auto r = app.component_sel.combobox(
              "component", undefined<component_id>(),
              component_selector::options{}.inside(m_id));
            r) {
            for (const auto id : selected_nodes) {
                if (m_g.nodes.exists(id)) {
                    m_g.node_components[id] = r.id;
                    ++u;
                }
            }
        }

        static auto area = 1.f;
        if (ImGui::DragFloat("area", &area, 0.001f, 0.f, FLT_MAX)) {
            for (const auto id : selected_nodes) {
                if (m_g.nodes.exists(id)) {
                    m_g.node_areas[id] = area;
                    ++u;
                }
            }
        }

        ImGui::TreePop();
    }

    if (u > 0) {
        write(app, compo);
        return true;
    }

    return false;
}

void graph_component_editor_data::clear_selected_nodes() noexcept
{
    selected_edges.clear();
    selected_nodes.clear();
}

void graph_component_editor_data::read(application& app,
                                       component&   compo) noexcept
{
    app.mod.read([&](const auto&, const auto& ids) noexcept {
        const auto version = app.mod.version();

        if (m_version == version or not ids.exists(m_id))
            return;

        debug::ensure(compo.type == component_type::graph);

        if (auto* g = ids.graph_components.try_to_get(compo.id.graph_id)) {
            m_graph = *g;
            if (const auto* gr = ids.graph_of(*g))
                m_g = *gr;
            else
                m_g.clear();

            m_graph_changed = true;
            m_version       = version;
        }
    });
}

/// The graph component @a gc takes the graph @a g: the graph of its dot file,
/// shared with the other components of this file, or a new graph without
/// file. Its previous graph without file is freed.
static void attach_graph(component_access& ids,
                         graph_component&  gc,
                         graph&&           g) noexcept
{
    const auto old = gc.g_id;

    if (auto* cached = ids.find_graph(g.file)) {
        const auto file = g.file;
        *cached         = std::move(g);
        cached->file    = file;
        gc.g_id         = ids.graphs.get_id(*cached);
    } else if (ids.graphs.can_alloc(1) or ids.graphs.grow<3, 2>()) {
        gc.g_id = ids.graphs.get_id(ids.graphs.alloc(std::move(g)));
    }

    if (old != gc.g_id)
        if (const auto* o = ids.graphs.try_to_get(old);
            o and is_undefined(o->file))
            ids.graphs.free(old);
}

void graph_component_editor_data::write(application& app,
                                        component&   compo) noexcept
{
    auto c_ptr  = std::make_unique<component>(compo);
    auto gc_ptr = std::make_unique<graph_component>(m_graph);
    auto g_ptr  = std::make_unique<graph>(m_g);
    auto attach = std::exchange(m_attach_graph, false);

    // The editor keeps its copy until the write is applied: the reads skip the
    // modeling until its version changes, and the first change applies this
    // write (the main thread applies all the posted writes at once).
    m_version = app.mod.version();

    app.post_modeling_write([c = std::move(c_ptr), gc = std::move(gc_ptr),
                             g = std::move(g_ptr), id = m_id,
                             attach](auto&, auto& ids) {
        if (not ids.exists(id))
            return;

        // The editor changes the nodes of its copy without counting them.
        g->update_component_uses();
        if (const auto bad = find_recursive_use(
              ids, id,
              std::span(g->component_uses.data(), g->component_uses.size()));
            is_defined(bad)) {
            log_recursive_use(ids, id, bad);
            return;
        }

        const auto type    = c->type;
        ids.components[id] = std::move(*c);

        if (type != component_type::graph)
            return;

        auto* dst = ids.graph_components.try_to_get(
          ids.components[id].id.graph_id);
        if (not dst)
            return;

        // The graph of the component is the one of the modeling: a write
        // posted before the read of a new graph keeps it.
        const auto g_id = dst->g_id;
        *dst            = std::move(*gc);
        dst->g_id       = g_id;

        if (attach) {
            attach_graph(ids, *dst, std::move(*g));
        } else if (auto* graph = ids.graph_of(*dst)) {
            const auto file = graph->file;
            *graph          = std::move(*g);
            graph->file     = file;
        }
    });
}

} // namespace irt
