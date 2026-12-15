// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_NODE_EDITOR_2026
#define ORG_VLEPROJECT_IRRITATOR_APP_NODE_EDITOR_2026

#include <irritator/container.hpp>

#include "node-editor-geometry.hpp"

#include <imgui.h>

#include <chrono>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <utility>

namespace irt::node_editor {

/// A port of a node: @c node is the index of the node in the adapter, @c port
/// the index of the input or output port of this node.
struct pin {
    u32 node = 0;
    u32 port = 0;

    constexpr bool operator==(const pin&) const noexcept = default;
};

struct link_request {
    pin out;
    pin in;
};

/// What the user asked during the frame. The editor never changes the graph:
/// the caller applies these requests to its own data.
struct events {
    std::optional<link_request> link_created;
    bool                        delete_selection    = false;
    bool                        duplicate_selection = false;
    bool                        nodes_moved         = false;

    /// The node double-clicked, for example to open a composite node.
    std::optional<u32> node_activated;
};

/**
 * The data shown by the @c editor. The nodes are identified by their index in
 * [0, node_count()[ and the links by their order in @c for_each_link().
 *
 * @c content() draws the optional ImGui widgets of a node; it is called only
 * for the visible nodes at full zoom. Optional members change the drawing:
 * - @c title_color(node, selected) returning an @c ImU32 overrides the color
 *   of the title bar;
 * - @c compact_size(node) returning a @c std::optional<float> draws the node
 *   as a square of this world size, without ports: its links go from center
 *   to center and a shift-drag from it to another compact node creates one;
 * - @c directed() returning @c true draws an arrow at the end of the links
 *   between compact nodes;
 * - @c layout_column(node) returning an @c int places the node, in the grid
 *   layout, in a column on the left (negative) or on the right (positive) of
 *   the grid, for example the ports of a component;
 * - @c link_count() returning the number of links lets the editor hide the
 *   links when too many are visible, without walking them.
 */
template<typename A>
concept graph_adapter = requires(A         a,
                                 const u32 node,
                                 void (*fn)(u32, u32, u32, u32) noexcept) {
    { a.node_count() } -> std::convertible_to<u32>;
    { a.position(node) } -> std::same_as<ImVec2&>;
    { a.title(node) } -> std::convertible_to<std::string_view>;
    { a.input_count(node) } -> std::convertible_to<u32>;
    { a.output_count(node) } -> std::convertible_to<u32>;
    { a.input_name(node, node) } -> std::convertible_to<std::string_view>;
    { a.output_name(node, node) } -> std::convertible_to<std::string_view>;
    a.content(node);
    a.for_each_link(fn);
};

/**
 * A DEVS graph editor drawn directly in the ImGui draw list. The cost of a
 * frame depends on the visible nodes and links: the others are only tested
 * against the viewport. Under a zoom of one, the nodes are drawn without
 * their widgets; a node of a few pixels is a rectangle without ports, and the
 * nodes smaller than a pixel cell are drawn once per cell.
 */
class editor
{
public:
    template<graph_adapter A>
    events show(const char* str_id, A& adapter) noexcept;

    std::span<const u32> selected_nodes() const noexcept
    {
        return std::span(m_selected_nodes.data(), m_selected_nodes.size());
    }

    std::span<const u32> selected_links() const noexcept
    {
        return std::span(m_selected_links.data(), m_selected_links.size());
    }

    void clear_selection() noexcept;

    /// Adds @c node to the selection.
    void select(const u32 node) noexcept
    {
        if (not is_selected(node))
            select_node(node, true);
    }

    /// To call when the nodes of the adapter are rebuilt: the cached sizes and
    /// the selection refer to the previous indices.
    void reset() noexcept;

    /// Centers and zooms the camera on all the nodes at the next frame.
    void request_fit() noexcept { m_fit_requested = true; }

    /// Centers the next frame on the world point @a world at the zoom @a zoom,
    /// clamped to the zoom limits.
    void look_at(const ImVec2 world, const float zoom) noexcept
    {
        m_look_at       = look_at_request{ world, zoom };
        m_fit_requested = false;
    }

    /// Places the nodes on a square grid at the next frame, whose cell is
    /// the largest node with a margin. The frame returns @c nodes_moved.
    void request_grid_layout() noexcept { m_placement = placement::grid; }

    /// Moves the nodes with a force-directed placement over the next frames:
    /// the linked nodes attract each other and all the nodes repulse each
    /// other. The last frame returns @c nodes_moved.
    void request_force_layout(const u32 iterations = 500) noexcept
    {
        m_placement        = placement::force;
        m_force_iterations = iterations;
        m_force_total      = iterations;
    }

    bool is_layout_running() const noexcept
    {
        return m_placement == placement::force;
    }

    /// True when the mouse is over the canvas but not over a node, a link or
    /// a widget: the place to open the context menu of the caller.
    bool is_background_hovered() const noexcept { return m_background_hovered; }

    /// The world position of a screen position, for example the mouse
    /// position when a context menu opens.
    ImVec2 to_world(const ImVec2 screen) const noexcept
    {
        return m_camera.to_world(m_canvas.min, screen);
    }

    bool show_minimap = true;

    /// Over this number of links estimated in the viewport, the links are not
    /// drawn: they would only fill the screen.
    u32 max_visible_links = 50000;

    /// @return true if the last frame hid the links (see @c
    /// max_visible_links).
    bool links_hidden() const noexcept { return m_links_hidden; }

    /// To call when the adapter moves nodes itself: the minimap of a large
    /// graph is computed again only then.
    void positions_changed() noexcept
    {
        m_minimap_dirty = true;
        m_index_dirty   = true;
    }

    /// As positions_changed(), for the frames of a continuous move such as a
    /// rotation: the index and the minimap wait for the end of the move,
    /// signaled by positions_changed().
    void positions_moving() noexcept
    {
        positions_changed();
        m_positions_moving = true;
    }

    /// No link can be created or deleted, the nodes can be moved.
    bool read_only = false;

    /// The adapter calls positions_changed() when its nodes or links change:
    /// the spatial index then also serves an editable graph.
    bool indexed = false;

    /// The overview of a large graph is drawn in a texture, sent to the
    /// renderer only when a pixel changes, rather than in thousands of
    /// rectangles at each frame. Without texture support in the renderer, the
    /// rectangles are drawn.
    bool overview_texture = true;

    /// The texture of the last overview: one pixel by cell of the canvas, or
    /// nullptr.
    const ImTextureData* overview() const noexcept { return m_overview.get(); }

    /// The smallest zoom of the wheel. A graph larger than the canvas at this
    /// zoom lowers it to the zoom of the last fit: the whole graph stays
    /// reachable.
    float min_zoom = 0.05f;

    /// Over one, the widgets of the nodes keep their size: only the views of
    /// compact nodes use a larger zoom.
    float max_zoom = 1.f;

private:
    struct node_cache {
        float width          = 160.f;
        float content_height = 0.f;
    };

    struct layout {
        float title_height  = 0.f;
        float row_height    = 0.f;
        float padding       = 0.f;
        float pin_radius    = 0.f;
        float content_width = 0.f;
    };

    enum class drag_type : u8 { none, nodes, box, link };

    struct look_at_request {
        ImVec2 world;
        float  zoom;
    };

    static constexpr const char* item_menu_id = "##node-editor-item-menu";

    bool begin_canvas(const char* str_id, u32 node_count) noexcept;
    void draw_grid() const noexcept;
    void draw_link(const bezier<ImVec2>& b, bool selected) const noexcept;
    void draw_straight_link(ImVec2 from,
                            ImVec2 to,
                            bool   selected,
                            float  arrow_gap) const noexcept;
    void end_canvas(events& ev) noexcept;

