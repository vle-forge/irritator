// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_GUI_RANDOM_GRAPH_HPP
#define ORG_VLEPROJECT_IRRITATOR_APP_GUI_RANDOM_GRAPH_HPP

#include <irritator/modeling.hpp>
#include <irritator/random.hpp>

namespace irt {

/// The largest random graph of the graph editor.
inline constexpr int random_graph_nodes_max = 4096;

/// The seed of the @c philox_64 of the graph editor: each generated graph
/// takes the next stream.
inline constexpr u64 random_graph_seed = 0x957864123u;

/// A graph with a very skewed degree distribution: few vertices have a very
/// high degree and many vertices a very small one, like the World Wide Web.
struct scale_free_param {
    double       alpha = 2.5;
    double       beta  = 1.e3;
    component_id id    = undefined<component_id>();
    int          nodes = 32;
};

/// A ring graph where each vertex is connected to its @c k nearest neighbors,
/// each edge being rewired to a random vertex with the probability
/// @c probability.
struct small_world_param {
    double       probability = 3e-2;
    i32          k           = 6;
    component_id id          = undefined<component_id>();
    int          nodes       = 32;
};

/// The vertices are named by their index and use the component @c p.id.
expected<graph> make_scale_free_graph(const scale_free_param& p,
                                      philox_64&              rng) noexcept;

/// The vertices are named by their index and use the component @c p.id.
expected<graph> make_small_world_graph(const small_world_param& p,
                                       philox_64&               rng) noexcept;

/// Places the vertices of @a g on a square grid.
void assign_grid_position(graph& g,
                          float  distance_x = 10.f,
                          float  distance_y = 10.f) noexcept;

} // namespace irt

#endif
