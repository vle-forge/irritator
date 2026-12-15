// Copyright (c) 2023 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/error.hpp>
#include <irritator/format.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <utility>

namespace irt {

namespace {

using port_names   = grid_component::port_names;
using neighborhood = grid_component::neighborhood;

enum class direction : u8 { N, S, W, E, NW, NE, SW, SE };

struct offset {
    i32 dr;
    i32 dc;
};

constexpr std::array<offset, 8> square_offsets = { {
  { -1, 0 },
  { 1, 0 },
  { 0, -1 },
  { 0, 1 },
  { -1, -1 },
  { -1, 1 },
  { 1, -1 },
  { 1, 1 },
} };

constexpr std::array<direction, 8> opposites = { direction::S,  direction::N,
                                                 direction::E,  direction::W,
                                                 direction::SE, direction::SW,
                                                 direction::NE, direction::NW };

constexpr std::array<std::string_view, 8> cardinal_names = { "N",  "S",  "W",
                                                             "E",  "NW", "NE",
                                                             "SW", "SE" };

constexpr std::array<std::string_view, 8> offset_names = { "45", "65", "54",
                                                           "56", "44", "46",
                                                           "64", "66" };

constexpr std::array<direction, 4> four_directions = {
    direction::N, direction::S, direction::W, direction::E
};

constexpr std::array<direction, 8> eight_directions = {
    direction::N,  direction::S,  direction::W,  direction::E,
    direction::NW, direction::NE, direction::SW, direction::SE
};

constexpr std::array<direction, 6> six_directions = {
    direction::W,  direction::E,  direction::NW,
    direction::NE, direction::SW, direction::SE
};

constexpr auto directions(const neighborhood n) noexcept
  -> std::span<const direction>
{
    switch (n) {
    case neighborhood::four:
        return four_directions;
    case neighborhood::eight:
        return eight_directions;
    case neighborhood::six:
        return six_directions;
    }

    unreachable();
}

constexpr auto out_port_name(const port_names names, const direction d) noexcept
  -> std::string_view
{
    switch (names) {
    case port_names::single:
        return "out";
    case port_names::cardinal:
        return cardinal_names[ordinal(d)];
    case port_names::offset:
        return offset_names[ordinal(d)];
    }

    unreachable();
}

constexpr auto in_port_name(const port_names names, const direction d) noexcept
  -> std::string_view
{
    switch (names) {
    case port_names::single:
        return "in";
    case port_names::cardinal:
        return cardinal_names[ordinal(opposites[ordinal(d)])];
    case port_names::offset:
        return offset_names[ordinal(opposites[ordinal(d)])];
    }

    unreachable();
}

// The odd rows of a hexagonal grid are shifted half a cell to the east: their
// diagonal neighbors are one column further east than those of an even row.
constexpr auto neighbor_offset(const neighborhood n,
                               const direction    d,
                               const i32          row) noexcept -> offset
{
    auto o = square_offsets[ordinal(d)];

    if (n == neighborhood::six and o.dr != 0) {
        const bool odd  = (row & 1) != 0;
        const bool west = d == direction::NW or d == direction::SW;
        o.dc            = west ? (odd ? 0 : -1) : (odd ? 1 : 0);
    }

    return o;
}

struct cell {
    i32 row;
    i32 col;
};

/// @return The neighbor or nothing when it is outside the grid or the cell
/// itself, as in a wrapped grid of one row or column.
auto neighbor_of(const grid_component& grid,
                 const cell            from,
                 const direction       d) noexcept -> std::optional<cell>
{
    using wrap = grid_component::wrap;

    const auto o = neighbor_offset(grid.neighbors, d, from.row);
    auto       r = from.row + o.dr;
    auto       c = from.col + o.dc;

    if (r < 0 or r >= grid.row()) {
        if (not any_equal(grid.wrapping, wrap::vertical, wrap::torus))
            return std::nullopt;
        r = (r + grid.row()) % grid.row();
    }

    if (c < 0 or c >= grid.column()) {
        if (not any_equal(grid.wrapping, wrap::horizontal, wrap::torus))
            return std::nullopt;
        c = (c + grid.column()) % grid.column();
    }

    if (r == from.row and c == from.col)
        return std::nullopt;

    return cell{ r, c };
}

} // namespace
static auto build_grid_children(
  const grid_component&                        grid,
  const component_access&                      ids,
  data_array<grid_component::child, child_id>& cache,
  vector<name_str>& cache_names) noexcept -> vector<child_id>
{
    const auto children_nb = grid.cells_number();

    vector<child_id> ret;

    ret.resize(children_nb, undefined<child_id>());
    cache.reserve(children_nb);
    cache_names.resize(children_nb);

    for (int row = 0; row < grid.row(); ++row) {
        for (int col = 0; col < grid.column(); ++col) {
            const auto index    = grid.pos(row, col);
            const auto compo_id = grid.children()[index];

            if (ids.exists(compo_id)) {
                auto& ch        = cache.alloc(compo_id, row, col);
                auto  id        = cache.get_id(ch);
                cache_names[id] = grid.make_unique_name_id(row, col);
                ret[index]      = id;
            }
        }
    }

    return ret;
}

struct split_name {
    split_name(std::string_view str) noexcept
    {
        const auto pos = str.find_last_of('_');
        if (pos != std::string_view::npos and
            std::cmp_less(pos + 1, str.size())) {
            left  = str.substr(0, pos);
            right = str.substr(pos + 1);
        } else {
            left = str;
        }
    }