    /// Lays out the widgets of a node in a region of width @c limit: the
    /// widgets sized from the window, the default width or a negative width,
    /// must not depend on the canvas size or on the node position.
    void   begin_content(u32 node, ImVec2 pos, float limit) noexcept;
    ImVec2 end_content() noexcept;

    ImVec2 node_size(u32 node, u32 inputs, u32 outputs) const noexcept;
    ImVec2 input_pin(ImVec2 node_pos, u32 port) const noexcept;
    ImVec2 output_pin(ImVec2 node_pos,
                      u32    node,
                      u32    inputs,
                      u32    port) const noexcept;

    bool is_selected(const u32 node) const noexcept
    {
        return node < m_node_selected.size() and m_node_selected[node] != 0;
    }

    void select_node(u32 node, bool add) noexcept;
    void select_link(u32 link, bool add) noexcept;

    template<graph_adapter A>
    static std::optional<float> compact_size(A& adapter, u32 node) noexcept
    {
        if constexpr (requires { adapter.compact_size(node); })
            return adapter.compact_size(node);
        else
            return std::nullopt;
    }

    template<graph_adapter A>
    static int layout_column(A& adapter, u32 node) noexcept
    {
        if constexpr (requires { adapter.layout_column(node); })
            return adapter.layout_column(node);
        else
            return 0;
    }

    template<graph_adapter A>
    static bool is_directed(A& adapter) noexcept
    {
        if constexpr (requires { adapter.directed(); })
            return adapter.directed();
        else
            return false;
    }

    /// The world size of a node.
    template<graph_adapter A>
    ImVec2 extent(A& adapter, const u32 node) const noexcept
    {
        if (const auto s = compact_size(adapter, node))
            return ImVec2(*s, *s);

        return node_size(node, adapter.input_count(node),
                         adapter.output_count(node));
    }

    template<graph_adapter A>
    bool is_visible(A& adapter, const u32 node) const noexcept
    {
        const auto p = m_camera.to_screen(m_canvas.min, adapter.position(node));
        const auto size = extent(adapter, node);

        return overlaps(rect<ImVec2>{ p, ImVec2(p.x + size.x * m_camera.zoom,
                                                p.y + size.y * m_camera.zoom) },
                        m_canvas);
    }

    /// The screen center of a node.
    template<graph_adapter A>
    ImVec2 center(A& adapter, const u32 node) const noexcept
    {
        const auto p = m_camera.to_screen(m_canvas.min, adapter.position(node));
        const auto s = extent(adapter, node);

        return ImVec2(p.x + s.x * m_camera.zoom * 0.5f,
                      p.y + s.y * m_camera.zoom * 0.5f);
    }

    template<graph_adapter A>
    void fit(A& adapter) noexcept;

    template<graph_adapter A>
    void grid_layout(A& adapter) noexcept;

    /// @return true when the placement is finished.
    template<graph_adapter A>
    bool force_layout(A& adapter) noexcept;

    template<graph_adapter A>
    void draw_compact_node(A& adapter, u32 node, float size) noexcept;

    template<graph_adapter A>
    void draw_links(A& adapter) noexcept;

    template<graph_adapter A>
    void draw_node(A& adapter, u32 node) noexcept;

    template<graph_adapter A>
    void handle_mouse(A& adapter, events& ev) noexcept;

    template<graph_adapter A>
    void draw_minimap(A& adapter) noexcept;

    template<graph_adapter A>
    void update_minimap(A& adapter) noexcept;

    template<graph_adapter A>
    ImU32 title_color(A& adapter, u32 node, bool selected) const noexcept;

    static constexpr u32 no_cell = std::numeric_limits<u32>::max();

    /// Marks the pixel cell of the screen point @a p for an unselected node
    /// (@a selected false) or a selected one. @return the index of the cell,
    /// or @c no_cell if the cell is out of the canvas, already holds a selected
    /// node, or already holds an unselected node and @a selected is false: a
    /// selected node stays over the others whatever the drawing order.
    u32 mark_cell(ImVec2 p, bool selected) noexcept;

    /// Draws the cells of the last walk of the index, with the colors of
    /// m_coarse_colors: in the overview texture if the renderer accepts
    /// textures, otherwise one rectangle each. @a walked tells that the walk
    /// changed the cells.
    void draw_overview(bool walked) noexcept;

    /// Draws a tiny node, smaller than a pixel cell, once per cell.
    template<graph_adapter A>
    void draw_tiny_node(A& adapter, u32 node, ImVec2 top_left) noexcept;

    /// The tiny nodes of the visible cells of the index, without the walk of
    /// the visible nodes: the view of a large graph from afar.
    template<graph_adapter A>
    void draw_coarse(A& adapter) noexcept;

    /// The node under the mouse among the nodes of the index.
    template<graph_adapter A>
    void hover_coarse(A& adapter) noexcept;

    bool is_link_selected(const u32 link) const noexcept
    {
        return link < m_link_selected.size() and m_link_selected[link] != 0;
    }

    vector<node_cache> m_cache;
    vector<u8>         m_node_selected;
    vector<u32>        m_selected_nodes;
    vector<u32>        m_selected_links;
    vector<u8>         m_link_selected;
    vector<u32>        m_visible;
    vector<ImVec2>     m_layout_centers;
    vector<ImVec2>     m_layout_moves;

    // One byte per pixel cell of the canvas: the tiny nodes drawn this frame.
    static constexpr float cell_pixels = 3.f;
    vector<u8>             m_cells;
    u32                    m_cells_columns = 0;
    u32                    m_cells_rows    = 0;

    // The minimap of a large graph: the world bounds and a grid of the cells
    // holding a node, computed when the nodes move.
    static constexpr u32 minimap_cells       = 128;
    static constexpr u32 minimap_exact_nodes = 4096;
    rect<ImVec2>         m_minimap_world;
    vector<u8>           m_minimap_occupied;
    bool                 m_minimap_dirty = true;
    bool                 m_links_hidden  = false;

    // A grid over the world of a large read-only graph: a zoomed frame visits
    // the nodes and links of the cells around the viewport instead of the
    // whole graph. The nodes are stored by the cell of their top-left corner,
    // the links by the cell of their output node; the long links are tested
    // at each frame.
    struct link_ends {
        u32 out_node;
        u32 out_port;
        u32 in_node;
        u32 in_port;
    };

    struct cell_range {
        u32 x0, y0, x1, y1;
    };

    static constexpr u32   index_min_nodes  = 4096;
    static constexpr float index_long_cells = 8.f;
    static constexpr float link_tangent     = 50.f;
    rect<ImVec2>           m_index_world;
    float                  m_index_cell    = 1.f;
    u32                    m_index_columns = 0;
    u32                    m_index_rows    = 0;
    ImVec2                 m_index_extent;
    float                  m_index_reach      = 0.f;
    u32                    m_index_node_count = 0;
    u32                    m_index_link_count = 0;
    vector<u32>            m_index_node_start;
    vector<u32>            m_index_nodes;
    vector<u32>            m_index_link_start;
    vector<u32>            m_index_links;
    vector<u32>            m_long_links;
    vector<link_ends>      m_link_ends;
    bool                   m_index_dirty      = true;
    bool                   m_index_used       = false;
    bool                   m_coarse           = false;
    u32                    m_coarse_nodes     = 0;
    cell_range             m_coarse_cells{};

    /// The view drawn by the last walk of the cells: the camera, the canvas
    /// and the versions of the index and of the selection.
    struct coarse_key {
        ImVec2 scrolling;
        ImVec2 canvas_min;
        ImVec2 canvas_max;
        float  zoom              = 0.f;
        u32    index_version     = 0;
        u32    selection_version = 0;
    };

