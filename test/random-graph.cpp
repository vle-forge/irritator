// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "random-graph.hpp"

#include <irritator/dot-parser.hpp>
#include <irritator/modeling.hpp>

#include <boost/ut.hpp>

#include <set>
#include <string>
#include <utility>

/// The edges as pairs of vertex indices, without self loop nor duplicate.
static bool is_simple(const irt::graph& g) noexcept
{
    std::set<std::pair<unsigned, unsigned>> seen;

    for (const auto e : g.edges) {
        const auto u = irt::get_index(g.edges_nodes[e][0].first);
        const auto v = irt::get_index(g.edges_nodes[e][1].first);

        if (u == v or not seen.emplace(std::min(u, v), std::max(u, v)).second)
            return false;
    }

    return true;
}

static std::set<std::pair<unsigned, unsigned>> edge_set(
  const irt::graph& g) noexcept
{
    std::set<std::pair<unsigned, unsigned>> ret;
    for (const auto e : g.edges)
        ret.emplace(irt::get_index(g.edges_nodes[e][0].first),
                    irt::get_index(g.edges_nodes[e][1].first));
    return ret;
}

/// The dot writer and parser read the graph again: the vertices are named.
static void expect_dot_round_trip(const irt::graph& g) noexcept
{
    using namespace boost::ut;

    irt::modeling mod;
    mod.read([&](const auto& fs, const auto& ids) {
        auto buffer = irt::write_dot_buffer(fs, ids, g);
        expect(fatal(buffer.has_value()));

        auto read = irt::parse_dot_buffer(
          fs, ids, std::string_view(buffer->data(), buffer->size()));
        expect(fatal(read.has_value()));
        expect(eq(read->nodes.size(), g.nodes.size()));
        expect(eq(read->edges.size(), g.edges.size()));
    });
}

int main()
{
    using namespace boost::ut;

    "scale-free"_test = [] {
        const auto p = irt::scale_free_param{ .id    = irt::component_id{ 7 },
                                              .nodes = 64 };

        auto rng = irt::philox_64(irt::random_graph_seed, 0);
        auto g   = irt::make_scale_free_graph(p, rng);
        expect(fatal(g.has_value()));
        expect(eq(g->nodes.ssize(), 64));
        expect(g->edges.ssize() > 0);
        expect(is_simple(*g));

        std::set<std::string> names;
        for (const auto id : g->nodes) {
            expect(g->node_components[id] == p.id);
            names.emplace(g->node_names[id]);
        }
        expect(eq(names.size(), 64u));
        expect(not names.contains(std::string()));

        expect_dot_round_trip(*g);
    };

    "scale-free-same-stream-same-graph"_test = [] {
        const auto p = irt::scale_free_param{ .nodes = 64 };

        auto rng_a = irt::philox_64(irt::random_graph_seed, 3);
        auto rng_b = irt::philox_64(irt::random_graph_seed, 3);
        auto rng_c = irt::philox_64(irt::random_graph_seed, 4);
        auto a     = irt::make_scale_free_graph(p, rng_a);
        auto b     = irt::make_scale_free_graph(p, rng_b);
        auto c     = irt::make_scale_free_graph(p, rng_c);
        expect(fatal(a.has_value() and b.has_value() and c.has_value()));

        const bool same_stream_same_graph   = edge_set(*a) == edge_set(*b);
        const bool other_stream_other_graph = edge_set(*a) != edge_set(*c);
        expect(same_stream_same_graph);
        expect(other_stream_other_graph);
    };

    "small-world-without-rewiring-is-a-ring-lattice"_test = [] {
        const auto p = irt::small_world_param{ .probability = 0.0,
                                               .k           = 4,
                                               .nodes       = 20 };

        auto rng = irt::philox_64(irt::random_graph_seed, 0);
        auto g   = irt::make_small_world_graph(p, rng);
        expect(fatal(g.has_value()));
        expect(eq(g->nodes.ssize(), 20));
        expect(is_simple(*g));

        // Each edge joins two vertices at most k / 2 apart on the ring.
        for (const auto e : g->edges) {
            const auto u = static_cast<int>(
              irt::get_index(g->edges_nodes[e][0].first));
            const auto v = static_cast<int>(
              irt::get_index(g->edges_nodes[e][1].first));
            const auto d = std::abs(u - v);
            expect(std::min(d, 20 - d) <= p.k / 2) << u << v;
        }

        expect_dot_round_trip(*g);
    };

    "small-world-rewired"_test = [] {
        const auto p = irt::small_world_param{ .probability = 0.5,
                                               .k           = 6,
                                               .nodes       = 64 };

        auto rng = irt::philox_64(irt::random_graph_seed, 1);
        auto g   = irt::make_small_world_graph(p, rng);
        expect(fatal(g.has_value()));
        expect(eq(g->nodes.ssize(), 64));
        expect(is_simple(*g));
    };

    "grid-position"_test = [] {
        auto rng = irt::philox_64(irt::random_graph_seed, 0);
        auto g   = irt::make_small_world_graph(
          irt::small_world_param{ .nodes = 10 }, rng);
        expect(fatal(g.has_value()));

        irt::assign_grid_position(*g, 10.f, 10.f);

        // 10 vertices: 3 lines of 3 columns, then the last one alone.
        std::set<std::pair<float, float>> positions;
        for (const auto id : g->nodes)
            positions.emplace(g->node_positions[id][0],
                              g->node_positions[id][1]);
        expect(eq(positions.size(), 10u));
        expect(positions.contains({ 0.f, 33.f }));
        expect(positions.contains({ 22.f, 22.f }));
    };
}
