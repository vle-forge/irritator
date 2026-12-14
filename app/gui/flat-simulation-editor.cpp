// Copyright (c) 2025 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "application.hpp"
#include "editor.hpp"
#include "internal.hpp"

#include <imgui.h>
#include <imgui_internal.h>

namespace irt {

// The layout reserves the place of a DEVS node with a few ports for each
// model.
constexpr inline float MW  = 200.f;
constexpr inline float MH  = 120.f;
constexpr inline float MW2 = MW / 2.f;
constexpr inline float MH2 = MH / 2.f;

constexpr inline ImVec2 model_width_height(MW, MH);

constexpr auto to_float(std::integral auto i) noexcept -> float
{
    return static_cast<float>(i);
}

/// The view of all the models of the simulation for the @c node_editor, read
/// only: the nodes can be moved but the simulation does not change.
struct flat_simulation_editor::graph {
    project_editor&         pj_ed;
    flat_simulation_editor& ed;

    const model* mdl(const u32 node) const noexcept
    {
        return pj_ed.pj.sim.models.try_to_get(ed.nodes[node].mdl);
    }

    u32 node_count() const noexcept
    {
        return static_cast<u32>(ed.nodes.size());
    }

    ImVec2& position(const u32 node) noexcept { return ed.positions[node]; }

    ImU32 title_color(const u32 node, const bool /*selected*/) const noexcept
    {
        return ed.nodes[node].color;
    }

    std::string_view title(const u32 node) const noexcept
    {
        return dynamics_type_names[ordinal(ed.nodes[node].type)];
    }

    u32 input_count(const u32 node) const noexcept
    {
        return ed.nodes[node].inputs;
    }

    u32 output_count(const u32 node) const noexcept
    {
        return ed.nodes[node].outputs;
    }

    std::string_view input_name(const u32 node, const u32 port) const noexcept
    {
        const auto* m = mdl(node);
        return m ? input_port_name(*m, port) : std::string_view();
    }

    std::string_view output_name(const u32 node, const u32 port) const noexcept
    {
        const auto* m = mdl(node);
        return m ? output_port_name(*m, port) : std::string_view();
    }

    void content(const u32 /*node*/) const noexcept {}

    u32 link_count() const noexcept
    {
        return static_cast<u32>(ed.links.size());
    }