    std::string_view left;
    std::string_view right;
};

namespace {

struct port_pair {
    port_id src;
    port_id dst;
};

/// Most cells of a grid are the same component: the ports joining two
/// neighbors are searched once for each couple of components and direction.
class port_matcher
{
public:
    auto find(const component_access& ids,
              const component_id      src,
              const component_id      dst,
              const direction         d,
              const std::string_view  out,
              const std::string_view  in) noexcept
      -> std::optional<std::span<const port_pair>>
    {
        for (const auto& m : m_matches)
            if (m.src == src and m.dst == dst and m.dir == d)
                return pairs_of(m);

        const auto first = m_pairs.size();

        bool enough_memory = true;
        ids.components[src].y.template for_each<port_str>(
          [&](const auto sid, const auto& sname) noexcept {
              const split_name p_src(sname.sv());
              if (p_src.left != out)
                  return;

              ids.components[dst].x.template for_each<port_str>(
                [&](const auto did, const auto& dname) noexcept {
                    const split_name p_dst(dname.sv());
                    if (p_dst.left == in and p_src.right == p_dst.right and
                        not m_pairs.emplace_back(sid, did))
                        enough_memory = false;
                });
          });

        if (not enough_memory)
            return std::nullopt;

        const auto* m = m_matches.emplace_back(
          src, dst, d, static_cast<u32>(first),
          static_cast<u32>(m_pairs.size() - first));

        if (not m)
            return std::nullopt;

        return pairs_of(*m);
    }

private:
    struct match {
        component_id src;
        component_id dst;
        direction    dir;
        u32          first;
        u32          count;
    };

    auto pairs_of(const match& m) const noexcept -> std::span<const port_pair>
    {
        return std::span(m_pairs.data() + m.first, m.count);
    }