    struct coarse_rect {
        ImVec2 top_left;
        u32    node     = 0;
        u32    cell     = 0;
        bool   selected = false;
    };

    /// Asks the renderer to destroy the texture: it is freed once the renderer
    /// released it.
    struct texture_retirer {
        void operator()(ImTextureData* texture) const noexcept;
    };

    static bool same(const coarse_key& a, const coarse_key& b) noexcept
    {
        const auto eq = [](const ImVec2 u, const ImVec2 v) noexcept {
            return u.x == v.x and u.y == v.y;
        };

        return eq(a.scrolling, b.scrolling) and
               eq(a.canvas_min, b.canvas_min) and
               eq(a.canvas_max, b.canvas_max) and a.zoom == b.zoom and
               a.index_version == b.index_version and
               a.selection_version == b.selection_version;
    }

    coarse_key          m_coarse_key;
    vector<coarse_rect> m_coarse_rects;
    vector<ImU32>       m_coarse_colors;
    bool                m_coarse_valid      = false;

    std::unique_ptr<ImTextureData, texture_retirer> m_overview;
    u32                 m_index_version     = 0;
    u32                 m_selection_version = 0;

    /// The cells of the index holding the links that may cross the viewport.
    cell_range             m_link_cells{};
    bool                   m_positions_moving = false;
    bool                   m_moving           = false;

    template<graph_adapter A>
    void build_index(A& adapter) noexcept;

    /// The cells of the world rectangle [@a min, @a max], clamped to the grid.
    cell_range index_cells(ImVec2 min, ImVec2 max) const noexcept;

    /// @return true if the nodes and links of the viewport come from the index.
    template<graph_adapter A>
    bool query_index(A& adapter) noexcept;

    enum class placement : u8 { none, grid, force };

    placement m_placement        = placement::none;
    u32       m_force_iterations = 0;
    u32       m_force_total      = 0;

    camera<ImVec2> m_camera;
    rect<ImVec2>   m_canvas;
    layout         m_layout;

    std::optional<u32> m_hovered_node;
    std::optional<u32> m_hovered_link;
    std::optional<pin> m_hovered_input;
    std::optional<pin> m_hovered_output;
    float              m_hovered_link_distance = 0.f;

    drag_type m_drag = drag_type::none;
    pin       m_drag_pin;
    bool      m_drag_from_output = false;
    bool      m_drag_moved       = false;
    ImVec2    m_drag_start;

    float m_saved_work_max_x    = 0.f;
    float m_saved_content_max_x = 0.f;

    std::optional<look_at_request> m_look_at;

    /// The zoom showing the whole graph at the last fit.
    float m_fit_zoom = 1.f;

    float lowest_zoom() const noexcept
    {
        return std::min(min_zoom, m_fit_zoom);
    }