    template<typename Fn>
    void for_each_link(Fn&& fn) const noexcept
    {
        for (const auto& l : ed.links)
            fn(l.out_node, l.out_port, l.in_node, l.in_port);
    }
};

void flat_simulation_editor::build_graph(const project_editor& pj_ed,
                                         const data_type&      d) noexcept
{
    constexpr auto none = std::numeric_limits<u32>::max();
    const auto&    sim  = pj_ed.pj.sim;

    nodes.clear();
    positions.clear();
    links.clear();

    vector<u32> indices(sim.models.capacity(), none);

    small_vector<const tree_node*, max_component_stack_size> stack;
    if (const auto* head = pj_ed.pj.tree_nodes.try_to_get(pj_ed.pj.tn_head()))
        stack.emplace_back(head);

    while (not stack.empty()) {
        const auto* cur   = stack.back();
        const auto  tn_id = pj_ed.pj.tree_nodes.get_id(*cur);
        stack.pop_back();

        for (const auto& ch : cur->children) {
            if (ch.type != tree_node::child_node::type::model or
                not sim.models.exists(ch.mdl))
                continue;

            const auto idx    = get_index(ch.mdl);
            const auto center = idx < d.positions.size() ? d.positions[idx]
                                                         : ImVec2();

            const auto color = get_index(tn_id) < d.tn_colors.size()
                                 ? d.tn_colors[tn_id]
                                 : ImGui::GetColorU32(ImGuiCol_TitleBg);

            const auto& mdl = sim.models.get(ch.mdl);
            indices[idx]    = static_cast<u32>(nodes.size());
            nodes.push_back(node{ .mdl     = ch.mdl,
                                  .color   = color,
                                  .type    = mdl.type,
                                  .inputs  = input_port_count(mdl),
                                  .outputs = output_port_count(mdl) });
            positions.push_back(ImVec2(center.x - MW2, center.y - MH2));
        }

        if (auto* sibling = cur->tree.get_sibling(); sibling)
            stack.emplace_back(sibling);

        if (auto* child = cur->tree.get_child(); child)
            stack.emplace_back(child);
    }

    for (u32 i = 0, e = static_cast<u32>(nodes.size()); i != e; ++i) {
        dispatch(sim.models.get(nodes[i].mdl), [&]<typename Dynamics>(
                                                 const Dynamics& dyn) noexcept {
            if constexpr (has_output_port<Dynamics>) {
                for (int p = 0, pe = length(dyn.y); p != pe; ++p) {
                    sim.for_each(dyn.y[p], [&](auto& dst, auto dst_port) {
                        const auto in = indices[get_index(sim.get_id(dst))];
                        if (in != none)
                            links.push_back(
                              link{ .out_node = i,
                                    .out_port = static_cast<u32>(p),
                                    .in_node  = in,
                                    .in_port  = static_cast<u32>(dst_port) });
                    });
                }
            }
        });
    }

    editor.reset();
    editor.request_fit();
}

bool flat_simulation_editor::display(application&    app,
                                     project_editor& pj_ed) noexcept
{
    // A model created or freed, or a simulation built again: a new layout.
    if (const auto count = pj_ed.sim_player.player.edit_count();
        count != edit_count) {
        edit_count = count;
        is_ready.clear();
    }

    if (not is_ready.test_and_set()) {
        rebuild(app, pj_ed);
        return false;
    }

    if (m_layout) {
        build_graph(pj_ed, *m_layout);
        m_layout.reset();
    }

    editor.read_only = true;
    editor.min_zoom  = 0.01f;

    if (ImGui::BeginChild("flat-simulation",
                          ImVec2(0.f, -ImGui::GetFrameHeightWithSpacing()))) {
        auto g = graph{ .pj_ed = pj_ed, .ed = *this };
        (void)editor.show("flat-simulation-graph", g);

        if (editor.is_background_hovered() and
            ImGui::IsMouseClicked(ImGuiMouseButton_Right))
            ImGui::OpenPopup("Flat simulation menu");

        if (ImGui::BeginPopup("Flat simulation menu")) {
            if (ImGui::MenuItem("Auto fit camera"))
                editor.request_fit();
            ImGui::MenuItem("Show minimap", "", &editor.show_minimap);
            ImGui::EndPopup();
        }
    }
    ImGui::EndChild();

    display_status();

    return true;
}

constexpr static auto clear(auto&      data,
                            const auto models,
                            const auto tns) noexcept
{
    data.positions.clear();
    data.tn_rects.clear();
    data.tn_centers.clear();
    data.tn_factors.clear();
    data.tn_colors.clear();

    data.positions.resize(models, ImVec2(0.f, 0.f));

    data.tn_rects.resize(tns, ImVec2(0.f, 0.f));
    data.tn_centers.resize(tns, ImVec2(0.f, 0.f));
    data.tn_factors.resize(tns, ImVec2(1.f, 1.f));
    data.tn_colors.resize(tns, IM_COL32(255, 255, 255, 255));
}

static ImU32 compute_color(const float t) noexcept
{
    static const ImColor tables[] = {
        IM_COL32(103, 0, 31, 255),    IM_COL32(178, 24, 43, 255),
        IM_COL32(214, 96, 77, 255),   IM_COL32(244, 165, 130, 255),
        IM_COL32(253, 219, 199, 255), IM_COL32(247, 247, 247, 255),
        IM_COL32(209, 229, 240, 255), IM_COL32(146, 197, 222, 255),
        IM_COL32(67, 147, 195, 255),  IM_COL32(33, 102, 172, 255),
        IM_COL32(5, 48, 97, 255)
    };

    const auto i1 = static_cast<int>(to_float(length(tables) - 1) * t);
    const auto i2 = i1 + 1;

    if (i2 == length(tables) || length(tables) == 1)
        return tables[i1];

    const float den = 1.0f / (length(tables) - 1);
    const float t1  = to_float(i1) * den;
    const float t2  = to_float(i2) * den;
    const float tr  = (t - t1) / (t2 - t1);
    const auto  s   = static_cast<ImU32>(tr * 256.f);
    const ImU32 af  = 256 - s;
    const ImU32 bf  = s;
    const ImU32 al  = (tables[i1] & 0x00ff00ff);
    const ImU32 ah  = (tables[i1] & 0xff00ff00) >> 8;
    const ImU32 bl  = (tables[i2] & 0x00ff00ff);
    const ImU32 bh  = (tables[i2] & 0xff00ff00) >> 8;
    const ImU32 ml  = (al * af + bl * bf);
    const ImU32 mh  = (ah * af + bh * bf);
    return (mh & 0xff00ff00) | ((ml & 0xff00ff00) >> 8);
}

constexpr static void move_models(auto&            data,
                                  const tree_node& tn,
                                  const float      shift_x,
                                  const float      shift_y) noexcept
{
    for (const auto& c : tn.children) {
        if (c.is_model()) {
            data.positions[c.mdl][0] += shift_x;
            data.positions[c.mdl][1] += shift_y;
        }
    }
}

static void shift_tn_and_models(auto&            data,
                                const project&   pj,
                                const tree_node& tn,
                                const float      shift_x,
                                const float      shift_y) noexcept
{

    move_models(data, tn, shift_x, shift_y);
    data.tn_centers[pj.tree_nodes.get_id(tn)].x += shift_x;
    data.tn_centers[pj.tree_nodes.get_id(tn)].y += shift_y;

    if (tn.tree.get_child()) {
        // One stack for all the calls: a layout shifts every child of a large
        // graph.
        thread_local vector<const tree_node*> stack;
        stack.clear();
        stack.emplace_back(tn.tree.get_child());

        while (not stack.empty()) {
            const auto cur = stack.back();
            stack.pop_back();

            move_models(data, *cur, shift_x, shift_y);
            data.tn_centers[pj.tree_nodes.get_id(*cur)].x += shift_x;
            data.tn_centers[pj.tree_nodes.get_id(*cur)].y += shift_y;

            if (auto* sibling = cur->tree.get_sibling(); sibling)
                stack.emplace_back(sibling);

            if (auto* child = cur->tree.get_child())
                stack.emplace_back(child);
        }
    }
}

/// The children of a grid or a graph are indexed by the identifiers of a cache
/// which exists only during the build of the project: uses the unique name.
static void shift_child(auto&                  data,
                        const project&         pj,
                        const tree_node&       parent,
                        const std::string_view unique_id,
                        const float            shift_x,
                        const float            shift_y) noexcept
{
    if (const auto id = parent.get_tree_node_id(unique_id); id.has_value())
        if (const auto* tn = pj.tree_nodes.try_to_get(*id))
            shift_tn_and_models(data, pj, *tn, shift_x, shift_y);
}

class rect_bound
{
    float x_min = +INFINITY;
    float x_max = -INFINITY;
    float y_min = +INFINITY;
    float y_max = -INFINITY;

public:
    constexpr void update(const float x, const float y) noexcept
    {
        x_min = std::min(x_min, x);
        x_max = std::max(x_max, x);
        y_min = std::min(y_min, y);
        y_max = std::max(y_max, y);
    }