    vector<match>     m_matches;
    vector<port_pair> m_pairs;
};

/// Calls `fn(src, src_port, dst, dst_port)` for every connection between
/// neighbors. Two directions that reach the same cell with the same ports, as
/// in a wrapped grid of two rows, give one connection.
template<typename Function>
bool for_each_grid_connection(
  const grid_component&                              grid,
  const component_access&                            ids,
  const vector<child_id>&                            children,
  const data_array<grid_component::child, child_id>& cache,
  port_matcher&                                      matcher,
  Function&&                                         fn) noexcept
{
    struct visited {
        child_id         dst;
        std::string_view out;
        std::string_view in;
    };

    const auto dirs = directions(grid.neighbors);

    for (i32 row = 0; row < grid.row(); ++row) {
        for (i32 col = 0; col < grid.column(); ++col) {
            const auto src = children[grid.pos(row, col)];
            if (is_undefined(src))
                continue;

            std::array<visited, 8> seen;
            std::size_t            seen_nb = 0;

            for (const auto d : dirs) {
                const auto nb = neighbor_of(grid, cell{ row, col }, d);
                if (not nb)
                    continue;

                const auto dst = children[grid.pos(nb->row, nb->col)];
                if (is_undefined(dst))
                    continue;

                const auto out = out_port_name(grid.out_ports, d);
                const auto in  = in_port_name(grid.in_ports, d);

                const auto already = std::any_of(
                  seen.begin(), seen.begin() + seen_nb, [&](const auto& v) {
                      return v.dst == dst and v.out == out and v.in == in;
                  });
                if (already)
                    continue;

                seen[seen_nb++] = visited{ dst, out, in };

                const auto pairs = matcher.find(ids, cache.get(src).compo_id,
                                                cache.get(dst).compo_id, d, out,
                                                in);
                if (not pairs)
                    return false;

                for (const auto& p : *pairs)
                    fn(src, p.src, dst, p.dst);
            }
        }
    }

    return true;
}

} // namespace
name_str grid_component::make_unique_name_id(int row, int col) const noexcept
{
    debug::ensure(is_coord_valid(row, col));

    name_str ret;
    format(ret, "{},{}", row, col);

    return ret;
}

expected<input_connection_id> grid_component::connect_input(
  const port_id x,
  const i32     row,
  const i32     col,
  const port_id id) noexcept
{
    for (const auto& con : input_connections)
        if (x == con.x and row == con.row and col == con.col and id == con.id)
            return input_connections.get_id(con);

    if (not input_connections.can_alloc()) {
        const auto capacity = input_connections.capacity();
        const auto request  = capacity == 0 ? 8 : capacity * 2;

        input_connections.reserve(request);

        if (input_connections.capacity() == capacity)
            return make_error(
              modeling_errc::grid_input_connection_container_full);
    }

    return input_connections.get_id(input_connections.alloc(x, row, col, id));
}

expected<output_connection_id> grid_component::connect_output(
  const port_id y,
  const i32     row,
  const i32     col,
  const port_id id) noexcept
{
    for (const auto& con : output_connections)
        if (y == con.y and row == con.row and col == con.col and id == con.id)
            return output_connections.get_id(con);

    if (not output_connections.can_alloc()) {
        const auto capacity = output_connections.capacity();
        const auto request  = capacity == 0 ? 8 : capacity * 2;

        output_connections.reserve(request);

        if (output_connections.capacity() == capacity)
            return make_error(
              modeling_errc::grid_output_connection_container_full);
    }

    return output_connections.get_id(output_connections.alloc(y, row, col, id));
}

bool grid_component::is_layout_valid() const noexcept
{
    // The odd rows are shifted: a wrapped odd row would meet a shifted row.
    return neighbors != neighborhood::six or
           not(any_equal(port_names::offset, in_ports, out_ports) or
               (any_equal(wrapping, wrap::vertical, wrap::torus) and
                m_row % 2 != 0));
}

template<typename PortName>
static auto neighbor_ports(const neighborhood n, PortName&& port_name) noexcept
  -> small_vector<std::string_view, 8>
{
    small_vector<std::string_view, 8> ret;

    for (const auto d : directions(n)) {
        const auto name = port_name(d);
        if (std::ranges::find(ret, name) == ret.end())
            ret.emplace_back(name);
    }

    return ret;
}

small_vector<std::string_view, 8> grid_component::neighbor_output_ports()
  const noexcept
{
    return neighbor_ports(neighbors, [&](const direction d) noexcept {
        return out_port_name(out_ports, d);
    });
}

small_vector<std::string_view, 8> grid_component::neighbor_input_ports()
  const noexcept
{
    return neighbor_ports(neighbors, [&](const direction d) noexcept {
        return in_port_name(in_ports, d);
    });
}

// Freeing invalidates the iteration: the search restarts after each removal,
// the grid connections are few.
template<typename Connections>
static void remove_outside_connections(const grid_component& grid,
                                       Connections& connections) noexcept
{
    for (bool removed = true; removed;) {
        removed = false;
        for (auto& con : connections) {
            if (not grid.is_coord_valid(con.row, con.col)) {
                connections.free(con);
                removed = true;
                break;
            }
        }
    }
}

void add_component_use(vector<component_use>& uses,
                       const component_id     id,
                       const i32              delta) noexcept
{
    if (is_undefined(id) or delta == 0)
        return;

    const auto it = std::ranges::find_if(
      uses, [id](const auto& u) noexcept { return u.id == id; });

    if (it == uses.end()) {
        if (delta > 0)
            uses.emplace_back(component_use{ .id = id, .count = delta });
    } else if (it->count += delta; it->count <= 0) {
        uses.swap_pop_back(it);
    }
}

void grid_component::count_uses() noexcept
{
    m_uses.clear();

    for (const auto id : m_children)
        add_component_use(m_uses, id, 1);
}

void grid_component::set_child(const i32 pos, const component_id id) noexcept
{
    debug::ensure(0 <= pos and std::cmp_less(pos, m_children.size()));

    auto& child = m_children[pos];
    if (child == id)
        return;

    add_component_use(m_uses, child, -1);
    add_component_use(m_uses, id, 1);
    child = id;
}

void grid_component::fill(const component_id id) noexcept
{
    std::fill_n(m_children.data(), m_children.size(), id);

    m_uses.clear();
    add_component_use(m_uses, id, static_cast<i32>(m_children.size()));
}

void grid_component::reshape(const slimit       rows,
                             const slimit       cols,
                             const component_id fill) noexcept
{
    vector<component_id> children(rows.value() * cols.value(), fill);

    for (i32 c = 0, ce = std::min(m_column, cols.value()); c < ce; ++c)
        for (i32 r = 0, re = std::min(m_row, rows.value()); r < re; ++r)
            children[c * rows.value() + r] = m_children[pos(r, c)];

    m_row      = rows.value();
    m_column   = cols.value();
    m_children = std::move(children);
    count_uses();

    remove_outside_connections(*this, input_connections);
    remove_outside_connections(*this, output_connections);
}

expected<void> grid_component::build_cache(
  const component_access&                      ids,
  data_array<grid_component::child, child_id>& cache,
  data_array<connection, connection_id>&       cache_connections,
  vector<name_str>&                            cache_names) const noexcept
{
    cache.clear();
    cache_connections.clear();
    cache_names.clear();

    if (not is_layout_valid())
        return make_error(modeling_errc::grid_hexagon_error);

    const auto children = this->cells_number();

    cache.reserve(children);
    if (not cache.can_alloc(children))
        return make_error(modeling_errc::grid_children_container_full);

    const auto vec = build_grid_children(*this, ids, cache, cache_names);

    port_matcher matcher;
    i64          connections = 0;
    if (not for_each_grid_connection(
          *this, ids, vec, cache, matcher,
          [&](auto, auto, auto, auto) { ++connections; }))
        return make_error(modeling_errc::grid_connection_container_full);

    cache_connections.reserve(connections);
    if (not cache_connections.can_alloc(connections))
        return make_error(modeling_errc::grid_connection_container_full);

    for_each_grid_connection(
      *this, ids, vec, cache, matcher,
      [&](const child_id src, const port_id src_port, const child_id dst,
          const port_id dst_port) noexcept {
          cache_connections.alloc(src, src_port, dst, dst_port);
      });

    return success();
}

} // namespace irt