    bool m_fit_requested      = true;
    bool m_background_hovered = false;
    bool m_minimap_hovered    = false;
    bool m_mouse_enabled      = false;
};

template<graph_adapter A>
events editor::show(const char* str_id, A& adapter) noexcept
{
    events ev;

    // A move signaled during the previous frame, by the adapter or by a drag.
    m_moving = std::exchange(m_positions_moving, false);

    if (begin_canvas(str_id, adapter.node_count())) {
        if (m_placement == placement::grid) {
            grid_layout(adapter);
            positions_changed();
            m_placement     = placement::none;
            m_fit_requested = true;
            ev.nodes_moved  = true;
        } else if (m_placement == placement::force) {
            positions_changed();
            if (force_layout(adapter)) {
                m_placement    = placement::none;
                ev.nodes_moved = true;
            }
            m_fit_requested = true;
        }

        if (m_fit_requested) {
            fit(adapter);
            m_fit_requested = false;
        }

        if (m_look_at) {
            m_camera.zoom        = std::clamp(m_look_at->zoom, lowest_zoom(),
                                              max_zoom);
            m_camera.scrolling.x = (m_canvas.max.x - m_canvas.min.x) * 0.5f -
                                   m_look_at->world.x * m_camera.zoom;
            m_camera.scrolling.y = (m_canvas.max.y - m_canvas.min.y) * 0.5f -
                                   m_look_at->world.y * m_camera.zoom;
            m_look_at.reset();
        }

        draw_grid();

        const auto node_count = adapter.node_count();
        m_visible.clear();
        m_coarse     = false;
        m_index_used = query_index(adapter);
        if (not m_index_used)
            for (u32 i = 0; i != node_count; ++i)
                if (is_visible(adapter, i))
                    m_visible.push_back(i);

        const auto visible_nodes = m_coarse
                                     ? m_coarse_nodes
                                     : static_cast<u32>(m_visible.size());

        m_links_hidden = false;
        if constexpr (requires { adapter.link_count(); }) {
            const auto visible_links = static_cast<double>(
                                         adapter.link_count()) *
                                       static_cast<double>(visible_nodes) /
                                       static_cast<double>(
                                         std::max(node_count, u32{ 1 }));
            m_links_hidden = visible_links >
                             static_cast<double>(max_visible_links);
        }

        if (not m_links_hidden)
            draw_links(adapter);

        m_cells_columns = static_cast<u32>(
          (m_canvas.max.x - m_canvas.min.x) / cell_pixels + 1.f);
        m_cells_rows = static_cast<u32>(
          (m_canvas.max.y - m_canvas.min.y) / cell_pixels + 1.f);
        m_cells.resize(static_cast<sz>(m_cells_columns) * m_cells_rows);
        std::ranges::fill(m_cells, u8{ 0 });

        if (m_coarse) {
            draw_coarse(adapter);
            if (m_mouse_enabled)
                hover_coarse(adapter);
        }

        // The selected nodes are drawn last to stay over the others.
        for (const auto i : m_visible)
            if (not is_selected(i))
                draw_node(adapter, i);

        for (const auto i : m_visible)
            if (is_selected(i))
                draw_node(adapter, i);

        if (show_minimap)
            draw_minimap(adapter);

        handle_mouse(adapter, ev);
        end_canvas(ev);
    }

    return ev;
}

template<graph_adapter A>
void editor::fit(A& adapter) noexcept
{
    const auto n = adapter.node_count();
    if (n == 0)
        return;

    auto r = rect<ImVec2>{ adapter.position(0), adapter.position(0) };
    for (u32 i = 0; i != n; ++i) {
        const auto p = adapter.position(i);
        const auto s = extent(adapter, i);

        r.min.x = std::min(r.min.x, p.x);
        r.min.y = std::min(r.min.y, p.y);
        r.max.x = std::max(r.max.x, p.x + s.x);
        r.max.y = std::max(r.max.y, p.y + s.y);
    }

    const auto w        = std::max(r.max.x - r.min.x, 1.f);
    const auto h        = std::max(r.max.y - r.min.y, 1.f);
    const auto canvas_w = m_canvas.max.x - m_canvas.min.x;
    const auto canvas_h = m_canvas.max.y - m_canvas.min.y;

    m_fit_zoom           = std::min(canvas_w / w, canvas_h / h) * 0.9f;
    m_camera.zoom        = std::clamp(m_fit_zoom, lowest_zoom(), max_zoom);
    m_camera.scrolling.x = canvas_w * 0.5f -
                           (r.min.x + w * 0.5f) * m_camera.zoom;
    m_camera.scrolling.y = canvas_h * 0.5f -
                           (r.min.y + h * 0.5f) * m_camera.zoom;
}

template<graph_adapter A>
void editor::grid_layout(A& adapter) noexcept
{
    const auto n     = adapter.node_count();
    auto       cell  = ImVec2(0.f, 0.f);
    u32        count = 0;

    for (u32 i = 0; i != n; ++i) {
        if (layout_column(adapter, i) == 0) {
            const auto e = extent(adapter, i);
            cell.x       = std::max(cell.x, e.x);
            cell.y       = std::max(cell.y, e.y);
            ++count;
        }
    }

    // Half of the largest node separates two cells.
    cell.x *= 1.5f;
    cell.y *= 1.5f;

    const auto columns = grid_columns(count);
    auto       left    = 0.f;
    u32        index   = 0;

    for (u32 i = 0; i != n; ++i) {
        if (layout_column(adapter, i) == 0)
            adapter.position(i) = grid_position(index++, columns, cell);
        else if (layout_column(adapter, i) < 0)
            left = std::max(left, extent(adapter, i).x * 1.5f);
    }

    const auto right = static_cast<float>(columns) * cell.x;
    auto       y_l   = 0.f;
    auto       y_r   = 0.f;

    for (u32 i = 0; i != n; ++i) {
        const auto column = layout_column(adapter, i);
        if (column == 0)
            continue;

        const auto e = extent(adapter, i);
        auto&      y = column < 0 ? y_l : y_r;

        adapter.position(i) = ImVec2(column < 0 ? -left : right, y);
        y += e.y * 1.5f;
    }
}

template<graph_adapter A>
bool editor::force_layout(A& adapter) noexcept
{
    namespace sc = std::chrono;

    const auto n = adapter.node_count();
    if (n < 2 or m_force_iterations == 0)
        return true;

    m_layout_centers.resize(n);
    m_layout_moves.resize(n);

    auto mean = 0.f;
    for (u32 i = 0; i != n; ++i) {
        const auto p        = adapter.position(i);
        const auto e        = extent(adapter, i);
        m_layout_centers[i] = ImVec2(p.x + e.x * 0.5f, p.y + e.y * 0.5f);
        mean += std::max(e.x, e.y);
    }

    // The ideal distance between two linked nodes leaves half a node between
    // them.
    const auto k = 1.5f * mean / static_cast<float>(n);

    const auto edges = [&](auto&& fn) noexcept {
        adapter.for_each_link(
          [&](const u32 out, const u32 /*out_port*/, const u32 in,
              const u32 /*in_port*/) noexcept { fn(out, in); });
    };

    // The iterations of a frame fit in a budget to keep the interface fluid
    // with large graphs.
    const auto start  = sc::steady_clock::now();
    const auto budget = sc::milliseconds{ 8 };
    auto       stable = false;

    while (m_force_iterations > 0 and not stable and
           sc::steady_clock::now() - start < budget) {
        const auto temperature = k * static_cast<float>(m_force_iterations) /
                                 static_cast<float>(m_force_total);

        stable = force_directed_step(std::span<ImVec2>(m_layout_centers),
                                     std::span<ImVec2>(m_layout_moves), edges,
                                     k, temperature) < k * 1e-3f;
        --m_force_iterations;
    }

    for (u32 i = 0; i != n; ++i) {
        const auto e        = extent(adapter, i);
        adapter.position(i) = ImVec2(m_layout_centers[i].x - e.x * 0.5f,
                                     m_layout_centers[i].y - e.y * 0.5f);
    }

    if (stable)
        m_force_iterations = 0;

    return m_force_iterations == 0;
}

template<graph_adapter A>
void editor::draw_links(A& adapter) noexcept
{
    const auto mouse    = ImGui::GetIO().MousePos;
    const auto tangent  = 50.f * m_camera.zoom;
    const auto directed = is_directed(adapter);

    m_hovered_link.reset();
    m_hovered_link_distance = 6.f;

    const auto draw = [&](const u32 index, const u32 out_node,
                          const u32 out_port, const u32 in_node,
                          const u32 in_port) noexcept {
        const auto selected = is_link_selected(index);
        const auto out_size = compact_size(adapter, out_node);
        const auto in_size  = compact_size(adapter, in_node);

        if (out_size or in_size) {
            const auto from = out_size
                                ? center(adapter, out_node)
                                : output_pin(
                                    m_camera.to_screen(
                                      m_canvas.min, adapter.position(out_node)),
                                    out_node, adapter.input_count(out_node),
                                    out_port);
            const auto to   = in_size ? center(adapter, in_node)
                                      : input_pin(m_camera.to_screen(
                                                  m_canvas.min,
                                                  adapter.position(in_node)),
                                                  in_port);

            if (not overlaps(make_rect(from, to), m_canvas))
                return;

            const auto gap = directed and in_size
                               ? *in_size * m_camera.zoom * 0.5f
                               : -1.f;
            draw_straight_link(from, to, selected, gap);

            if (m_mouse_enabled) {
                if (const auto d = distance_to_segment(mouse, from, to);
                    d < m_hovered_link_distance) {
                    m_hovered_link_distance = d;
                    m_hovered_link          = index;
                }
            }

            return;
        }

        const auto from = output_pin(
          m_camera.to_screen(m_canvas.min, adapter.position(out_node)),
          out_node, adapter.input_count(out_node), out_port);
        const auto to = input_pin(
          m_camera.to_screen(m_canvas.min, adapter.position(in_node)), in_port);

        // A curve of a few pixels is a segment: its tessellation only costs.
        if (tangent < 2.f * cell_pixels) {
            if (not overlaps(make_rect(from, to), m_canvas))
                return;

            if (std::abs(from.x - to.x) >= 1.f or
                std::abs(from.y - to.y) >= 1.f)
                draw_straight_link(from, to, selected, -1.f);

            return;
        }

        const auto b = make_link_bezier(from, to, tangent);

        if (not overlaps(bounds(b), m_canvas))
            return;

        draw_link(b, selected);

        if (m_mouse_enabled and contains(bounds(b), mouse)) {
            if (const auto d = distance_to(b, mouse);
                d < m_hovered_link_distance) {
                m_hovered_link_distance = d;
                m_hovered_link          = index;
            }
        }
    };

    if (m_index_used) {
        const auto draw_index = [&](const u32 index) noexcept {
            const auto& l = m_link_ends[index];
            draw(index, l.out_node, l.out_port, l.in_node, l.in_port);
        };

        const auto& r = m_link_cells;
        for (auto y = r.y0; y <= r.y1; ++y)
            for (auto x = r.x0; x <= r.x1; ++x) {
                const auto c = y * m_index_columns + x;
                for (auto i = m_index_link_start[c];
                     i != m_index_link_start[c + 1]; ++i)
                    draw_index(m_index_links[i]);
            }

        for (const auto l : m_long_links)
            draw_index(l);
    } else {
        u32 link = 0;
        adapter.for_each_link([&](const u32 out_node, const u32 out_port,
                                  const u32 in_node,
                                  const u32 in_port) noexcept {
            draw(link++, out_node, out_port, in_node, in_port);
        });
    }
}

template<graph_adapter A>
void editor::build_index(A& adapter) noexcept
{
    const auto n = adapter.node_count();

    m_index_dirty      = false;
    m_index_node_count = n;
    ++m_index_version;
    m_index_extent     = ImVec2(0.f, 0.f);

    constexpr auto inf   = std::numeric_limits<float>::infinity();
    auto           world = rect<ImVec2>{ ImVec2(inf, inf), ImVec2(-inf, -inf) };
    for (u32 i = 0; i != n; ++i) {
        const auto p   = adapter.position(i);
        const auto e   = extent(adapter, i);
        world.min      = ImVec2(std::min(world.min.x, p.x),
                                std::min(world.min.y, p.y));
        world.max      = ImVec2(std::max(world.max.x, p.x),
                                std::max(world.max.y, p.y));
        m_index_extent = ImVec2(std::max(m_index_extent.x, e.x),
                                std::max(m_index_extent.y, e.y));
    }

    // About four nodes by cell on a uniform graph.
    const auto w      = std::max(world.max.x - world.min.x, 1.f);
    const auto h      = std::max(world.max.y - world.min.y, 1.f);
    const auto target = std::max(static_cast<float>(n) / 4.f, 1.f);
    m_index_cell      = std::max(std::sqrt(w * h / target), 1.f);
    m_index_columns = static_cast<u32>(std::min(w / m_index_cell, 4096.f)) + 1u;
    m_index_rows    = static_cast<u32>(std::min(h / m_index_cell, 4096.f)) + 1u;
    m_index_cell    = std::max(w / static_cast<float>(m_index_columns),
                               h / static_cast<float>(m_index_rows));
    m_index_world   = world;

    const auto cells   = m_index_columns * m_index_rows;
    const auto cell_of = [&](const u32 node) noexcept {
        const auto p = adapter.position(node);
        const auto c = index_cells(p, p);
        return c.y0 * m_index_columns + c.x0;
    };

    // Two counting sorts: the cells keep their items contiguous.
    const auto bucket = [&](vector<u32>& start, vector<u32>& items,
                            const u32 count, auto&& cell_of_item) noexcept {
        start.resize(cells + 1u);
        std::ranges::fill(start, 0u);
        for (u32 i = 0; i != count; ++i)
            if (const auto c = cell_of_item(i); c < cells)
                ++start[c + 1u];
        for (u32 c = 0; c != cells; ++c)
            start[c + 1u] += start[c];

        items.resize(start[cells]);
        for (u32 i = 0; i != count; ++i)
            if (const auto c = cell_of_item(i); c < cells)
                items[start[c]++] = i;
        for (u32 c = cells; c != 0u; --c)
            start[c] = start[c - 1u];
        start[0] = 0u;
    };

    bucket(m_index_node_start, m_index_nodes, n, cell_of);

    m_link_ends.clear();
    adapter.for_each_link([&](const u32 out_node, const u32 out_port,
                              const u32 in_node, const u32 in_port) noexcept {
        m_link_ends.push_back(
          link_ends{ out_node, out_port, in_node, in_port });
    });
    m_index_link_count = static_cast<u32>(m_link_ends.size());

    const auto long_distance = index_long_cells * m_index_cell;
    const auto distance      = [&](const link_ends& l) noexcept {
        const auto a = adapter.position(l.out_node);
        const auto b = adapter.position(l.in_node);
        return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y));
    };

    m_long_links.clear();
    m_index_reach = 0.f;
    for (u32 i = 0; i != m_index_link_count; ++i) {
        if (const auto d = distance(m_link_ends[i]); d > long_distance)
            m_long_links.push_back(i);
        else
            m_index_reach = std::max(m_index_reach, d);
    }

    bucket(m_index_link_start, m_index_links, m_index_link_count,
           [&](const u32 i) noexcept {
               const auto& l = m_link_ends[i];
               return distance(l) > long_distance ? cells : cell_of(l.out_node);
           });
}