    constexpr auto is_empty() const noexcept { return x_max < x_min; }

    constexpr auto width_height() const noexcept
    {
        if (is_empty())
            return ImVec2(0.f, 0.f);

        return ImVec2(std::abs(x_max - x_min), std::abs(y_max - y_min));
    }

    constexpr auto center() const noexcept
    {
        if (is_empty())
            return ImVec2(0.f, 0.f);

        return ImVec2((x_max + x_min) / 2.f, (y_max + y_min) / 2.f);
    }

    constexpr auto top_left() const noexcept { return ImVec2(x_min, y_min); }

    constexpr auto bottom_right() const noexcept
    {
        return ImVec2(x_max, y_max);
    }
};

constexpr static void compute_colors(auto&       data,
                                     const auto& tree_nodes) noexcept
{
    const auto tns_f = to_float(tree_nodes.size());

    for (const auto& tn : tree_nodes) {
        const auto tn_id   = tree_nodes.get_id(tn);
        const auto tn_id_f = to_float(get_index(tn_id));

        data.tn_colors[tn_id] = compute_color(tn_id_f / tns_f);
    }
}

static auto compute_max_rect(const vector<ImVec2>& tn_rects,
                             const project&        pj,
                             const tree_node&      parent) noexcept
{
    auto ret = model_width_height;

    for (const auto& child : parent.children) {
        if (child.is_tree_node()) {
            const auto* sub_tn    = child.tn;
            const auto  sub_tn_id = pj.tree_nodes.get_id(sub_tn);

            ret = ImMax(ret, tn_rects[sub_tn_id]);
        }
    }

    return ret;
}

static auto compute_automatic_layout(const project&        pj,
                                     const tree_node&      tn,
                                     const grid_component& gen,
                                     auto&                 data) noexcept
{
    // To keep the grid position, we compute the greater width,height from
    // children and affect this tuple for each following nodes.

    const auto max_width_height   = compute_max_rect(data.tn_rects, pj, tn);
    const auto max_width_height_2 = max_width_height / 2.f;
    const auto grid_width_height =
      ImVec2(max_width_height.x * to_float(gen.column()),
             max_width_height.y * to_float(gen.row()));
    const auto grid_width_height_2 = grid_width_height / 2.f;

    rect_bound bound;
    for (auto col = 0; col < gen.column(); ++col) {
        for (auto row = 0; row < gen.row(); ++row) {
            const auto x = (max_width_height.x * to_float(col + 1)) -
                           max_width_height_2.x - grid_width_height_2.x;
            const auto y = (max_width_height.y * to_float(row + 1)) -
                           max_width_height_2.y - grid_width_height_2.y;

            bound.update(x - max_width_height_2.x, y - max_width_height_2.y);
            bound.update(x + max_width_height_2.x, y + max_width_height_2.y);

            const auto uid = gen.make_unique_name_id(row, col);
            shift_child(data, pj, tn, uid.sv(), x, y);
        }
    }

    data.tn_rects[pj.tree_nodes.get_id(tn)] = bound.width_height();
    data.tn_centers[pj.tree_nodes.get_id(tn)] += bound.center();
}

static auto compute_bound(const graph_component& g) noexcept
{
    rect_bound bound;
    for (const auto node_id : g.g.nodes)
        bound.update(g.g.node_positions[node_id][0],
                     g.g.node_positions[node_id][1]);

    return bound;
}

struct max_point_in_vh_lines_result {
    sz hpoints;
    sz vpoints;
};

static auto max_point_in_vh_lines(const graph_component& g,
                                  const ImVec2           dist) noexcept
  -> max_point_in_vh_lines_result
{
    vector<float> hlines(g.g.nodes.size(), reserve_tag);
    vector<float> vlines(g.g.nodes.size(), reserve_tag);

    for (const auto& graph_node_id : g.g.nodes) {
        const auto& pos = g.g.node_positions[graph_node_id];

        hlines.emplace_back(pos[0]);
        vlines.emplace_back(pos[1]);
    }

    const auto cx = dist.x / to_float(g.g.nodes.size());
    const auto cy = dist.y / to_float(g.g.nodes.size());

    std::ranges::sort(hlines);
    std::ranges::sort(vlines);

    return { .hpoints = node_editor::count_separated(hlines, cx),
             .vpoints = node_editor::count_separated(vlines, cy) };
}

struct graph_layout_node {
    static constexpr u32 none = std::numeric_limits<u32>::max();

