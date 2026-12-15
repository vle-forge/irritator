// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "random-graph.hpp"

#include <irritator/format.hpp>

#include <cmath>
#include <random>

namespace irt {

static expected<void> alloc_nodes(graph&             g,
                                  const component_id compo_id,
                                  const int          n) noexcept
{
    g.clear();

    if (const auto r = g.reserve(n, n * 8); r.has_error())
        return r.error();

    // The dot writer names the vertices: an empty name breaks the file.
    for (auto i = 0; i < n; ++i) {
        const auto id         = g.nodes.alloc();
        g.node_names[id]      = g.buffer.append(format_n<16>("{}", i).sv());
        g.node_labels[id]     = std::string_view();
        g.node_positions[id]  = { 0.f, 0.f, 0.f };
        g.node_components[id] = compo_id;
        g.node_areas[id]      = 1.f;
    }

    return success();
}

/// The graphs are undirected: an edge exists in both directions.
static bool exists_edge(const graph&        g,
                        const graph_node_id u,
                        const graph_node_id v) noexcept
{
    return g.exists_edge(u, v) or g.exists_edge(v, u);
}

static expected<graph_edge_id> alloc_edge(graph&              g,
                                          const graph_node_id src,
                                          const graph_node_id dst) noexcept
{
    if (not g.edges.can_alloc(1)) {
        if (not g.edges.grow<3, 2>())
            return make_error(modeling_errc::graph_connection_container_full);

        if (not g.edges_nodes.resize(g.edges.capacity()) or
            not g.edges_penwidths.resize(g.edges.capacity()))
            return make_error(modeling_errc::graph_connection_container_full);
    }

    const auto id         = g.edges.alloc();
    g.edges_nodes[id][0]  = { src, std::string_view() };
    g.edges_nodes[id][1]  = { dst, std::string_view() };
    g.edges_penwidths[id] = 0.f;
    return id;
}

expected<graph> make_scale_free_graph(const scale_free_param& p,
                                      philox_64&              rng) noexcept
{
    graph g;

    if (auto r = alloc_nodes(g, p.id, p.nodes); r.has_error())
        return r.error();

    if (const unsigned n = g.nodes.max_used(); n > 1) {
        std::uniform_int_distribution<unsigned> d(0u, n - 1);

        const auto degree_of = [&](const unsigned xv) noexcept {
            return xv == 0
                     ? 0u
                     : static_cast<unsigned>(p.beta * std::pow(xv, -p.alpha));
        };

        auto first = g.nodes.begin();
        bool stop  = false;

        while (not stop) {
            auto degree = degree_of(d(rng));

            while (degree == 0) {
                ++first;
                if (first == g.nodes.end()) {
                    stop = true;
                    break;
                }

                degree = degree_of(d(rng));
            }

            if (stop)
                break;

            auto second = undefined<graph_node_id>();
            auto cnt    = 0;
            do {
                second = g.nodes.get_from_index(d(rng));

                if (++cnt > 10'000)
                    return make_error(modeling_errc::graph_generation_error);
            } while (not is_defined(second) or *first == second or
                     exists_edge(g, *first, second));

            if (auto e = alloc_edge(g, *first, second); e.has_error())
                return e.error();
        }
    }

    return g;
}

expected<graph> make_small_world_graph(const small_world_param& p,
                                       philox_64&               rng) noexcept
{
    graph g;

    if (auto r = alloc_nodes(g, p.id, p.nodes); r.has_error())
        return r.error();

    if (const auto n = static_cast<int>(g.nodes.max_used()); n > 1) {
        std::uniform_real_distribution<>   dr(0.0, 1.0);
        std::uniform_int_distribution<int> di(0, n - 1);

        const auto k      = p.k;
        int        second = 1;
        int        source = 0;
        int        target = 1;
        int        cnt    = 0;

        do {
            target = (target + 1) % n;
            if (target == (source + k / 2 + 1) % n) {
                ++source;
                target = (source + 1) % n;
            }

            if (dr(rng) < p.probability) {
                const auto lower = (source + n - k / 2) % n;
                const auto upper = (source + k / 2) % n;
                do {
                    second = di(rng);
                } while (
                  (second >= lower and second <= upper) or
                  (upper < lower and (second >= lower or second <= upper)));
            } else {
                second = target;
            }

            const auto u = g.nodes.get_from_index(source);
            const auto v = g.nodes.get_from_index(second);

            if (u == v or exists_edge(g, u, v)) {
                if (++cnt > 10'000)
                    return make_error(modeling_errc::graph_generation_error);

                continue;
            }

            cnt = 0;
            if (auto e = alloc_edge(g, u, v); e.has_error())
                return e.error();
        } while (source + 1 < n);
    }

    return g;
}

void assign_grid_position(graph&      g,
                          const float distance_x,
                          const float distance_y) noexcept
{
    if (g.nodes.empty())
        return;

    const auto nb        = g.nodes.size();
    const auto line      = static_cast<unsigned>(std::sqrt(nb));
    const auto col       = nb / line;
    const auto remaining = nb - (col * line);

    const auto place = [&](const graph_node_id id, const unsigned x,
                           const unsigned y) noexcept {
        const auto idx           = get_index(id);
        const auto area          = g.node_areas[idx];
        g.node_positions[idx][0] = (distance_x + area) * static_cast<float>(x);
        g.node_positions[idx][1] = (distance_y + area) * static_cast<float>(y);
    };

    auto it = g.nodes.begin();
    for (auto l = 0u; l < line; ++l)
        for (auto c = 0u; c < col; ++c)
            place(*it++, c, l);

    for (auto r = 0u; r < remaining; ++r)
        place(*it++, r, line);
}

} // namespace irt