template<graph_adapter A>
bool editor::query_index(A& adapter) noexcept
{
    const auto n = adapter.node_count();
    if (not(read_only or indexed) or n < index_min_nodes)
        return false;

    if constexpr (requires { adapter.link_count(); }) {
        if (adapter.link_count() != m_index_link_count)
            m_index_dirty = true;
    }

    if (m_index_dirty or n != m_index_node_count) {
        // A drag moves the nodes at each frame: the index is built once at its
        // end.
        if (m_drag == drag_type::nodes or m_moving)
            return false;

        build_index(adapter);
    }

    const auto view_min = to_world(m_canvas.min);
    const auto view_max = to_world(m_canvas.max);

    // A node is stored by its top-left corner: the nodes starting up to one
    // extent before the viewport may overlap it.
    const auto nodes = index_cells(
      ImVec2(view_min.x - m_index_extent.x, view_min.y - m_index_extent.y),
      view_max);

    // When every node is smaller than a pixel cell, the cells of the index
    // are drawn without the list of the visible nodes.
    m_coarse = m_index_extent.x * m_camera.zoom < cell_pixels and
               m_index_extent.y * m_camera.zoom < cell_pixels;

    if (m_coarse) {
        m_coarse_cells = nodes;
        m_coarse_nodes = 0;
        for (auto y = nodes.y0; y <= nodes.y1; ++y) {
            const auto row = y * m_index_columns;
            m_coarse_nodes += m_index_node_start[row + nodes.x1 + 1u] -
                              m_index_node_start[row + nodes.x0];
        }
    } else {
        // Over a quarter of the grid, the sort of the visible nodes would cost
        // more than the walk of the whole graph.
        const auto area = static_cast<u64>(nodes.x1 - nodes.x0 + 1u) *
                          (nodes.y1 - nodes.y0 + 1u);
        if (area * 4u > static_cast<u64>(m_index_columns) * m_index_rows)
            return false;

        for (auto y = nodes.y0; y <= nodes.y1; ++y)
            for (auto x = nodes.x0; x <= nodes.x1; ++x) {
                const auto c = y * m_index_columns + x;
                for (auto i = m_index_node_start[c];
                     i != m_index_node_start[c + 1]; ++i)
                    if (is_visible(adapter, m_index_nodes[i]))
                        m_visible.push_back(m_index_nodes[i]);
            }

        // The drawing order of the nodes stays the order of the graph.
        std::ranges::sort(m_visible);
    }

    // A short link stays in the rectangle of its two nodes, widened by the
    // tangents of its curve.
    const auto margin_x = m_index_reach + m_index_extent.x + link_tangent;
    const auto margin_y = m_index_reach + m_index_extent.y;
    m_link_cells        = index_cells(
      ImVec2(view_min.x - margin_x, view_min.y - margin_y),
      ImVec2(view_max.x + margin_x, view_max.y + margin_y));

    return true;
}

template<graph_adapter A>
void editor::draw_tiny_node(A&           adapter,
                            const u32    node,
                            const ImVec2 top_left) noexcept
{
    // Under a pixel cell, one rectangle by cell draws all the nodes it holds.
    const auto selected = is_selected(node);
    if (mark_cell(top_left, selected) == no_cell)
        return;

    ImGui::GetWindowDrawList()->AddRectFilled(
      top_left, ImVec2(top_left.x + cell_pixels, top_left.y + cell_pixels),
      selected ? ImGui::GetColorU32(ImGuiCol_ButtonActive)
               : title_color(adapter, node, false));
}

template<graph_adapter A>
void editor::draw_coarse(A& adapter) noexcept
{
    // An index cell inside a pixel cell is drawn by its first node, and by its
    // selected nodes: the others would mark the same pixel cell.
    const auto  one_per_cell = m_index_cell * m_camera.zoom <= cell_pixels;
    const auto& r            = m_coarse_cells;

    const auto key = coarse_key{ .scrolling         = m_camera.scrolling,
                                 .canvas_min        = m_canvas.min,
                                 .canvas_max        = m_canvas.max,
                                 .zoom              = m_camera.zoom,
                                 .index_version     = m_index_version,
                                 .selection_version = m_selection_version };

    // A still view draws the rectangles of the previous walk: the walk reads
    // the position of every node, millions for a flat simulation. The colors
    // are read again, they follow the observations.
    const auto walked = not m_coarse_valid or not same(key, m_coarse_key);
    if (walked) {
        m_coarse_rects.clear();

        for (auto y = r.y0; y <= r.y1; ++y)
            for (auto x = r.x0; x <= r.x1; ++x) {
                const auto c     = y * m_index_columns + x;
                const auto begin = m_index_node_start[c];
                const auto end   = m_index_node_start[c + 1];

                for (auto i = begin; i != end; ++i) {
                    const auto node     = m_index_nodes[i];
                    const auto selected = is_selected(node);
                    if (one_per_cell and i != begin and not selected)
                        continue;

                    const auto p = m_camera.to_screen(m_canvas.min,
                                                      adapter.position(node));
                    if (const auto cell = mark_cell(p, selected);
                        cell != no_cell)
                        m_coarse_rects.push_back(
                          coarse_rect{ p, node, cell, selected });
                }
            }

        m_coarse_key   = key;
        m_coarse_valid = true;
    }

    const auto selected_color = ImGui::GetColorU32(ImGuiCol_ButtonActive);
    m_coarse_colors.resize(m_coarse_rects.size());
    for (sz i = 0, e = m_coarse_rects.size(); i != e; ++i) {
        const auto& rc     = m_coarse_rects[i];
        m_coarse_colors[i] = rc.selected ? selected_color
                                         : title_color(adapter, rc.node, false);
    }

    draw_overview(walked);
}