    graph_node_id id;
    float         x;
    float         y;
    u32           above = none; ///< Previous node in the same column.
};

/// Moves down the nodes that overlap. The columns have the width of a node: the
/// nodes of a column are sorted from top to bottom and a node can only overlap
/// the nodes of its column and of the two neighbors.
static void separate_nodes(vector<graph_layout_node>& nodes,
                           const ImVec2               size,
                           const sz                   columns) noexcept
{
    constexpr auto none = graph_layout_node::none;

    std::ranges::sort(nodes, [](const auto& left, const auto& right) {
        return left.y < right.y;
    });

    vector<u32> lowest(columns, none);

    for (u32 i = 0, e = static_cast<u32>(nodes.size()); i != e; ++i) {
        auto&      node = nodes[i];
        const auto col =
          std::min(static_cast<sz>(node.x / size.x), columns - 1);
        const auto first = col == 0 ? col : col - 1;
        const auto last  = std::min(col + 1, columns - 1);

        for (auto c = first; c <= last; ++c) {
            for (auto j = lowest[c]; j != none; j = nodes[j].above) {
                const auto bottom = nodes[j].y + size.y;
                if (bottom <= node.y)
                    break;

                if (std::abs(nodes[j].x - node.x) < size.x) {
                    node.y = bottom;
                    break;
                }
            }
        }

        node.above  = lowest[col];
        lowest[col] = i;
    }
}

static void compute_automatic_layout(const project&         pj,
                                     const tree_node&       tn,
                                     const graph_component& gen,
                                     auto&                  data) noexcept
{
    // To keep the graph position, we compute (1) the greater width,height
    // from children and the positions factors from the underlying
    // graph_component::graph width, height.

    const auto size         = compute_max_rect(data.tn_rects, pj, tn);
    const auto half_size    = size / 2.f;
    const auto graph_bound  = compute_bound(gen);
    const auto origin       = graph_bound.top_left();
    const auto width_height = graph_bound.width_height();
    const auto h_v_lines    = max_point_in_vh_lines(gen, width_height);
    const auto scale        = ImVec2(to_float(h_v_lines.hpoints) * size.x,
                              to_float(h_v_lines.vpoints) * size.y);

    // The length is null if the nodes are aligned or if the graph has one node.
    const auto ratio = [](const float position, const float length) noexcept {
        return length > 0.f ? position / length : 0.f;
    };

    vector<graph_layout_node> nodes(gen.g.nodes.size(), reserve_tag);

    if (width_height.x > 0.f or width_height.y > 0.f) {
        for (const auto id : gen.g.nodes) {
            const auto& pos = gen.g.node_positions[id];

            nodes.push_back(graph_layout_node{
              .id = id,
              .x  = scale.x * ratio(pos[0] - origin.x, width_height.x),
              .y  = scale.y * ratio(pos[1] - origin.y, width_height.y) });
        }

        separate_nodes(nodes, size, h_v_lines.hpoints + 1);
    } else {
        // A dot file without position: all the nodes are at the same place.
        const auto columns = static_cast<sz>(
          std::ceil(std::sqrt(static_cast<double>(gen.g.nodes.size()))));

        for (const auto id : gen.g.nodes) {
            const auto i = nodes.size();

            nodes.push_back(
              graph_layout_node{ .id = id,
                                 .x  = size.x * to_float(i % columns),
                                 .y  = size.y * to_float(i / columns) });
        }
    }

    rect_bound bound;
    for (const auto& node : nodes) {
        bound.update(node.x - half_size.x, node.y - half_size.y);
        bound.update(node.x + half_size.x, node.y + half_size.y);
    }

    const auto center = bound.center();
    for (const auto& node : nodes) {
        const auto uid = gen.make_unique_name_id(node.id);
        shift_child(
          data, pj, tn, uid.sv(), node.x - center.x, node.y - center.y);
    }

    data.tn_rects[pj.tree_nodes.get_id(tn)] = bound.width_height();
}

static void compute_automatic_layout(const project&           pj,
                                     const tree_node&         tn,
                                     const generic_component& gen,
                                     auto&                    data) noexcept
{
    struct node {
        child_id id;
        float    width;
        float    height;
        float    x;
        float    y;
    };

    vector<node> nodes(gen.children.ssize(), reserve_tag);
    for (const auto& c : gen.children) {
        const auto c_id = gen.children.get_id(c);

        // The component may be missing, the model freed during the simulation
        // or the child added after the build of the project.
        if (std::cmp_greater_equal(get_index(c_id), tn.children.size()))
            continue;

        const auto& child = tn.children[c_id];
        if (not child.is_model() and not child.is_tree_node())
            continue;

        const auto size = child.is_model()
                            ? model_width_height
                            : data.tn_rects[pj.tree_nodes.get_id(*child.tn)];

        nodes.push_back(node{ .id     = c_id,
                              .width  = size.x,
                              .height = size.y,
                              .x      = gen.children_positions[c_id].x,
                              .y      = gen.children_positions[c_id].y });
    }
    std::ranges::sort(nodes, [](const auto& left, const auto& rigth) {
        return left.y < rigth.y;
    });

    for (sz i = 1, e = nodes.size(); i < e; ++i) {
        auto& prev    = nodes[i - 1];
        auto& current = nodes[i];

        if (current.y < prev.y + prev.height)
            current.y = prev.y + prev.height;

        if (std::abs(current.x - prev.x) < (current.width + prev.width) / 2.f) {
            if (current.x < prev.x) {
                current.x = prev.x - (current.width + prev.width) / 2.f;
            } else {
                current.x = prev.x + (current.width + prev.width) / 2.f;
            }
        }
    }

    table<child_id, sz> map(nodes.size(), reserve_tag);
    for (sz i = 0, e = nodes.size(); i < e; ++i)
        map.data.emplace_back(nodes[i].id, i);
    map.sort();

    rect_bound bound;
    for (auto& node : nodes) {
        for (const auto& con : gen.connections) {
            if (con.src == node.id) {
                if (const auto* dst_ptr = map.get(con.dst); dst_ptr) {
                    const auto& neighbor = nodes[*dst_ptr];

                    if (std::abs(node.x - neighbor.x) <
                        (node.width + neighbor.width) / 2.f) {
                        if (node.x < neighbor.x) {
                            node.x =
                              neighbor.x - (node.width + neighbor.width) / 2.f;
                        } else {
                            node.x =
                              neighbor.x + (node.width + neighbor.width) / 2.f;
                        }
                    }

                    if (std::abs(node.y - neighbor.y) <
                        (node.height + neighbor.height) / 2.f) {
                        if (node.y < neighbor.y) {
                            node.y = neighbor.y -
                                     (node.height + neighbor.height) / 2.f;
                        } else {
                            node.y = neighbor.y +
                                     (node.height + neighbor.height) / 2.f;
                        }
                    }
                }
            }
        }

        bound.update(node.x - node.width / 2.f, node.y - node.height / 2.f);
        bound.update(node.x + node.width / 2.f, node.y + node.height / 2.f);
    }

    for (auto& node : nodes) {
        const auto& child = tn.children[node.id];

        if (child.is_model()) {
            data.positions[child.mdl].x += node.x;
            data.positions[child.mdl].y += node.y;
        } else {
            shift_tn_and_models(data, pj, *child.tn, node.x, node.y);
        }
    }

    data.tn_rects[pj.tree_nodes.get_id(tn)] = bound.width_height();
    data.tn_centers[pj.tree_nodes.get_id(tn)] += bound.center();
}

static void compute_rect(auto&                   data,
                         const project&          pj,
                         const component_access& ids,
                         const tree_node&        tn,
                         const component&        compo) noexcept
{
    switch (compo.type) {
    case component_type::generic:
        if (auto* g = ids.generic_components.try_to_get(compo.id.generic_id))
            compute_automatic_layout(pj, tn, *g, data);
        break;

    case component_type::graph:
        if (auto* g = ids.graph_components.try_to_get(compo.id.graph_id))
            compute_automatic_layout(pj, tn, *g, data);
        break;

    case component_type::grid:
        if (auto* g = ids.grid_components.try_to_get(compo.id.grid_id))
            compute_automatic_layout(pj, tn, *g, data);
        break;

    case irt::component_type::simulation:
    case component_type::hsm:
    case component_type::none:
        break;
    }
}

void flat_simulation_editor::compute_rects(application&    app,
                                           project_editor& pj_ed,
                                           data_type&      d) noexcept
{
    struct stack_elem {
        const tree_node* tn;
        bool             read_child   = false;
        bool             read_sibling = false;
    };

    app.mod.read([&](const auto&, const auto& ids) noexcept {
        vector<stack_elem> stack(max_component_stack_size, reserve_tag);
        stack.push_back(stack_elem{
          .tn = pj_ed.pj.tree_nodes.try_to_get(pj_ed.pj.tn_head()) });

        while (not stack.empty()) {
            const stack_elem cur = stack.back();

            if (cur.read_child) {
                if (cur.read_sibling) {
                    stack.pop_back();
                    auto& c = ids.components[cur.tn->id];
                    compute_rect(d, pj_ed.pj, ids, *cur.tn, c);
                } else {
                    stack.back().read_sibling = true;
                    if (auto* sibling = cur.tn->tree.get_sibling(); sibling) {
                        stack.push_back(stack_elem{ .tn = sibling });
                    }
                }
            } else {
                stack.back().read_child = true;
                if (auto* child = cur.tn->tree.get_child()) {
                    stack.push_back(stack_elem{ .tn = child });
                }
            }
        }
    });
}

void flat_simulation_editor::rebuild(application&    app,
                                     project_editor& pj_ed) noexcept
{
    pj_ed.add_view_task(
      app, [this, &app, &pj_ed, pj_id = app.pjs.get_id(pj_ed)]() noexcept {
          auto d = std::make_unique<data_type>();

          {
              // The containers stay as they are during the layout: no rewind,
              // no edition, no rebuild of the simulation.
              const auto structure = pj_ed.sim_player.player.lock_structure();

              // Indexed by identifiers: the capacity covers the holes.
              const auto mdls = pj_ed.pj.sim.models.capacity();
              const auto tns  = pj_ed.pj.tree_nodes.capacity();

              clear(*d, mdls, tns);
              compute_rects(app, pj_ed, *d);
              compute_colors(*d, pj_ed.pj.tree_nodes);
          }

          app.post_to_frame([&app, pj_id, d = std::move(d)]() mutable noexcept {
              if (auto* ed = app.pjs.try_to_get(pj_id))
                  ed->flat_sim.m_layout = std::move(d);
          });
      });
}

void flat_simulation_editor::display_status() noexcept
{
    if (editor.links_hidden())
        ImGui::TextFormat("models: {} connections: {} (hidden, zoom in)",
                          nodes.size(), links.size());
    else
        ImGui::TextFormat("models: {} connections: {}", nodes.size(),
                          links.size());
}
}