template<graph_adapter A>
void editor::hover_coarse(A& adapter) noexcept
{
    const auto mouse = ImGui::GetIO().MousePos;
    const auto world = to_world(mouse);
    const auto cells = index_cells(
      ImVec2(world.x - m_index_extent.x, world.y - m_index_extent.y), world);

    for (auto y = cells.y0; y <= cells.y1; ++y)
        for (auto x = cells.x0; x <= cells.x1; ++x) {
            const auto c = y * m_index_columns + x;
            for (auto i = m_index_node_start[c]; i != m_index_node_start[c + 1];
                 ++i) {
                const auto node = m_index_nodes[i];
                const auto p    = m_camera.to_screen(m_canvas.min,
                                                     adapter.position(node));
                const auto s    = extent(adapter, node);
                const auto q = ImVec2(p.x + std::max(s.x * m_camera.zoom, 1.f),
                                      p.y + std::max(s.y * m_camera.zoom, 1.f));

                // The last node drawn is over the others.
                if (contains(rect<ImVec2>{ p, q }, mouse) and
                    (not m_hovered_node or node > *m_hovered_node))
                    m_hovered_node = node;
            }
        }
}

template<graph_adapter A>
void editor::draw_compact_node(A&          adapter,
                               const u32   node,
                               const float size) noexcept
{
    auto*      dl       = ImGui::GetWindowDrawList();
    const auto selected = is_selected(node);
    const auto p = m_camera.to_screen(m_canvas.min, adapter.position(node));
    const auto w = std::max(size * m_camera.zoom, 3.f);
    const auto q = ImVec2(p.x + w, p.y + w);

    auto color = ImGui::GetColorU32(selected ? ImGuiCol_TitleBgActive
                                             : ImGuiCol_TitleBg);
    if constexpr (requires { adapter.title_color(node, selected); })
        color = adapter.title_color(node, selected);

    dl->AddRectFilled(p, q, color);
    if (selected)
        dl->AddRect(p, q, ImGui::GetColorU32(ImGuiCol_ButtonActive), 0.f, 0,
                    2.f);

    const auto title = std::string_view(adapter.title(node));
    const auto text  = ImGui::CalcTextSize(title.data(),
                                           title.data() + title.size());

    if (text.x + 4.f < w and text.y < w)
        dl->AddText(
          ImVec2(p.x + (w - text.x) * 0.5f, p.y + (w - text.y) * 0.5f),
          ImGui::GetColorU32(ImGuiCol_Text), title.data(),
          title.data() + title.size());

    if (m_mouse_enabled and
        contains(rect<ImVec2>{ p, q }, ImGui::GetIO().MousePos))
        m_hovered_node = node;
}

template<graph_adapter A>
ImU32 editor::title_color(A&         adapter,
                          const u32  node,
                          const bool selected) const noexcept
{
    if constexpr (requires { adapter.title_color(node, selected); })
        return adapter.title_color(node, selected);
    else
        return ImGui::GetColorU32(selected ? ImGuiCol_TitleBgActive
                                           : ImGuiCol_TitleBg);
}

template<graph_adapter A>
void editor::draw_node(A& adapter, const u32 node) noexcept
{
    const auto node_selected = is_selected(node);
    const auto top_left      = m_camera.to_screen(m_canvas.min,
                                                  adapter.position(node));
    const auto world_size    = extent(adapter, node);
    const auto screen        = ImVec2(world_size.x * m_camera.zoom,
                                      world_size.y * m_camera.zoom);
    const auto bottom_right  = ImVec2(top_left.x + screen.x,
                                      top_left.y + screen.y);

    if (m_mouse_enabled and
        contains(rect<ImVec2>{ top_left,
                               ImVec2(top_left.x + std::max(screen.x, 1.f),
                                      top_left.y + std::max(screen.y, 1.f)) },
                 ImGui::GetIO().MousePos))
        m_hovered_node = node;

    if (screen.x < cell_pixels and screen.y < cell_pixels) {
        draw_tiny_node(adapter, node, top_left);
        return;
    }

    // Under the height of two lines of text, the ports and the title are
    // unreadable: a rectangle of the title color.
    if (screen.y < ImGui::GetFontSize() * 2.f) {
        auto* dl = ImGui::GetWindowDrawList();
        dl->AddRectFilled(top_left, bottom_right,
                          title_color(adapter, node, node_selected));
        if (node_selected)
            dl->AddRect(top_left, bottom_right,
                        ImGui::GetColorU32(ImGuiCol_ButtonActive), 0.f, 0, 2.f);
        return;
    }

    if (const auto size = compact_size(adapter, node)) {
        draw_compact_node(adapter, node, *size);
        return;
    }

    auto*      dl      = ImGui::GetWindowDrawList();
    const auto inputs  = adapter.input_count(node);
    const auto outputs = adapter.output_count(node);
    const auto zoom    = m_camera.zoom;
    const auto full    = zoom >= 0.99f;
    const auto p = m_camera.to_screen(m_canvas.min, adapter.position(node));
    const auto s = node_size(node, inputs, outputs);
    const auto q = ImVec2(p.x + s.x * zoom, p.y + s.y * zoom);
    const auto title_bottom = p.y + m_layout.title_height * zoom;
    const auto selected     = is_selected(node);
    const auto rounding     = 4.f * zoom;
    const auto mouse        = ImGui::GetIO().MousePos;

    dl->AddRectFilled(p, q, ImGui::GetColorU32(ImGuiCol_WindowBg), rounding);
    auto title_color = ImGui::GetColorU32(selected ? ImGuiCol_TitleBgActive
                                                   : ImGuiCol_TitleBg);
    if constexpr (requires { adapter.title_color(node, selected); })
        title_color = adapter.title_color(node, selected);

    dl->AddRectFilled(p, ImVec2(q.x, title_bottom), title_color, rounding,
                      ImDrawFlags_RoundCornersTop);
    dl->AddRect(
      p, q,
      ImGui::GetColorU32(selected ? ImGuiCol_ButtonActive : ImGuiCol_Border),
      rounding, 0, selected ? 2.f : 1.f);

    // Integer sizes only: each new size bakes a new set of glyphs.
    const auto font_size = std::floor(ImGui::GetFontSize() * zoom);
    const auto pad       = m_layout.padding * zoom;
    const auto title     = std::string_view(adapter.title(node));
    const auto text_col  = ImGui::GetColorU32(ImGuiCol_Text);
    auto width = ImGui::CalcTextSize(title.data(), title.data() + title.size())
                   .x;

    // Under this size the text is unreadable and only costs.
    const auto draw_text = font_size >= 6.f;

    if (draw_text)
        dl->AddText(ImGui::GetFont(), font_size,
                    ImVec2(p.x + pad, p.y + pad * 0.5f), text_col, title.data(),
                    title.data() + title.size());

    auto in_width = 0.f;
    for (u32 i = 0; i != inputs; ++i) {
        const auto c = input_pin(p, i);
        dl->AddCircleFilled(c, m_layout.pin_radius * zoom, text_col);

        if (m_mouse_enabled and
            std::abs(mouse.x - c.x) <= m_layout.row_height * zoom * 0.5f and
            std::abs(mouse.y - c.y) <= m_layout.row_height * zoom * 0.5f)
            m_hovered_input = pin{ node, i };

        if (full) {
            const auto name = std::string_view(adapter.input_name(node, i));
            dl->AddText(ImVec2(c.x + pad, c.y - ImGui::GetFontSize() * 0.5f),
                        text_col, name.data(), name.data() + name.size());
            in_width = std::max(
              in_width,
              ImGui::CalcTextSize(name.data(), name.data() + name.size()).x);
        }
    }

    auto out_width = 0.f;
    for (u32 i = 0; i != outputs; ++i) {
        const auto c = output_pin(p, node, inputs, i);
        dl->AddCircleFilled(c, m_layout.pin_radius * zoom, text_col);

        if (m_mouse_enabled and
            std::abs(mouse.x - c.x) <= m_layout.row_height * zoom * 0.5f and
            std::abs(mouse.y - c.y) <= m_layout.row_height * zoom * 0.5f)
            m_hovered_output = pin{ node, i };

        if (full) {
            const auto name = std::string_view(adapter.output_name(node, i));
            const auto
              w = ImGui::CalcTextSize(name.data(), name.data() + name.size()).x;
            dl->AddText(
              ImVec2(c.x - pad - w, c.y - ImGui::GetFontSize() * 0.5f),
              text_col, name.data(), name.data() + name.size());
            out_width = std::max(out_width, w);
        }
    }

    if (full) {
        width = std::max(width, in_width + out_width + pad);

        const auto limit = std::max(width, m_layout.content_width);
        begin_content(
          node,
          ImVec2(p.x + pad, title_bottom +
                              static_cast<float>(inputs) * m_layout.row_height),
          limit);
        adapter.content(node);
        const auto content = end_content();

        auto& cache = m_cache[node];
        cache.width = std::max(width, content.x) + 2.f * m_layout.padding;
        cache.content_height = content.y;

        // A node larger than the largest of the index may overlap the
        // viewport from a cell outside the query.
        const auto grown = node_size(node, inputs, outputs);
        if (grown.x > m_index_extent.x or grown.y > m_index_extent.y)
            m_index_dirty = true;
    }

    if (m_mouse_enabled and contains(rect<ImVec2>{ p, q }, mouse))
        m_hovered_node = node;
}

template<graph_adapter A>
void editor::handle_mouse(A& adapter, events& ev) noexcept
{
    const auto& io   = ImGui::GetIO();
    const auto  ctrl = io.KeyCtrl;

    // The canvas button loses the hover when a widget of a node is hovered or
    // active: the editor must not move or select when the user edits a value.
    const auto free_mouse = m_mouse_enabled and not m_minimap_hovered;

    m_background_hovered = free_mouse and not m_hovered_node and
                           not m_hovered_link and not m_hovered_input and
                           not m_hovered_output;

    // The same fit as the grids and the plots: the F key over the canvas or a
    // double click on its background.
    if ((m_background_hovered and
         ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) or
        (free_mouse and not io.WantTextInput and
         ImGui::IsKeyPressed(ImGuiKey_F, false)))
        m_fit_requested = true;

    // A right click on a link or a node selects it and opens its menu: the
    // right click on the background stays for the menu of the caller.
    if (free_mouse and not read_only and
        ImGui::IsMouseClicked(ImGuiMouseButton_Right)) {
        if (m_hovered_node) {
            if (not is_selected(*m_hovered_node))
                select_node(*m_hovered_node, false);
            ImGui::OpenPopup(item_menu_id);
        } else if (m_hovered_link) {
            if (not is_link_selected(*m_hovered_link))
                select_link(*m_hovered_link, false);
            ImGui::OpenPopup(item_menu_id);
        }
    }

    if (free_mouse and m_hovered_node and
        ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        ev.node_activated = *m_hovered_node;

    if (free_mouse and ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        if (not read_only and m_hovered_node and io.KeyShift and
            compact_size(adapter, *m_hovered_node)) {
            m_drag             = drag_type::link;
            m_drag_pin         = pin{ *m_hovered_node, 0 };
            m_drag_from_output = true;
        } else if (not read_only and m_hovered_output) {
            m_drag             = drag_type::link;
            m_drag_pin         = *m_hovered_output;
            m_drag_from_output = true;
        } else if (not read_only and m_hovered_input) {
            m_drag             = drag_type::link;
            m_drag_pin         = *m_hovered_input;
            m_drag_from_output = false;
        } else if (m_hovered_node) {
            if (not is_selected(*m_hovered_node) or ctrl)
                select_node(*m_hovered_node, ctrl);
            m_drag       = drag_type::nodes;
            m_drag_moved = false;
        } else if (m_hovered_link) {
            select_link(*m_hovered_link, ctrl);
        } else {
            if (not ctrl)
                clear_selection();
            m_drag       = drag_type::box;
            m_drag_start = io.MousePos;
        }
    }

    switch (m_drag) {
    case drag_type::none:
        break;

    case drag_type::nodes:
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            const auto dx = io.MouseDelta.x / m_camera.zoom;
            const auto dy = io.MouseDelta.y / m_camera.zoom;
            for (const auto node : m_selected_nodes) {
                auto& pos = adapter.position(node);
                pos.x += dx;
                pos.y += dy;
            }
            m_drag_moved = m_drag_moved or dx != 0.f or dy != 0.f;
            if (dx != 0.f or dy != 0.f)
                positions_moving();
        } else {
            ev.nodes_moved = ev.nodes_moved or m_drag_moved;
            m_drag         = drag_type::none;
            if (m_drag_moved)
                positions_changed();
        }
        break;

    case drag_type::box: {
        const auto box = make_rect(m_drag_start, io.MousePos);
        auto*      dl  = ImGui::GetWindowDrawList();
        dl->AddRectFilled(box.min, box.max,
                          ImGui::GetColorU32(ImGuiCol_DragDropTarget, 0.2f));
        dl->AddRect(box.min, box.max,
                    ImGui::GetColorU32(ImGuiCol_DragDropTarget));

        if (not ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            for (u32 i = 0, e = adapter.node_count(); i != e; ++i) {
                const auto p = m_camera.to_screen(m_canvas.min,
                                                  adapter.position(i));
                const auto s = extent(adapter, i);
                const auto r = rect<ImVec2>{ p, ImVec2(
                                                  p.x + s.x * m_camera.zoom,
                                                  p.y + s.y * m_camera.zoom) };

                if (overlaps(r, box) and not is_selected(i))
                    select_node(i, true);
            }
            m_drag = drag_type::none;
        }
    } break;

    case drag_type::link: {
        if (compact_size(adapter, m_drag_pin.node)) {
            draw_straight_link(center(adapter, m_drag_pin.node), io.MousePos,
                               true, -1.f);

            if (not ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
                if (m_hovered_node and *m_hovered_node != m_drag_pin.node and
                    compact_size(adapter, *m_hovered_node))
                    ev.link_created = link_request{ m_drag_pin,
                                                    pin{ *m_hovered_node, 0 } };

                m_drag = drag_type::none;
            }
            break;
        }

        const auto start   = m_drag_from_output
                               ? output_pin(m_camera.to_screen(
                                            m_canvas.min,
                                            adapter.position(m_drag_pin.node)),
                                            m_drag_pin.node,
                                            adapter.input_count(m_drag_pin.node),
                                            m_drag_pin.port)
                               : input_pin(m_camera.to_screen(
                                           m_canvas.min,
                                           adapter.position(m_drag_pin.node)),
                                           m_drag_pin.port);
        const auto tangent = 50.f * m_camera.zoom;

        draw_link(m_drag_from_output
                    ? make_link_bezier(start, io.MousePos, tangent)
                    : make_link_bezier(io.MousePos, start, tangent),
                  true);

        if (not ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            // A DEVS coupling never connects a model to itself.
            if (m_drag_from_output and m_hovered_input and
                m_hovered_input->node != m_drag_pin.node)
                ev.link_created = link_request{ m_drag_pin, *m_hovered_input };
            else if (not m_drag_from_output and m_hovered_output and
                     m_hovered_output->node != m_drag_pin.node)
                ev.link_created = link_request{ *m_hovered_output, m_drag_pin };

            m_drag = drag_type::none;
        }
    } break;
    }
}

template<graph_adapter A>
void editor::update_minimap(A& adapter) noexcept
{
    const auto n = adapter.node_count();

    auto world = rect<ImVec2>{ adapter.position(0), adapter.position(0) };
    for (u32 i = 0; i != n; ++i) {
        const auto p = adapter.position(i);
        const auto s = extent(adapter, i);
        world.min.x  = std::min(world.min.x, p.x);
        world.min.y  = std::min(world.min.y, p.y);
        world.max.x  = std::max(world.max.x, p.x + s.x);
        world.max.y  = std::max(world.max.y, p.y + s.y);
    }
    m_minimap_world = world;

    m_minimap_occupied.resize(minimap_cells * minimap_cells);
    std::ranges::fill(m_minimap_occupied, u8{ 0 });

    const auto cw = std::max(world.max.x - world.min.x, 1.f) /
                    static_cast<float>(minimap_cells);
    const auto ch = std::max(world.max.y - world.min.y, 1.f) /
                    static_cast<float>(minimap_cells);
    const auto to_cell = [](const float v, const float size) noexcept {
        return std::min(static_cast<u32>(std::max(v / size, 0.f)),
                        minimap_cells - 1u);
    };

    for (u32 i = 0; i != n; ++i) {
        const auto p = adapter.position(i);
        const auto s = extent(adapter, i);

        for (auto y  = to_cell(p.y - world.min.y, ch),
                  ye = to_cell(p.y + s.y - world.min.y, ch);
             y <= ye; ++y)
            for (auto x  = to_cell(p.x - world.min.x, cw),
                      xe = to_cell(p.x + s.x - world.min.x, cw);
                 x <= xe; ++x)
                m_minimap_occupied[y * minimap_cells + x] = 1;
    }

    m_minimap_dirty = false;
}

template<graph_adapter A>
void editor::draw_minimap(A& adapter) noexcept
{
    const auto n      = adapter.node_count();
    m_minimap_hovered = false;

    if (n == 0)
        return;

    // A large graph is summarized by the cells of a grid: its nodes would cost
    // a rectangle each at every frame.
    const auto exact = n <= minimap_exact_nodes;
    if (exact or (m_minimap_dirty and not m_moving))
        update_minimap(adapter);

    auto world = m_minimap_world;

    const auto canvas_w = m_canvas.max.x - m_canvas.min.x;
    const auto canvas_h = m_canvas.max.y - m_canvas.min.y;
    const auto map      = rect<ImVec2>{
        ImVec2(m_canvas.min.x + 8.f, m_canvas.max.y - canvas_h * 0.2f - 8.f),
        ImVec2(m_canvas.min.x + canvas_w * 0.2f + 8.f, m_canvas.max.y - 8.f)
    };

    // The viewport is part of the bounds: otherwise its rectangle overflows
    // the minimap when it is larger than the nodes or far from them.
    const auto view = rect<ImVec2>{ to_world(m_canvas.min),
                                    to_world(m_canvas.max) };
    world.min.x     = std::min(world.min.x, view.min.x);
    world.min.y     = std::min(world.min.y, view.min.y);
    world.max.x     = std::max(world.max.x, view.max.x);
    world.max.y     = std::max(world.max.y, view.max.y);

    const auto ww    = std::max(world.max.x - world.min.x, 1.f);
    const auto wh    = std::max(world.max.y - world.min.y, 1.f);
    const auto mw    = map.max.x - map.min.x;
    const auto mh    = map.max.y - map.min.y;
    const auto scale = std::min(mw / ww, mh / wh);

    // Centers the world in the minimap since the scale keeps its aspect.
    const auto offset = ImVec2(map.min.x + (mw - ww * scale) * 0.5f,
                               map.min.y + (mh - wh * scale) * 0.5f);
    const auto to_map = [&](const ImVec2 w) noexcept {
        return ImVec2(offset.x + (w.x - world.min.x) * scale,
                      offset.y + (w.y - world.min.y) * scale);
    };

    auto* dl = ImGui::GetWindowDrawList();
    dl->PushClipRect(map.min, map.max, true);
    dl->AddRectFilled(map.min, map.max,
                      ImGui::GetColorU32(ImGuiCol_WindowBg, 0.8f));

    if (exact) {
        for (u32 i = 0; i != n; ++i) {
            const auto p = adapter.position(i);
            const auto s = extent(adapter, i);
            dl->AddRectFilled(to_map(p), to_map(ImVec2(p.x + s.x, p.y + s.y)),
                              ImGui::GetColorU32(is_selected(i)
                                                   ? ImGuiCol_TitleBgActive
                                                   : ImGuiCol_TitleBg));
        }
    } else {
        const auto cell = ImVec2(
          std::max(m_minimap_world.max.x - m_minimap_world.min.x, 1.f) /
            static_cast<float>(minimap_cells),
          std::max(m_minimap_world.max.y - m_minimap_world.min.y, 1.f) /
            static_cast<float>(minimap_cells));
        const auto color = ImGui::GetColorU32(ImGuiCol_TitleBg);

        for (u32 y = 0; y != minimap_cells; ++y)
            for (u32 x = 0; x != minimap_cells; ++x)
                if (m_minimap_occupied[y * minimap_cells + x]) {
                    const auto w = ImVec2(
                      m_minimap_world.min.x + static_cast<float>(x) * cell.x,
                      m_minimap_world.min.y + static_cast<float>(y) * cell.y);
                    dl->AddRectFilled(
                      to_map(w), to_map(ImVec2(w.x + cell.x, w.y + cell.y)),
                      color);
                }

        for (const auto i : m_selected_nodes) {
            const auto p = adapter.position(i);
            const auto s = extent(adapter, i);
            dl->AddRectFilled(to_map(p), to_map(ImVec2(p.x + s.x, p.y + s.y)),
                              ImGui::GetColorU32(ImGuiCol_TitleBgActive));
        }
    }

    dl->AddRect(to_map(view.min), to_map(view.max),
                ImGui::GetColorU32(ImGuiCol_PlotLinesHovered));
    dl->PopClipRect();
    dl->AddRect(map.min, map.max, ImGui::GetColorU32(ImGuiCol_Border));

    const auto mouse  = ImGui::GetIO().MousePos;
    m_minimap_hovered = m_mouse_enabled and contains(map, mouse);

    if (m_minimap_hovered and ImGui::IsMouseDown(ImGuiMouseButton_Left) and
        m_drag == drag_type::none) {
        const auto target = ImVec2(world.min.x + (mouse.x - offset.x) / scale,
                                   world.min.y + (mouse.y - offset.y) / scale);
        m_camera.scrolling.x = canvas_w * 0.5f - target.x * m_camera.zoom;
        m_camera.scrolling.y = canvas_h * 0.5f - target.y * m_camera.zoom;
    }
}

} // namespace irt::node_editor

#endif
