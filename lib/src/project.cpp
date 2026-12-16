// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/archiver.hpp>
#include <irritator/core.hpp>
#include <irritator/ext.hpp>
#include <irritator/format.hpp>
#include <irritator/helpers.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include <algorithm>
#include <bit>
#include <optional>
#include <utility>

namespace irt {

template<typename D>
static bool data_array_reserve_add(D& d, std::integral auto size) noexcept
{
    if (not d.can_alloc(size) and not d.template grow<3, 2>())
        return false;

    return true;
}

template<typename V>
static bool vector_reserve_add(V& v, std::integral auto size) noexcept
{
    if (not v.can_alloc(size) and not v.template grow<2, 1>())
        return false;

    return true;
}

/* Make a link between component modeling external source and simulation
 * external source. */
class mod_to_sim_srcs
{
public:
    constexpr mod_to_sim_srcs(external_source_definition::id mid,
                              constant_source_id             sid) noexcept
      : mod_id{ mid }
      , sim_id{ sid }
      , type{ source_type::constant }
    {}

    constexpr mod_to_sim_srcs(external_source_definition::id mid,
                              binary_file_source_id          sid) noexcept
      : mod_id{ mid }
      , sim_id{ sid }
      , type{ source_type::binary_file }
    {}

    constexpr mod_to_sim_srcs(external_source_definition::id mid,
                              text_file_source_id            sid) noexcept
      : mod_id{ mid }
      , sim_id{ sid }
      , type{ source_type::text_file }
    {}

    constexpr mod_to_sim_srcs(external_source_definition::id mid,
                              random_source_id               sid) noexcept
      : mod_id{ mid }
      , sim_id{ sid }
      , type{ source_type::random }
    {}

    external_source_definition::id mod_id;
    source_any_id                  sim_id;
    source_type                    type;
};

constexpr auto convert_mod_to_sim_source_id(
  const std::span<const mod_to_sim_srcs> mapping,
  const external_source_definition::id   mod_id) noexcept
  -> std::optional<mod_to_sim_srcs>
{
    auto it = std::find_if(
      mapping.begin(), mapping.end(),
      [&](const auto& map) noexcept -> bool { return map.mod_id == mod_id; });

    return it == mapping.end() ? std::nullopt : std::optional(*it);
}

constexpr void convert_mod_to_sim_source(
  const std::span<const mod_to_sim_srcs> mapping,
  const dynamics_type                    type,
  parameter&                             p) noexcept
{
    switch (type) {
    case dynamics_type::dynamic_queue: {
        const auto mod_src = enum_cast<external_source_definition::id>(
          p.integers[dynamic_queue_tag::source_ta]);
        if (const auto sim_src = convert_mod_to_sim_source_id(mapping, mod_src);
            sim_src.has_value())
            p.set_dynamic_queue_ta(sim_src->type, sim_src->sim_id);
    } break;

    case dynamics_type::priority_queue: {
        const auto mod_src = enum_cast<external_source_definition::id>(
          p.integers[priority_queue_tag::source_ta]);
        if (const auto sim_src = convert_mod_to_sim_source_id(mapping, mod_src);
            sim_src.has_value())
            p.set_priority_queue_ta(sim_src->type, sim_src->sim_id);
    } break;

    case dynamics_type::single_server_queue: {
        const auto mod_src = enum_cast<external_source_definition::id>(
          p.integers[single_server_queue_tag::source_ta]);
        if (const auto sim_src = convert_mod_to_sim_source_id(mapping, mod_src);
            sim_src.has_value())
            p.set_single_server_queue_ta(sim_src->type, sim_src->sim_id);
    } break;

    case dynamics_type::generator: {
        const auto flags = bitflags<generator::option>(p.integers[0]);
        if (flags[generator::option::ta_use_source]) {
            const auto mod_src = enum_cast<external_source_definition::id>(
              p.integers[generator_tag::source_ta]);
            if (const auto sim_src = convert_mod_to_sim_source_id(mapping,
                                                                  mod_src);
                sim_src.has_value())
                p.set_generator_ta(sim_src->type, sim_src->sim_id);
        }

        if (flags[generator::option::value_use_source]) {
            const auto mod_src = enum_cast<external_source_definition::id>(
              p.integers[generator_tag::source_value]);
            if (const auto sim_src = convert_mod_to_sim_source_id(mapping,
                                                                  mod_src);
                sim_src.has_value())
                p.set_generator_value(sim_src->type, sim_src->sim_id);
        }
    } break;

    case dynamics_type::logical_memory: {
        const auto mod_src = enum_cast<external_source_definition::id>(
          p.integers[logical_memory_tag::source_content]);
        if (const auto sim_src = convert_mod_to_sim_source_id(mapping, mod_src);
            sim_src.has_value())
            p.set_logical_memory(
              sim_src->type, sim_src->sim_id,
              static_cast<i32>(p.integers[logical_memory_tag::content_size]));
    } break;

    case dynamics_type::qss1_table:
    case dynamics_type::qss2_table:
    case dynamics_type::qss3_table: {
        const auto mod_src = enum_cast<external_source_definition::id>(
          p.integers[table_tag::source_content]);
        if (const auto sim_src = convert_mod_to_sim_source_id(mapping, mod_src);
            sim_src.has_value())
            p.set_table(
              sim_src->type, sim_src->sim_id,
              static_cast<i32>(p.integers[table_tag::points]),
              enum_cast<table_outside>(p.integers[table_tag::outside]));
    } break;

    case dynamics_type::hsm_wrapper: {
        const auto mod_src = enum_cast<external_source_definition::id>(
          p.integers[hsm_wrapper_tag::source_value]);
        if (const auto sim_src = convert_mod_to_sim_source_id(mapping, mod_src);
            sim_src.has_value())
            p.set_hsm_wrapper_value(sim_src->type, sim_src->sim_id);
    } break;

    default:
        unreachable();
    }
}

struct model_port {
    model_id mdl  = undefined<model_id>();
    int      port = 0;

    model_port(const model_id mdl_, const int port_) noexcept
      : mdl{ mdl_ }
      , port{ port_ }
    {}
};

/** A source of a sum port, connected when all the sources of the port are
 * known: @c sum is the index of the port in its @c sum_connection vector. */
struct sum_source {
    u32        sum;
    model_port src;

    sum_source(const u32 sum_, const model_port src_) noexcept
      : sum{ sum_ }
      , src{ src_ }
    {}

    constexpr bool operator<(const sum_source& other) const noexcept
    {
        return sum < other.sum;
    }
};

class sum_connection
{
private:
    tree_node* tn = nullptr;
    port_id    id = undefined<port_id>();

    model_id output_mdl = undefined<model_id>();

    /** The models inside the component of the sum port: connected once
     * whatever the number of connections on this port. */
    bool inner_end_connected = false;

    auto add_sum_model(simulation& sim) noexcept -> expected<model_id>
    {
        if (not sim.models.can_alloc(1) and not sim.grow_models<2, 1>())
            return make_error(simulation_errc::models_container_full);

        const auto new_mdl = sim.models.get_id(
          sim.alloc(dynamics_type::qss3_sum_4));

        if (auto* ptr = tn->children.emplace_back())
            ptr->set(new_mdl);

        return new_mdl;
    }

    status add_destination(simulation&    sim,
                           const model_id dst,
                           const int      port_dst) noexcept
    {
        if (is_undefined(output_mdl)) {
            auto ret = add_sum_model(sim);
            if (not ret)
                return ret.error();
            output_mdl = *ret;
        }

        return sim.connect(sim.models.get(output_mdl), 0, sim.models.get(dst),
                           port_dst);
    }

    static status add_source(vector<sum_source>& sources,
                             const u32           sum,
                             const model_port    src) noexcept
    {
        if (not sources.can_alloc(1) and not sources.grow<2, 1>())
            return make_error(project_errc::memory_error);

        sources.emplace_back(sum, src);
        return success();
    }

public:
    sum_connection(tree_node* tn_, port_id id_) noexcept
      : tn{ tn_ }
      , id{ id_ }
    {}

    constexpr bool is_equal(const tree_node* tn_,
                            const port_id    p_id_) const noexcept
    {
        return tn == tn_ and id == p_id_;
    }

    /// The order of @c operator< against the key of a connection.
    constexpr bool is_less(const tree_node* tn_,
                           const port_id    p_id_) const noexcept
    {
        return tn == tn_ ? ordinal(id) < ordinal(p_id_)
                         : std::less<const tree_node*>{}(tn, tn_);
    }

    /** For an input sum port, @c inner are the models fed by the port and
     * @c outer the sources of one connection; for an output sum port, @c inner
     * are the models feeding the port and @c outer the destinations of one
     * connection. The sources wait in @c sources for @c connect_sources(),
     * the destinations of a sum port of the simulation in
     * @c native_destinations. */
    status add_connection(simulation&                 sim,
                          const bool                  is_input_port,
                          std::span<const model_port> inner,
                          std::span<const model_port> outer,
                          vector<sum_source>&         sources,
                          vector<sum_source>*         native_destinations,
                          const u32                   sum) noexcept
    {
        if (not inner_end_connected) {
            inner_end_connected = true;

            for (const auto& m : inner) {
                if (not is_input_port)
                    irt_check(add_source(sources, sum, m));
                else if (native_destinations)
                    irt_check(add_source(*native_destinations, sum, m));
                else
                    irt_check(add_destination(sim, m.mdl, m.port));
            }
        }

        for (const auto& m : outer) {
            if (is_input_port)
                irt_check(add_source(sources, sum, m));
            else if (native_destinations)
                irt_check(add_source(*native_destinations, sum, m));
            else
                irt_check(add_destination(sim, m.mdl, m.port));
        }

        return success();
    }

    /** One sum port of the simulation for all the destinations: no sum
     * model, and the sum reaches the destinations in the step of the
     * messages. */
    static status connect_native_sources(
      simulation&                 sim,
      std::span<const sum_source> sources,
      std::span<const sum_source> destinations) noexcept
    {
        const auto sum = sim.alloc_sum_port(static_cast<u32>(sources.size()));
        if (not sum)
            return sum.error();

        for (const auto& d : destinations)
            irt_check(sim.add_sum_destination(*sum, sim.models.get(d.src.mdl),
                                              d.src.port));

        for (u32 i = 0; i < sources.size(); ++i)
            irt_check(sim.connect_sum(sim.models.get(sources[i].src.mdl),
                                      sources[i].src.port, *sum, i));

        return success();
    }

    /** Builds the smallest chain of @c qss3_sum_4: the last model takes four
     * sources, the others three sources and the next model of the chain. */
    status connect_sources(simulation&                 sim,
                           std::span<const sum_source> sources) noexcept
    {
        if (sources.empty())
            return success();

        if (is_undefined(output_mdl)) {
            auto ret = add_sum_model(sim);
            if (not ret)
                return ret.error();
            output_mdl = *ret;
        }

        auto current = output_mdl;
        auto i       = std::size_t{ 0 };

        while (sources.size() - i > 4) {
            for (int port = 0; port < 3; ++port, ++i)
                irt_check(sim.connect(sim.models.get(sources[i].src.mdl),
                                      sources[i].src.port,
                                      sim.models.get(current), port));

            auto next = add_sum_model(sim);
            if (not next)
                return next.error();

            irt_check(sim.connect(sim.models.get(*next), 0,
                                  sim.models.get(current), 3));
            current = *next;
        }

        for (int port = 0; i < sources.size(); ++port, ++i)
            irt_check(sim.connect(sim.models.get(sources[i].src.mdl),
                                  sources[i].src.port, sim.models.get(current),
                                  port));

        return success();
    }

    constexpr bool operator==(const sum_connection& other) const noexcept
    {
        return tn == other.tn and ordinal(id) == ordinal(other.id);
    }

    constexpr bool operator<(const sum_connection& other) const noexcept
    {
        return is_less(other.tn, other.id);
    }
};

struct grid_component_cache {
    data_array<grid_component::child, child_id> cache;
    data_array<connection, connection_id>       cache_connections;
    vector<name_str>                            cache_names;

    /** The child of each cell: the empty cells have no child, the identifiers
     * of the cache do not follow the positions. */
    vector<child_id> by_position;
};

struct graph_component_cache {
    data_array<graph_component::child, child_id> cache;
    data_array<connection, connection_id>        cache_connections;
    vector<name_str>                             cache_names;

    /** The child of each node: the removed nodes and the nodes without
     * component have no child, the identifiers of the cache do not follow
     * the nodes. */
    vector<child_id> by_node;
};

// using grid_cache_type  = table<grid_component_id, grid_component_cache>;
// using graph_cache_type = table<graph_component_id, graph_component_cache>;

class project_to_simulation
{
public:
    project_to_simulation(project& pj_) noexcept
      : pj{ pj_ }
    {}

    /// For all hsm component, make a copy from modeling::hsm into
    /// simulation::hsm to ensure link between simulation and modeling.
    status make_hsm_mod_to_sim(const component_access& ids) noexcept
    {
        hsm_mod_to_sim.data.clear();

        for (const auto& modhsm : ids.hsm_components) {
            if (not pj.sim.hsms.can_alloc() and not pj.sim.hsms.grow<3, 2>(1))
                return make_error(project_errc::memory_error);

            auto& sim_hsm     = pj.sim.hsms.alloc(modhsm.machine);
            sim_hsm.parent_id = ordinal(ids.hsm_components.get_id(modhsm));

            const auto hsm_id = ids.hsm_components.get_id(modhsm);
            const auto sim_id = pj.sim.hsms.get_id(sim_hsm);

            hsm_mod_to_sim.data.emplace_back(hsm_id, sim_id);
        }

        hsm_mod_to_sim.sort();

        return success();
    }

    expected<hsm_id> get(const component_access& ids,
                         const hsm_component_id  hsm_id) noexcept
    {
        auto* value = hsm_mod_to_sim.get(hsm_id);

        debug::ensure(value != nullptr);

        if (is_defined(*value))
            return *value;

        if (not pj.sim.hsms.can_alloc() and not pj.sim.hsms.grow<3, 2>(1))
            return make_error(project_errc::memory_error);

        const auto& modhsm  = ids.hsm_components.get(hsm_id);
        auto&       sim_hsm = pj.sim.hsms.alloc(modhsm.machine);
        sim_hsm.parent_id   = ordinal(ids.hsm_components.get_id(modhsm));

        return pj.sim.hsms.get_id(sim_hsm);
    }

    status make_sim_mod_to_sim(const component_access& ids) noexcept
    {
        sim_mod_to_sim.data.clear();

        for (const auto& modsim : ids.sim_components) {
            const auto sim_id  = ids.sim_components.get_id(modsim);
            const auto ssim_id = undefined<embedded_simulation_id>();

            sim_mod_to_sim.data.emplace_back(sim_id, ssim_id);
        }

        sim_mod_to_sim.sort();

        return success();
    }

    expected<embedded_simulation_id> get(
      const component_access& ids,
      simulation_component_id sim_id) noexcept
    {
        auto* value = sim_mod_to_sim.get(sim_id);

        debug::ensure(value != nullptr);

        if (is_defined(*value))
            return *value;

        if (not pj.sim.sims.can_alloc() and not pj.sim.sims.grow<3, 2>(1))
            return make_error(project_errc::memory_error);

        const auto& modsim = ids.sim_components.get(sim_id);

        auto& sim_sim = pj.sim.sims.alloc();
        irt_check(modsim.copy_to(sim_sim));

        return pj.sim.sims.get_id(sim_sim);
    }

    /// For grid and graph components, build the names, children and connections
    /// cache.
    status make_component_cache(const component_access& ids) noexcept
    {
        grid_caches.data.clear();
        graph_caches.data.clear();

        for (const auto& grid : ids.grid_components) {
            const auto grid_id = ids.grid_components.get_id(grid);
            grid_caches.data.emplace_back(grid_id, grid_component_cache{});

            const auto ret = grid.build_cache(
              ids, grid_caches.data.back().value.cache,
              grid_caches.data.back().value.cache_connections,
              grid_caches.data.back().value.cache_names);

            if (ret.has_error())
                return make_error(project_errc::component_cache_error);

            auto& value = grid_caches.data.back().value;
            if (not value.by_position.resize(grid.cells_number(),
                                             undefined<child_id>()))
                return make_error(project_errc::memory_error);

            for (const auto& ch : value.cache)
                value.by_position[grid.pos(ch.row, ch.col)] = value.cache
                                                                .get_id(ch);
        }

        for (const auto& graph : ids.graph_components) {
            const auto graph_id = ids.graph_components.get_id(graph);
            graph_caches.data.emplace_back(graph_id, graph_component_cache{});

            const auto ret = graph.build_cache(
              ids, graph_caches.data.back().value.cache,
              graph_caches.data.back().value.cache_connections,
              graph_caches.data.back().value.cache_names);

            if (ret.has_error())
                return make_error(project_errc::component_cache_error);

            auto& value = graph_caches.data.back().value;
            const auto* g     = ids.graph_of(graph);
            if (not value.by_node.resize(g ? g->node_components.size() : 0u,
                                         undefined<child_id>()))
                return make_error(project_errc::memory_error);

            for (const auto& ch : value.cache)
                value.by_node[ch.node_id] = value.cache.get_id(ch);
        }

        grid_caches.sort();
        graph_caches.sort();

        return success();
    }

    project& pj;

public:
    vector<tree_node*> stack;
    vector<model_port> inputs;
    vector<model_port> outputs;

    vector<sum_connection> sum_input_connections;
    vector<sum_connection> sum_output_connections;
    vector<sum_source>     sum_input_sources;
    vector<sum_source>     sum_output_sources;

    /// The destinations of the sum ports made of sum ports of the simulation
    /// (@c project::native_sum_ports).
    vector<sum_source> sum_input_destinations;
    vector<sum_source> sum_output_destinations;

    table<u64, constant_source_id>    constants;
    table<u64, binary_file_source_id> binary_files;
    table<u64, text_file_source_id>   text_files;
    table<u64, random_source_id>      randoms;

    table<component_id, vector<mod_to_sim_srcs>>           srcs_mod_to_sim;

    table<grid_component_id, grid_component_cache>   grid_caches;
    table<graph_component_id, graph_component_cache> graph_caches;

private:
    table<hsm_component_id, hsm_id>                        hsm_mod_to_sim;
    table<simulation_component_id, embedded_simulation_id> sim_mod_to_sim;
};

static auto make_tree_recursive(project_to_simulation&  sc,
                                const component_access& ids,
                                const file_access&      fs,
                                tree_node&              parent,
                                const component_id      compo_id,
                                const std::string_view  uid) noexcept
  -> expected<tree_node_id>;

struct parent_t {
    tree_node& parent;
    component& compo;
};

static auto get_incoming_connection(const generic_component& gen,
                                    const port_id            id) noexcept -> int
{
    return static_cast<int>(std::ranges::count_if(
      gen.input_connections,
      [&](const auto& input) noexcept -> bool { return input.x == id; }));
}

static auto get_incoming_connection(const component_access& ids,
                                    const tree_node&        tn,
                                    const port_id id) noexcept -> expected<int>
{
    if (not ids.exists(tn.id))
        return make_error(project_errc::component_unknown);

    const auto& compo = ids.components[tn.id];

    if (not compo.x.exists(id))
        return make_error(project_errc::component_port_x_unknown);

    if (compo.type == component_type::generic) {
        auto* gen = ids.generic_components.try_to_get(compo.id.generic_id);
        return gen ? get_incoming_connection(*gen, id) : 0;
    }

    return make_error(modeling_errc::component_type_mismatch);
}

static auto get_incoming_connection(const component_access& ids,
                                    const tree_node&        tn) noexcept
  -> expected<int>
{
    if (not ids.exists(tn.id))
        return make_error(project_errc::component_unknown);

    const auto& compo = ids.components[tn.id];
    auto        nb    = 0;

    compo.x.for_each_id([&](auto id) noexcept {
        if (compo.type == component_type::generic) {
            if (auto* gen = ids.generic_components.try_to_get(
                  compo.id.generic_id))
                nb += get_incoming_connection(*gen, id);
        }
    });

    return nb;
}

static auto get_outcoming_connection(const generic_component& gen,
                                     const port_id id) noexcept -> int
{
    return static_cast<int>(std::ranges::count_if(
      gen.output_connections,
      [&](const auto& output) noexcept -> bool { return output.y == id; }));
}

static auto get_outcoming_connection(const component_access& ids,
                                     const tree_node&        tn,
                                     const port_id id) noexcept -> expected<int>
{
    if (not ids.exists(tn.id))
        return make_error(project_errc::component_unknown);

    const auto& compo = ids.components[tn.id];

    if (not compo.y.exists(id))
        return make_error(project_errc::component_port_y_unknown);

    if (compo.type == component_type::generic) {
        auto* gen = ids.generic_components.try_to_get(compo.id.generic_id);
        return gen ? get_outcoming_connection(*gen, id) : 0;
    }

    return make_error(modeling_errc::component_type_mismatch);
}

static auto get_outcoming_connection(const component_access& ids,
                                     const tree_node&        tn) noexcept
  -> expected<int>
{
    if (not ids.exists(tn.id))
        return make_error(project_errc::component_unknown);

    const auto& compo = ids.components[tn.id];
    auto        nb    = 0;

    compo.y.for_each_id([&](auto id) noexcept {
        if (compo.type == component_type::generic) {
            auto* gen = ids.generic_components.try_to_get(compo.id.generic_id);
            if (gen)
                nb += get_outcoming_connection(*gen, id);
        }
    });

    return nb;
}

static auto make_tree_hsm_leaf(project_to_simulation&  sc,
                               const component_access& ids,
                               const parameter&        mod_parameter,
                               parameter&              sim_parameter,
                               hsm_wrapper&            dyn) noexcept -> status
{
    const auto id_param_0 = mod_parameter.integers[hsm_wrapper_tag::id];
    const auto compo_id   = enum_cast<component_id>(id_param_0);

    if (not ids.exists(compo_id)) {
        using namespace std::string_view_literals;

        log(log_level::error,
            "project: hsm-wrapper initialization error: undefined component"sv);
        return make_error(project_errc::component_unknown);
    }

    const auto& compo = ids.components[compo_id];
    if (compo.type != component_type::hsm)
        return make_error(modeling_errc::component_type_mismatch);

    const auto hsm_id = compo.id.hsm_id;

    // The simulation reads the source of a wrapper if it is defined: a
    // machine which reads a source needs one. The traversal of the states
    // is done once, here.
    if (const auto* hsm_c = ids.hsm_components.try_to_get(hsm_id);
        hsm_c and hsm_c->machine.compute_is_using_source() and
        mod_parameter.integers[hsm_wrapper_tag::source_value] == 0) {
        using namespace std::string_view_literals;

        log(log_level::error,
            "project: hsm-wrapper reads a source but has none"sv);
        return make_error(project_errc::hsm_source_missing);
    }

    debug::ensure(ids.hsm_components.try_to_get(hsm_id));
    const auto shsm = sc.get(ids, hsm_id);
    if (shsm.has_error())
        return shsm.error();

    const auto shsm_id = *shsm;

    debug::ensure(sc.pj.sim.hsms.try_to_get(shsm_id));
    const auto shsm_ord = ordinal(shsm_id);

    sim_parameter.integers[hsm_wrapper_tag::id] = shsm_ord;
    dyn.id                                      = shsm_id;

    return success();
}

static auto make_tree_simulation_leaf(project_to_simulation&  sc,
                                      const component_access& ids,
                                      const parameter&        mod_parameter,
                                      parameter&              sim_parameter,
                                      simulation_wrapper&     dyn) noexcept
  -> status
{
    const auto id_param_0 = mod_parameter.integers[simulation_wrapper_tag::id];
    const auto compo_id   = enum_cast<component_id>(id_param_0);

    if (not ids.exists(compo_id)) {
        using namespace std::string_view_literals;

        log(
          log_level::error,
          "project: simulation-wrapper initialization error: undefined component"sv);
        return make_error(project_errc::component_unknown);
    }

    const auto& compo = ids.components[compo_id];
    if (compo.type != component_type::simulation)
        return make_error(modeling_errc::component_type_mismatch);

    const auto sim_id = compo.id.sim_id;
    if (not ids.sim_components.exists(sim_id))
        return make_error(project_errc::component_unknown);

    debug::ensure(ids.sim_components.try_to_get(sim_id));
    const auto ssim = sc.get(ids, sim_id);
    if (ssim.has_error())
        return ssim.error();

    const auto ssim_id = *ssim;
    debug::ensure(sc.pj.sim.sims.try_to_get(ssim_id));
    const auto ssim_ord = ordinal(ssim_id);

    dyn.x.resize(2 + ids.sim_components.get(sim_id).factors.size());
    dyn.y.resize(ids.sim_components.get(sim_id).factors.size() +
                 ids.sim_components.get(sim_id).selections.size());

    sim_parameter.integers[simulation_wrapper_tag::id] = ssim_ord;
    dyn.sim_id                                         = ssim_id;

    return success();
}

static auto make_tree_constant_leaf(project_to_simulation& /*sc*/,
                                    const component_access& ids,
                                    tree_node&              parent,
                                    const parameter&        mod_parameter,
                                    parameter&              sim_parameter,
                                    constant& dyn) noexcept -> status
{
    const auto raw_type = mod_parameter.integers[constant_tag::i_type];
    debug::ensure(0 <= raw_type and raw_type < constant::init_type_count);

    const auto type_64 = 0 <= raw_type and raw_type < constant::init_type_count
                           ? raw_type
                           : 0;

    const auto type = enum_cast<constant::init_type>(type_64);

    switch (type) {
    case constant::init_type::constant:
        break;

    case constant::init_type::incoming_component_all: {
        if (auto nb = get_incoming_connection(ids, parent); nb.has_value()) {
            sim_parameter.reals[constant_tag::value] = *nb;
            dyn.value                                = *nb;
        } else
            return nb.error();
    } break;

    case constant::init_type::outcoming_component_all: {
        if (auto nb = get_outcoming_connection(ids, parent); nb.has_value()) {
            sim_parameter.reals[constant_tag::value] = *nb;
            dyn.value                                = *nb;
        } else
            return nb.error();
    } break;

    case constant::init_type::incoming_component_n: {
        const auto port = mod_parameter.integers[constant_tag::i_port];
        const auto id   = enum_cast<port_id>(port);

        if (not ids.exists(parent.id))
            return make_error(project_errc::component_unknown);

        if (not ids.components[parent.id].x.exists(id))
            return make_error(project_errc::component_port_x_unknown);

        if (auto nb = get_incoming_connection(ids, parent, id);
            nb.has_value()) {
            sim_parameter.reals[constant_tag::value] = *nb;
            dyn.value                                = *nb;
            return success();
        } else
            return nb.error();
    } break;

    case constant::init_type::outcoming_component_n: {
        const auto port = mod_parameter.integers[constant_tag::i_port];
        const auto id   = enum_cast<port_id>(port);

        if (not ids.exists(parent.id))
            return make_error(project_errc::component_unknown);

        if (not ids.components[parent.id].y.exists(id))
            return make_error(project_errc::component_port_y_unknown);

        if (auto nb = get_outcoming_connection(ids, parent, id);
            nb.has_value()) {
            sim_parameter.reals[constant_tag::value] = *nb;
            dyn.value                                = *nb;
            return success();
        } else
            return nb.error();
    } break;
    }

    return success();
}

static auto make_tree_leaf(project_to_simulation&          sc,
                           const component_access&         ids,
                           tree_node&                      parent,
                           const generic_component&        gen,
                           const std::string_view          uid,
                           dynamics_type                   mdl_type,
                           child_id                        ch_id,
                           const generic_component::child& ch) noexcept
  -> expected<model_id>
{
    // The parameters, the scheduller and the observers are indexed by the
    // model identifier: they must grow with the models.
    if (not sc.pj.sim.models.can_alloc() and not sc.pj.sim.grow_models<2, 1>())
        return make_error(project_errc::memory_error);

    const auto ch_idx     = get_index(ch_id);
    auto&      new_mdl    = sc.pj.sim.models.alloc(mdl_type);
    auto       new_mdl_id = sc.pj.sim.models.get_id(new_mdl);

    new_mdl.handle = invalid_heap_handle;

    irt_check(
      dispatch(new_mdl, [&]<typename Dynamics>(Dynamics&) -> status {
          auto& dyn = construct_dyn<Dynamics>(new_mdl);

          if constexpr (has_input_port<Dynamics>)
              for (int i = 0, e = length(dyn.x); i != e; ++i)
                  dyn.x[i].reset();

          if constexpr (has_output_port<Dynamics>)
              for (int i = 0, e = length(dyn.y); i != e; ++i)
                  dyn.y[i] = undefined<output_port_id>();

          sc.pj.sim.parameters[new_mdl_id] = gen.children_parameters[ch_idx];

          if constexpr (std::is_same_v<Dynamics, generator> or
                        std::is_same_v<Dynamics, priority_queue> or
                        std::is_same_v<Dynamics, single_server_queue> or
                        std::is_same_v<Dynamics, dynamic_queue> or
                        std::is_same_v<Dynamics, hsm_wrapper> or
                        std::is_same_v<Dynamics, qss1_table> or
                        std::is_same_v<Dynamics, qss2_table> or
                        std::is_same_v<Dynamics, qss3_table> or
                        std::is_same_v<Dynamics, logical_memory>) {
              if (auto* compo = sc.srcs_mod_to_sim.get(parent.id)) {
                  convert_mod_to_sim_source(
                    std::span(compo->data(), compo->size()), new_mdl.type,
                    sc.pj.sim.parameters[new_mdl_id]);
              }
          }

          if constexpr (std::is_same_v<Dynamics, hsm_wrapper>) {
              // For hsm-wrapper, we need to update the hsm_id in simulation
              // parameters which is different between modeling and
              // simulation.

              if (const auto ret = make_tree_hsm_leaf(
                    sc, ids, gen.children_parameters[ch_id],
                    sc.pj.sim.parameters[new_mdl_id], dyn);
                  ret.has_error())
                  return ret.error();
          }

          if constexpr (std::is_same_v<Dynamics, simulation_wrapper>) {
              // For simulation-wrapper, we need to update the sim_id in
              // simulation parameters which is different between modeling and
              // simulation.

              if (const auto ret = make_tree_simulation_leaf(
                    sc, ids, gen.children_parameters[ch_id],
                    sc.pj.sim.parameters[new_mdl_id], dyn);
                  ret.has_error())
                  return ret.error();
          }

          if constexpr (std::is_same_v<Dynamics, constant>) {
              // For constant, we need to update the real simulation
              // parameter that are different between modeling and
              // simulation about input connection.

              if (const auto ret = make_tree_constant_leaf(
                    sc, ids, parent, gen.children_parameters[ch_id],
                    sc.pj.sim.parameters[new_mdl_id], dyn);
                  ret.has_error())
                  return ret.error();
          }

          sc.pj.sim.parameters[new_mdl_id].copy_to(new_mdl);

          return success();
      }));

    if (ch.flags[child_flags::configurable]) {
        debug::ensure(not uid.empty());

        if (not sc.pj.parameters.can_alloc(1) and
            not sc.pj.parameters.grow<2, 1>(1))
            return make_error(project_errc::memory_error);

        if (not parent.parameters_ids.data.can_alloc(1) and
            not parent.parameters_ids.data.grow<2, 1>())
            return make_error(project_errc::memory_error);

        const auto param_id = sc.pj.parameters.alloc_id();

        parent.unique_id_to_model_id.set(
          name_str(uid),
          tree_node::target{ .mdl_id = new_mdl_id, .g_param_id = param_id });
        parent.model_id_to_unique_id.set(new_mdl_id, name_str(uid));

        sc.pj.parameters.get<name_str>(param_id)     = name_str(uid);
        sc.pj.parameters.get<tree_node_id>(param_id) = sc.pj.tree_nodes.get_id(
          parent);
        sc.pj.parameters.get<model_id>(param_id) = new_mdl_id;

        sc.pj.parameters.get<parameter>(param_id).copy_from(new_mdl);
        sc.pj.parameters.get<project::built_parameter>(param_id)
          .value = sc.pj.parameters.get<parameter>(param_id);
        parent.parameters_ids.set(name_str(uid), param_id);
    }

    if (ch.flags[child_flags::observable]) {
        debug::ensure(not uid.empty());

        if (not sc.pj.observables.can_alloc(1) and
            not sc.pj.observables.grow<2, 1>(1))
            return make_error(project_errc::memory_error);

        if (auto* target = parent.unique_id_to_model_id.get(uid)) {
            debug::ensure(target->mdl_id == new_mdl_id);
            debug::ensure(is_defined(target->g_param_id));

            target->observable = true;
        } else {
            if (not parent.observables_ids.data.can_alloc(1) and
                not parent.observables_ids.data.grow<2, 1>())
                return make_error(project_errc::memory_error);

            parent.unique_id_to_model_id.set(
              name_str(uid),
              tree_node::target{ .mdl_id = new_mdl_id, .observable = true });
            parent.model_id_to_unique_id.set(new_mdl_id, name_str(uid));
        }

        const auto g_obs_id = sc.pj.observables.alloc_id();

        sc.pj.observables.get<name_str>(g_obs_id)     = name_str(uid);
        sc.pj.observables.get<tree_node_id>(g_obs_id) = sc.pj.tree_nodes.get_id(
          parent);
        sc.pj.observables.get<model_id>(g_obs_id) = new_mdl_id;

        parent.observables_ids.set(name_str(uid), g_obs_id);
    }

    return new_mdl_id;
}

static status make_tree_recursive(project_to_simulation&   sc,
                                  const component_access&  ids,
                                  const file_access&       fs,
                                  tree_node&               new_tree,
                                  const generic_component& src) noexcept
{
    new_tree.children.resize(src.children.max_used());

    for (auto& child : src.children) {
        const auto child_id  = src.children.get_id(child);
        const auto child_idx = get_index(child_id);

        if (child.type == child_type::component) {
            const auto compo_id = child.id.compo_id;

            if (ids.exists(compo_id)) {
                auto tn_id = make_tree_recursive(
                  sc, ids, fs, new_tree, compo_id,
                  src.children_names[child_idx].sv());

                if (not tn_id.has_value())
                    return tn_id.error();

                new_tree.children[child_id].set(
                  sc.pj.tree_nodes.try_to_get(*tn_id));
            }
        } else {
            const auto mdl_type = child.id.mdl_type;
            auto       mdl_id   = make_tree_leaf(sc, ids, new_tree, src,
                                                 src.children_names[child_idx].sv(),
                                                 mdl_type, child_id, child);

            if (not mdl_id) {
                log(log_level::error, [&](auto& m) noexcept {
                    format(
                      m, "project: fail to allocate model {} dynamics type {}",
                      src.children_names[child_idx].sv(),
                      dynamics_type_names[ordinal(mdl_type)]);
                });

                return mdl_id.error();
            }

            new_tree.children[child_id].set(*mdl_id);
        }
    }

    new_tree.unique_id_to_model_id.sort();
    new_tree.model_id_to_unique_id.sort();
    new_tree.unique_id_to_tree_node_id.sort();

    return success();
}

static status make_tree_recursive(project_to_simulation&  sc,
                                  const component_access& ids,
                                  const file_access&      fs,
                                  tree_node&              new_tree,
                                  const grid_component&   src) noexcept
{
    const auto  src_id    = ids.grid_components.get_id(src);
    const auto* src_cache = sc.grid_caches.get(src_id);
    fatal::ensure(src_cache);

    new_tree.children.resize(src_cache->cache.max_used());

    for (auto& child : src_cache->cache) {
        const auto child_id = src_cache->cache.get_id(child);
        const auto compo_id = child.compo_id;

        if (ids.exists(compo_id)) {
            const auto tn_id = make_tree_recursive(
              sc, ids, fs, new_tree, compo_id,
              src_cache->cache_names[child_id].sv());

            if (not tn_id)
                return tn_id.error();

            new_tree.children[child_id].set(
              sc.pj.tree_nodes.try_to_get(*tn_id));
        }
    }

    new_tree.unique_id_to_model_id.sort();
    new_tree.model_id_to_unique_id.sort();
    new_tree.unique_id_to_tree_node_id.sort();

    return success();
}

static status make_tree_recursive(project_to_simulation&  sc,
                                  const component_access& ids,
                                  const file_access&      fs,
                                  tree_node&              new_tree,
                                  const graph_component&  src) noexcept
{
    const auto  src_id    = ids.graph_components.get_id(src);
    const auto* src_cache = sc.graph_caches.get(src_id);
    fatal::ensure(src_cache);

    new_tree.children.resize(src_cache->cache.max_used());

    for (auto& child : src_cache->cache) {
        const auto child_id = src_cache->cache.get_id(child);
        const auto compo_id = child.compo_id;

        if (ids.exists(compo_id)) {
            auto tn_id = make_tree_recursive(
              sc, ids, fs, new_tree, compo_id,
              src_cache->cache_names[child_id].sv());

            if (not tn_id.has_value())
                return tn_id.error();

            new_tree.children[child_id].set(
              sc.pj.tree_nodes.try_to_get(*tn_id));
        }
    }

    new_tree.unique_id_to_model_id.sort();
    new_tree.model_id_to_unique_id.sort();
    new_tree.unique_id_to_tree_node_id.sort();

    return success();
}

static bool external_sources_reserve_add(const external_source_definition& src,
                                         external_source& dst) noexcept
{
    std::array<unsigned, 4> more_reserve{};
    const auto&             srcs = src.data
                         .get<external_source_definition::source_element>();

    for (const auto id : src.data)
        ++more_reserve[ordinal(srcs[id].type)];

    return data_array_reserve_add(dst.constant_sources, more_reserve[0]) and
           data_array_reserve_add(dst.binary_file_sources, more_reserve[1]) and
           data_array_reserve_add(dst.text_file_sources, more_reserve[2]) and
           data_array_reserve_add(dst.random_sources, more_reserve[3]);
}

static status external_source_copy(const file_access&                fs,
                                   vector<mod_to_sim_srcs>&          v,
                                   const external_source_definition& src,
                                   external_source& dst) noexcept
{
    if (not external_sources_reserve_add(src, dst) or
        not vector_reserve_add(v, src.data.size()))
        return make_error(project_errc::memory_error);

    const auto&
      src_elems = src.data.get<external_source_definition::source_element>();
    const auto& src_names = src.data.get<name_str>();

    for (const auto id : src.data) {
        switch (src_elems[id].type) {
        case source_type::constant: {
            auto& n_src   = src_elems[id].cst;
            auto& n_res   = dst.constant_sources.alloc(n_src.data);
            n_res.name    = src_names[id];
            auto n_res_id = dst.constant_sources.get_id(n_res);

            v.emplace_back(id, n_res_id);
        } break;

        case source_type::binary_file: {
            auto& n_src = src_elems[id].bin;

            const auto p = fs.get_fs_path(n_src.file).value_or(path{});

            auto& n_res   = dst.binary_file_sources.alloc(p);
            n_res.name    = src_names[id];
            auto n_res_id = dst.binary_file_sources.get_id(n_res);

            v.emplace_back(id, n_res_id);

        } break;

        case source_type::text_file: {
            auto& n_src = src_elems[id].txt;

            const auto p = fs.get_fs_path(n_src.file).value_or(path{});

            auto& n_res   = dst.text_file_sources.alloc(p);
            n_res.name    = src_names[id];
            auto n_res_id = dst.text_file_sources.get_id(n_res);

            v.emplace_back(id, n_res_id);
        } break;

        case source_type::random: {
            auto& n_src   = src_elems[id].rnd;
            auto& n_res   = dst.random_sources.alloc(n_src.type, n_src.reals,
                                                     n_src.ints);
            n_res.name    = src_names[id];
            auto n_res_id = dst.random_sources.get_id(n_res);

            v.emplace_back(id, n_res_id);
        } break;
        }
    }

    return success();
}

static status make_tree_recursive(
  [[maybe_unused]] project_to_simulation& sc,
  [[maybe_unused]] const component_access&,
  [[maybe_unused]] const file_access&,
  [[maybe_unused]] tree_node&           new_tree,
  [[maybe_unused]] const hsm_component& src) noexcept
{
    debug::ensure(sc.pj.sim.hsms.can_alloc());

    return success();
}

static status update_external_source(project_to_simulation&  sc,
                                     const file_access&      fs,
                                     const component_access& ids,
                                     const component_id      compo_id) noexcept
{
    if (const auto* exist = sc.srcs_mod_to_sim.get(compo_id); not exist) {
        debug::ensure(ids.exists(compo_id));
        auto& compo = ids.components[compo_id];

        if (not compo.srcs.data.empty()) {
            external_sources_reserve_add(compo.srcs, sc.pj.sim.srcs);
            sc.srcs_mod_to_sim.data.emplace_back(compo_id,
                                                 vector<mod_to_sim_srcs>());
            vector_reserve_add(sc.srcs_mod_to_sim.data.back().value,
                               compo.srcs.data.size());

            irt_check(external_source_copy(fs,
                                           sc.srcs_mod_to_sim.data.back().value,
                                           compo.srcs, sc.pj.sim.srcs));

            sc.srcs_mod_to_sim.sort();
        }
    }

    return success();
}

static auto make_tree_recursive(project_to_simulation&  sc,
                                const component_access& ids,
                                const file_access&      fs,
                                tree_node&              parent,
                                const component_id      compo_id,
                                const std::string_view  unique_id) noexcept
  -> expected<tree_node_id>
{
    if (not sc.pj.tree_nodes.can_alloc(1))
        return make_error(project_errc::memory_error);

    debug::ensure(ids.exists(compo_id));

    // A file or an editor can make a component contain itself: without this
    // check the tree would grow until the memory or the stack is exhausted.
    for (const auto* tn = &parent; tn; tn = tn->tree.get_parent())
        if (tn->id == compo_id)
            return make_error(project_errc::component_recursive);

    auto&      new_tree = sc.pj.tree_nodes.alloc(compo_id, unique_id);
    const auto tn_id    = sc.pj.tree_nodes.get_id(new_tree);
    new_tree.tree.set_id(&new_tree);
    new_tree.tree.parent_to(parent.tree);

    const auto& compo = ids.components[compo_id];

    irt_check(update_external_source(sc, fs, ids, compo_id));

    switch (compo.type) {
    case component_type::generic: {
        auto s_id = compo.id.generic_id;
        if (auto* s = ids.generic_components.try_to_get(s_id); s)
            irt_check(make_tree_recursive(sc, ids, fs, new_tree, *s));
        parent.unique_id_to_tree_node_id.data.emplace_back(name_str(unique_id),
                                                           tn_id);
    } break;

    case component_type::grid: {
        auto g_id = compo.id.grid_id;
        if (auto* g = ids.grid_components.try_to_get(g_id); g)
            irt_check(make_tree_recursive(sc, ids, fs, new_tree, *g));
        parent.unique_id_to_tree_node_id.data.emplace_back(name_str(unique_id),
                                                           tn_id);
    } break;

    case component_type::graph: {
        auto g_id = compo.id.graph_id;
        if (auto* g = ids.graph_components.try_to_get(g_id); g)
            irt_check(make_tree_recursive(sc, ids, fs, new_tree, *g));
        parent.unique_id_to_tree_node_id.data.emplace_back(name_str(unique_id),
                                                           tn_id);
    } break;

    case component_type::none:
        break;

    case component_type::hsm:
        break;

    case component_type::simulation:
        break;
    }

    return sc.pj.tree_nodes.get_id(new_tree);
}

static status simulation_copy_connections(const vector<model_port>& inputs,
                                          const vector<model_port>& outputs,
                                          simulation& sim) noexcept
{
    for (auto src : outputs) {
        for (auto dst : inputs) {
            if (auto ret = sim.connect(sim.models.get(src.mdl), src.port,
                                       sim.models.get(dst.mdl), dst.port);
                !ret)
                return ret.error();
        }
    }

    return success();
}

static auto grid_child(const grid_component&       grid,
                       const grid_component_cache& cache,
                       const i32                   row,
                       const i32                   col) noexcept -> child_id
{
    if (row < 0 or row >= grid.row() or col < 0 or col >= grid.column())
        return undefined<child_id>();

    const auto idx = grid.pos(row, col);

    return std::cmp_less(idx, cache.by_position.size()) ? cache.by_position[idx]
                                                        : undefined<child_id>();
}

static auto graph_child(const component_access&      ids,
                        const graph_component&       graph,
                        const graph_component_cache& cache,
                        const graph_node_id          v) noexcept -> child_id
{
    const auto* g = ids.graph_of(graph);
    if (not g or not g->nodes.exists(v))
        return undefined<child_id>();

    return std::cmp_less(get_index(v), cache.by_node.size())
             ? cache.by_node[v]
             : undefined<child_id>();
}

static void get_input_models(vector<model_port>&          inputs,
                             const project_to_simulation& sc,
                             const component_access&      ids,
                             const tree_node&             tn,
                             const port_id                p) noexcept;

static void get_input_models(vector<model_port>&          inputs,
                             const project_to_simulation& sc,
                             const component_access&      ids,
                             const tree_node&             tn,
                             const generic_component&     gen,
                             const port_id                p) noexcept
{
    for (const auto& con : gen.input_connections) {
        if (con.x != p)
            continue;

        auto* child = gen.children.try_to_get(con.dst);
        if (not child)
            continue;

        if (child->type == child_type::model) {
            debug::ensure(tn.children[con.dst].mdl);

            inputs.emplace_back(tn.children[con.dst].mdl, con.port.model);
        } else if (tn.children[con.dst].is_tree_node()) {
            get_input_models(inputs, sc, ids, *tn.children[con.dst].tn,
                             con.port.compo);
        }
    }
}

static void get_input_models(vector<model_port>&          inputs,
                             const project_to_simulation& sc,
                             const component_access&      ids,
                             const tree_node&             tn,
                             const graph_component&       graph,
                             const graph_component_cache& cache,
                             const port_id                p) noexcept
{
    for (const auto& con : graph.input_connections) {
        if (con.x != p)
            continue;

        const auto ch_id = graph_child(ids, graph, cache, con.v);
        if (is_undefined(ch_id))
            continue;

        if (not tn.children[ch_id].is_tree_node())
            continue;
        get_input_models(inputs, sc, ids, *tn.children[ch_id].tn, con.id);
    }
}

static void get_input_models(vector<model_port>&          inputs,
                             const project_to_simulation& sc,
                             const component_access&      ids,
                             const tree_node&             tn,
                             const grid_component&        grid,
                             const grid_component_cache&  cache,
                             const port_id                p) noexcept
{
    for (const auto& con : grid.input_connections) {
        if (con.x != p)
            continue;

        const auto ch_id = grid_child(grid, cache, con.row, con.col);
        if (is_undefined(ch_id))
            continue;

        if (not tn.children[ch_id].is_tree_node())
            continue;
        get_input_models(inputs, sc, ids, *tn.children[ch_id].tn, con.id);
    }
}

static void get_output_models(vector<model_port>&          outputs,
                              const project_to_simulation& sc,
                              const component_access&      ids,
                              const tree_node&             tn,
                              const port_id                p) noexcept;

static component_id child_component_of(
  const generic_component::child& c) noexcept
{
    return c.type == child_type::component ? c.id.compo_id
                                           : undefined<component_id>();
}

static component_id child_component_of(const graph_component::child& c) noexcept
{
    return c.compo_id;
}

static component_id child_component_of(const grid_component::child& c) noexcept
{
    return c.compo_id;
}

/// The port of the child component @a child linked by the pack @a con: its
/// port for a pack of this component, its port named @c child_port_name for a
/// pack without component.
template<bool IsInput>
static port_id pack_port(const component_access& ids,
                         const connection_pack&  con,
                         const component_id      child) noexcept
{
    if (is_defined(con.child_component))
        return child == con.child_component ? con.child_port
                                            : undefined<port_id>();

    if (not ids.exists(child))
        return undefined<port_id>();

    const auto& compo = ids.components[child];
    return IsInput ? compo.get_x(con.child_port_name.sv())
                   : compo.get_y(con.child_port_name.sv());
}

template<bool IsInput, typename Children>
static void get_pack_models(vector<model_port>&              models,
                            const project_to_simulation&     sc,
                            const component_access&          ids,
                            const tree_node&                 tn,
                            std::span<const connection_pack> packs,
                            const port_id                    p,
                            const Children&                  children) noexcept
{
    // A graph has thousands of children of a few components: the port of each
    // component is searched once.
    struct resolved {
        component_id compo;
        port_id      port;
    };
    std::array<resolved, 16> cache{};

    for (const auto& con : packs) {
        if (con.parent_port != p)
            continue;

        std::size_t cached = 0;
        for (const auto& c : children) {
            const auto child = child_component_of(c);
            if (is_undefined(child))
                continue;

            auto port = undefined<port_id>();
            auto it   = std::find_if(
              cache.begin(), cache.begin() + cached,
              [&](const resolved& r) noexcept { return r.compo == child; });
            if (it != cache.begin() + cached) {
                port = it->port;
            } else {
                port = pack_port<IsInput>(ids, con, child);
                if (cached < cache.size())
                    cache[cached++] = { child, port };
            }

            if (is_undefined(port))
                continue;

            const auto idx = get_index(children.get_id(c));
            if (not tn.children[idx].is_tree_node())
                continue;

            if constexpr (IsInput)
                get_input_models(models, sc, ids, *tn.children[idx].tn, port);
            else
                get_output_models(models, sc, ids, *tn.children[idx].tn, port);
        }
    }
}

static void get_input_models(vector<model_port>&          inputs,
                             const project_to_simulation& sc,
                             const component_access&      ids,
                             const tree_node&             tn,
                             const port_id                p) noexcept
{
    if (not ids.exists(tn.id))
        return;

    const auto& compo = ids.components[tn.id];

    switch (compo.type) {
    case component_type::generic: {
        if (auto* g = ids.generic_components.try_to_get(compo.id.generic_id)) {
            get_input_models(inputs, sc, ids, tn, *g, p);
            get_pack_models<true>(inputs, sc, ids, tn,
                                  compo.input_connection_pack, p, g->children);
        }
    } break;

    case component_type::graph: {
        if (auto* g = ids.graph_components.try_to_get(compo.id.graph_id)) {
            const auto* gcache = sc.graph_caches.get(compo.id.graph_id);
            fatal::ensure(gcache);
            get_input_models(inputs, sc, ids, tn, *g, *gcache, p);
            get_pack_models<true>(inputs, sc, ids, tn,
                                  compo.input_connection_pack, p,
                                  gcache->cache);
        }

    } break;

    case component_type::grid: {
        if (auto* g = ids.grid_components.try_to_get(compo.id.grid_id)) {
            const auto* gcache = sc.grid_caches.get(compo.id.grid_id);
            fatal::ensure(gcache);
            get_input_models(inputs, sc, ids, tn, *g, *gcache, p);
            get_pack_models<true>(inputs, sc, ids, tn,
                                  compo.input_connection_pack, p,
                                  gcache->cache);
        }
    } break;

    case component_type::hsm:
    case component_type::none:
    case component_type::simulation:
        break;
    }
}

static void get_output_models(vector<model_port>&          outputs,
                              const project_to_simulation& sc,
                              const component_access&      ids,
                              const tree_node&             tn,
                              const port_id                p) noexcept;

static void get_output_models(vector<model_port>&          outputs,
                              const project_to_simulation& sc,
                              const component_access&      ids,
                              const tree_node&             tn,
                              const generic_component&     gen,
                              const port_id                p) noexcept
{
    for (const auto& con : gen.output_connections) {
        if (con.y != p)
            continue;

        auto* child = gen.children.try_to_get(con.src);
        if (not child)
            continue;

        if (child->type == child_type::model) {
            debug::ensure(tn.children[con.src].mdl);

            outputs.emplace_back(tn.children[con.src].mdl, con.port.model);
        } else if (tn.children[con.src].is_tree_node()) {
            get_output_models(outputs, sc, ids, *tn.children[con.src].tn,
                              con.port.compo);
        }
    }
}

static void get_output_models(vector<model_port>&          outputs,
                              const project_to_simulation& sc,
                              const component_access&      ids,
                              const tree_node&             tn,
                              const graph_component&       graph,
                              const graph_component_cache& cache,
                              const port_id                p) noexcept
{
    for (const auto& con : graph.output_connections) {
        if (con.y != p)
            continue;

        const auto ch_id = graph_child(ids, graph, cache, con.v);
        if (is_undefined(ch_id))
            continue;

        if (not tn.children[ch_id].is_tree_node())
            continue;
        get_output_models(outputs, sc, ids, *tn.children[ch_id].tn, con.id);
    }
}

static void get_output_models(vector<model_port>&          outputs,
                              const project_to_simulation& sc,
                              const component_access&      ids,
                              const tree_node&             tn,
                              const grid_component&        grid,
                              const grid_component_cache&  cache,
                              const port_id                p) noexcept
{
    for (const auto& con : grid.output_connections) {
        if (con.y != p)
            continue;

        const auto ch_id = grid_child(grid, cache, con.row, con.col);
        if (is_undefined(ch_id))
            continue;

        if (not tn.children[ch_id].is_tree_node())
            continue;
        get_output_models(outputs, sc, ids, *tn.children[ch_id].tn, con.id);
    }
}

static void get_output_models(vector<model_port>&          outputs,
                              const project_to_simulation& sc,
                              const component_access&      ids,
                              const tree_node&             tn,
                              const port_id                p) noexcept
{
    if (not ids.exists(tn.id))
        return;

    const auto& compo = ids.components[tn.id];

    switch (compo.type) {
    case component_type::generic: {
        if (auto* g = ids.generic_components.try_to_get(compo.id.generic_id)) {
            get_output_models(outputs, sc, ids, tn, *g, p);
            get_pack_models<false>(outputs, sc, ids, tn,
                                   compo.output_connection_pack, p,
                                   g->children);
        }
    } break;

    case component_type::graph: {
        if (auto* g = ids.graph_components.try_to_get(compo.id.graph_id)) {
            const auto* gcache = sc.graph_caches.get(compo.id.graph_id);
            fatal::ensure(gcache);
            get_output_models(outputs, sc, ids, tn, *g, *gcache, p);
            get_pack_models<false>(outputs, sc, ids, tn,
                                   compo.output_connection_pack, p,
                                   gcache->cache);
        }
    } break;

    case component_type::grid: {
        if (auto* g = ids.grid_components.try_to_get(compo.id.grid_id)) {
            const auto* gcache = sc.grid_caches.get(compo.id.grid_id);
            fatal::ensure(gcache);
            get_output_models(outputs, sc, ids, tn, *g, *gcache, p);
            get_pack_models<false>(outputs, sc, ids, tn,
                                   compo.output_connection_pack, p,
                                   gcache->cache);
        }
    } break;

    case component_type::hsm:
    case component_type::none:
    case component_type::simulation:
        break;
    }
}

/** Build the cache table @a sum_connections and for both input and output.
 * For each input port of type @a sum add a @a
 * sum_connection struct. These structs will be fill during the
 * component connections construct. */
static auto prepare_sum_connections(
  tree_node&                                   tree,
  const data_array<connection, connection_id>& connections,
  project_to_simulation&                       sc,
  const component_access&                      ids) -> status
{
    sc.sum_input_connections.clear();
    sc.sum_output_connections.clear();
    sc.sum_input_sources.clear();
    sc.sum_output_sources.clear();
    sc.sum_input_destinations.clear();
    sc.sum_output_destinations.clear();

    for (const auto& cnx : connections) {
        if (tree.is_tree_node(cnx.dst)) {
            const auto  dst_idx  = get_index(cnx.dst);
            auto*       tn       = tree.children[dst_idx].tn;
            const auto  compo_id = tn->id;
            const auto  port_id  = cnx.index_dst.compo;
            const auto& c        = ids.components[compo_id];

            if (c.x.exists(port_id)) {
                if (c.x.get<port_option>(port_id) == port_option::sum) {
                    if (not sc.sum_input_connections.can_alloc(1) and
                        not sc.sum_input_connections.grow<2, 1>())
                        return make_error(project_errc::memory_error);

                    sc.sum_input_connections.emplace_back(tn, port_id);
                }
            }
        }

        if (tree.is_tree_node(cnx.src)) {
            const auto  src_idx  = get_index(cnx.src);
            auto*       tn       = tree.children[src_idx].tn;
            const auto  compo_id = tn->id;
            const auto  port_id  = cnx.index_src.compo;
            const auto& c        = ids.components[compo_id];

            if (c.y.exists(port_id)) {
                if (c.y.get<port_option>(port_id) == port_option::sum) {
                    if (not sc.sum_output_connections.can_alloc(1) and
                        not sc.sum_output_connections.grow<2, 1>())
                        return make_error(project_errc::memory_error);

                    sc.sum_output_connections.emplace_back(tn, port_id);
                }
            }
        }
    }

    // Sorted and unique: a graph of a hundred thousand nodes has millions of
    // connections, a linear search for each one is quadratic.
    for (auto* vec :
         { &sc.sum_input_connections, &sc.sum_output_connections }) {
        std::sort(vec->begin(), vec->end());
        vec->erase(std::unique(vec->begin(), vec->end()), vec->end());
    }

    return success();
};

/** Get the @a port_option of the @a p_id port of the @a compo_id
 * component. */
static auto get_input_connection_type(const component_access& ids,
                                      const component_id      compo_id,
                                      const port_id&          p_id) noexcept
  -> port_option
{
    debug::ensure(ids.exists(compo_id));

    return ids.components[compo_id].x.get<port_option>(p_id);
}

/** Get the @a port_option of the @a p_id port of the @a compo_id
 * component. */
static auto get_output_connection_type(const component_access& ids,
                                       const component_id      compo_id,
                                       const port_id&          p_id) noexcept
  -> port_option
{
    debug::ensure(ids.exists(compo_id));

    return ids.components[compo_id].y.get<port_option>(p_id);
}

/** Adds @a qss3_sum_4 connections in place of the @a port to sum all the
 * input connection of the component @a compo.
 *
 * From a component graph:
 * @code
 * ┌───┐
 * │a  ┼───┐     ┌───────────────┐
 * └───┘   │     │               │
 * ┌───┐   │     │               │
 * │b  ┼───┤     │    ┌─────┐    │
 * └───┘   │     │    │ X   │    │
 * ┌───┐   │     │    │     │    │
 * │c  ┼───┼────►│    └─────┘    │
 * └───┘   │     │sum            │
 * ┌───┐   │     │               │
 * │d  ┼───┤     │               │
 * └───┘   │     │     component │
 * ┌───┐   │     └───────────────┘
 * │e  ┼───┘
 * └───┘
 * @endcode
 *
 * To the simulation graph:
 * @code
 * ┌───┐
 * │a  ┼────┐
 * └───┘    │  ┌───┐
 * ┌───┐    └──┼s  │
 * │b  ┼───────┼u  ┼┐          ┌──────┐
 * └───┘    ┌──┼m  ││          │ X    │
 * ┌───┐    │┌─┼1  ││        ┌─┼      │
 * │c  ┼────┘│ └───┘│ ┌───┐  │ └──────┘
 * └───┘     │      └─┤s  │  │
 * ┌───┐     │        │u  ┼──┘
 * │d  ┼─────┘    ┌───┼m  │
 * └───┘          │   │2  │
 * ┌───┐          │   └───┘
 * │e  ┼──────────┘
 * └───┘
 * @endcode
 */
static status simulation_copy_sum_connections(
  const vector<model_port>& inputs,
  const vector<model_port>& outputs,
  const tree_node&          tn,
  const port_id             p_id,
  const bool                is_input_port,
  vector<sum_connection>&   connections,
  vector<sum_source>&       sources,
  vector<sum_source>*       native_destinations,
  simulation&               sim) noexcept
{
    auto it = std::ranges::partition_point(
      connections,
      [&](const auto& elem) noexcept { return elem.is_less(&tn, p_id); });

    debug::ensure(it != connections.end() and it->is_equal(&tn, p_id));
    if (it == connections.end() or not it->is_equal(&tn, p_id))
        return success();

    const auto sum = static_cast<u32>(it - connections.begin());

    return is_input_port
             ? it->add_connection(sim, true, inputs, outputs, sources,
                                  native_destinations, sum)
             : it->add_connection(sim, false, outputs, inputs, sources,
                                  native_destinations, sum);
}

/// The elements of the sum @a sum in @a sorted, sorted by sum.
static auto sum_group(const std::span<const sum_source> sorted,
                      const u32 sum) noexcept -> std::span<const sum_source>
{
    const auto [first, last] = std::equal_range(
      sorted.begin(), sorted.end(),
      sum_source(sum, model_port(undefined<model_id>(), 0)));

    return std::span<const sum_source>(first, last);
}

static status connect_sum_sources(vector<sum_connection>& connections,
                                  vector<sum_source>&     sources,
                                  vector<sum_source>&     native_destinations,
                                  simulation&             sim) noexcept
{
    std::stable_sort(sources.begin(), sources.end());
    std::stable_sort(native_destinations.begin(), native_destinations.end());

    const auto all = std::span<const sum_source>(sources.data(),
                                                 sources.size());
    const auto destinations = std::span<const sum_source>(
      native_destinations.data(), native_destinations.size());

    for (auto first = all.begin(); first != all.end();) {
        const auto last = std::find_if(
          first, all.end(), [&](const auto& s) { return s.sum != first->sum; });
        const auto group = std::span<const sum_source>(first, last);

        if (const auto native = sum_group(destinations, first->sum);
            not native.empty())
            irt_check(
              sum_connection::connect_native_sources(sim, group, native));
        else
            irt_check(connections[first->sum].connect_sources(sim, group));

        first = last;
    }

    return success();
}

template<typename Child>
static status simulation_copy_connections(
  project_to_simulation&                       sc,
  const component_access&                      ids,
  tree_node&                                   tree,
  const data_array<Child, child_id>&           children,
  const data_array<connection, connection_id>& connections) noexcept
{
    if (auto ret = prepare_sum_connections(tree, connections, sc, ids); not ret)
        return ret.error();

    for (const auto& cnx : connections) {
        sc.inputs.clear();
        sc.outputs.clear();

        auto* src = children.try_to_get(cnx.src);
        auto* dst = children.try_to_get(cnx.dst);

        debug::ensure(src and dst);

        if (not src or not dst)
            continue;

        const auto src_idx = get_index(cnx.src);
        const auto dst_idx = get_index(cnx.dst);

        // A child whose component was freed has no tree node: its
        // connections are dropped and the rest of the project is built.
        if (tree.children[src_idx].type == tree_node::child_node::type::empty or
            tree.children[dst_idx].type == tree_node::child_node::type::empty) {
            log(log_level::warning, [](auto& m) noexcept {
                m = "project: skip a connection with an unknown component";
            });
            continue;
        }

        auto       src_port    = undefined<port_id>();
        auto       dst_port    = undefined<port_id>();
        auto       input_type  = port_option::classic;
        auto       output_type = port_option::classic;
        tree_node* src_tn      = nullptr;
        tree_node* dst_tn      = nullptr;

        if (tree.is_model(cnx.src)) {
            sc.outputs.emplace_back(tree.children[src_idx].mdl,
                                    cnx.index_src.model);
        } else {
            src_port = cnx.index_src.compo;
            src_tn   = tree.children[src_idx].tn;
            get_output_models(sc.outputs, sc, ids, *src_tn, src_port);
            output_type = get_output_connection_type(ids, src_tn->id, src_port);
        }

        if (tree.is_model(cnx.dst)) {
            sc.inputs.emplace_back(tree.children[dst_idx].mdl,
                                   cnx.index_dst.model);
        } else {
            dst_port = cnx.index_dst.compo;
            dst_tn   = tree.children[dst_idx].tn;
            get_input_models(sc.inputs, sc, ids, *dst_tn, dst_port);
            input_type = get_input_connection_type(ids, dst_tn->id, dst_port);
        }

        if (input_type == port_option::sum and output_type == port_option::sum)
            return make_error(project_errc::connection_between_sum_ports);

        if (input_type == port_option::sum) {
            irt_check(simulation_copy_sum_connections(
              sc.inputs, sc.outputs, *dst_tn, dst_port, true,
              sc.sum_input_connections, sc.sum_input_sources,
              sc.pj.native_sum_ports ? &sc.sum_input_destinations : nullptr,
              sc.pj.sim));
        } else if (output_type == port_option::sum) {
            irt_check(simulation_copy_sum_connections(
              sc.inputs, sc.outputs, *src_tn, src_port, false,
              sc.sum_output_connections, sc.sum_output_sources,
              sc.pj.native_sum_ports ? &sc.sum_output_destinations : nullptr,
              sc.pj.sim));
        } else {
            irt_check(
              simulation_copy_connections(sc.inputs, sc.outputs, sc.pj.sim));
        }
    }

    irt_check(connect_sum_sources(sc.sum_input_connections,
                                  sc.sum_input_sources,
                                  sc.sum_input_destinations, sc.pj.sim));

    return connect_sum_sources(sc.sum_output_connections, sc.sum_output_sources,
                               sc.sum_output_destinations, sc.pj.sim);
}

static status simulation_copy_connections(project_to_simulation&  sc,
                                          const component_access& ids,
                                          tree_node&              tree,
                                          const component_id      compo_id)
{
    debug::ensure(ids.exists(compo_id));

    const auto& compo = ids.components[compo_id];

    switch (compo.type) {
    case component_type::generic:
        if (auto* g = ids.generic_components.try_to_get(compo.id.generic_id)) {
            return simulation_copy_connections(sc, ids, tree, g->children,
                                               g->connections);
        }
        break;

    case component_type::grid:
        if (ids.grid_components.try_to_get(compo.id.grid_id)) {
            const auto* gcache = sc.grid_caches.get(compo.id.grid_id);
            fatal::ensure(gcache);

            return simulation_copy_connections(sc, ids, tree, gcache->cache,
                                               gcache->cache_connections);
        }
        break;

    case component_type::graph:
        if (ids.graph_components.try_to_get(compo.id.graph_id)) {
            const auto* gcache = sc.graph_caches.get(compo.id.graph_id);
            fatal::ensure(gcache);

            return simulation_copy_connections(sc, ids, tree, gcache->cache,
                                               gcache->cache_connections);
        }
        break;

    case component_type::none:
        break;

    case component_type::hsm:
        break;

    case component_type::simulation:
        break;
    }

    return success();
}

static status simulation_copy_connections(project_to_simulation&  sc,
                                          const component_access& ids,
                                          tree_node&              head) noexcept
{
    sc.stack.clear();
    sc.stack.emplace_back(&head);

    while (not sc.stack.empty()) {
        auto cur = sc.stack.back();
        sc.stack.pop_back();

        if (ids.exists(cur->id))
            irt_check(simulation_copy_connections(sc, ids, *cur, cur->id));

        if (auto* sibling = cur->tree.get_sibling(); sibling)
            sc.stack.emplace_back(sibling);

        if (auto* child = cur->tree.get_child(); child)
            sc.stack.emplace_back(child);
    }

    return success();
}

static auto make_tree_from(project_to_simulation&  sc,
                           const component_access& ids,
                           const file_access&      fs,
                           const component_id      parent) noexcept
  -> expected<tree_node_id>
{
    if (not sc.pj.tree_nodes.can_alloc(1))
        return make_error(project_errc::memory_error);

    const auto& compo    = ids.components[parent];
    auto&       new_tree = sc.pj.tree_nodes.alloc(parent, std::string_view{});
    new_tree.tree.set_id(&new_tree);
    new_tree.unique_id = "root";

    if (const auto nb = compo.srcs.data.size(); nb > 0) {
        external_sources_reserve_add(compo.srcs, sc.pj.sim.srcs);

        sc.srcs_mod_to_sim.data.emplace_back(parent, vector<mod_to_sim_srcs>());

        vector_reserve_add(sc.srcs_mod_to_sim.data.back().value, nb);

        irt_check(external_source_copy(fs, sc.srcs_mod_to_sim.data.back().value,
                                       compo.srcs, sc.pj.sim.srcs));
    }

    switch (compo.type) {
    case component_type::generic: {
        auto s_id = compo.id.generic_id;
        if (auto* s = ids.generic_components.try_to_get(s_id))
            irt_check(make_tree_recursive(sc, ids, fs, new_tree, *s));
    } break;

    case component_type::grid: {
        auto g_id = compo.id.grid_id;
        if (auto* g = ids.grid_components.try_to_get(g_id))
            irt_check(make_tree_recursive(sc, ids, fs, new_tree, *g));
    } break;

    case component_type::graph: {
        auto g_id = compo.id.graph_id;
        if (auto* g = ids.graph_components.try_to_get(g_id))
            irt_check(make_tree_recursive(sc, ids, fs, new_tree, *g));
    } break;

    case component_type::hsm: {
        auto h_id = compo.id.hsm_id;
        if (auto* h = ids.hsm_components.try_to_get(h_id))
            irt_check(make_tree_recursive(sc, ids, fs, new_tree, *h));
        break;
    }

    case component_type::none:
        break;

    case component_type::simulation:
        break;
    }

    return sc.pj.tree_nodes.get_id(new_tree);
}

expected<project> project::load(const file_access&      fs,
                                const component_access& cs,
                                const file_path_id      file_id) noexcept
{
    const auto filename = make_file(fs, file_id);
    if (not filename.has_value())
        return make_error(project_errc::file_access_error);

    auto file = file::open(*filename, file_mode{ file_open_options::read });
    if (not file.has_value())
        return file.error();

    project pj{};
    pj.project_file = file_id;
    const auto ret  = load_project(pj, fs, cs, *file, filename->sv());

    return ret.has_value() ? expected<project>{ std::move(pj) } : ret.error();
}

status project::load(const file_access&      fs,
                     const component_access& ids) noexcept
{
    clear();

    if (const auto filename = make_file(fs, project_file);
        filename.has_value()) {
        auto file = file::open(*filename, file_mode{ file_open_options::read });

        if (file.has_value()) {
            return load_project(*this, fs, ids, *file, filename->sv());
        } else
            return file.error();
    }

    return make_error(project_errc::file_access_error);
}

status project::save(const file_access&      fs,
                     const component_access& ids) noexcept
{
    if (const auto filename = make_file(fs, project_file);
        filename.has_value()) {
        auto file = file::open(*filename,
                               file_mode{ file_open_options::write });

        if (file.has_value()) {
            return save_project(*this, fs, ids, *file,
                                json_pretty_print::indent_2_one_line_array);
        } else
            return file.error();
    }

    return make_error(project_errc::file_access_error);
}

struct required_data {
    std::size_t tree_node_nb{ 1u };
    std::size_t model_nb{ 0u };
    std::size_t hsm_nb{ 0u };

    constexpr friend required_data operator+(const required_data lhs,
                                             const required_data rhs) noexcept
    {
        return { lhs.tree_node_nb + rhs.tree_node_nb,
                 lhs.model_nb + rhs.model_nb, lhs.hsm_nb + rhs.hsm_nb };
    }

    constexpr required_data& operator+=(const required_data other) noexcept
    {
        tree_node_nb += other.tree_node_nb;
        model_nb += other.model_nb;
        hsm_nb += other.hsm_nb;

        return *this;
    }
};

class treenode_require_computer
{
public:
    table<component_id, required_data> map;

    // The components being computed, from the top: one found again contains
    // itself and would recurse until the stack is exhausted.
    vector<component_id> path;
    bool                 recursive = false;

    required_data compute(const component_access&  ids,
                          const generic_component& g) noexcept
    {
        required_data ret;

        for (const auto& ch : g.children) {
            if (ch.type == child_type::component) {

                if (ids.exists(ch.id.compo_id))
                    ret += compute(ids, ch.id.compo_id);
            } else {
                ++ret.model_nb;
            }
        }

        return ret;
    }

    required_data compute(const component_access& ids,
                          const grid_component&   g) noexcept
    {
        required_data ret;

        for (const auto& use : g.uses()) {
            if (not ids.exists(use.id))
                continue;

            const auto one   = compute(ids, use.id);
            const auto count = static_cast<std::size_t>(use.count);
            ret.tree_node_nb += one.tree_node_nb * count;
            ret.model_nb += one.model_nb * count;
            ret.hsm_nb += one.hsm_nb * count;
        }

        return ret;
    }

    required_data compute(const component_access& ids,
                          const graph_component&  g) noexcept
    {
        required_data ret;

        const auto* graph = ids.graph_of(g);
        if (not graph)
            return ret;

        for (const auto id : graph->nodes) {
            const auto idx = get_index(id);

            if (ids.exists(graph->node_components[idx]))
                ret += compute(ids, graph->node_components[idx]);
        }

        return ret;
    }

    required_data compute(const component_access& ids,
                          const component_id      c_id) noexcept
    {
        required_data ret{ .tree_node_nb = 1 };
        const auto&   c = ids.components[c_id];

        if (recursive or std::ranges::find(path, c_id) != path.end()) {
            recursive = true;
            return ret;
        }

        if (auto* ptr = map.get(c_id)) {
            ret = *ptr;
        } else {
            path.emplace_back(c_id);

            switch (c.type) {
            case component_type::generic: {
                auto s_id = c.id.generic_id;
                if (auto* s = ids.generic_components.try_to_get(s_id); s)
                    ret += compute(ids, *s);
            } break;

            case component_type::grid: {
                auto g_id = c.id.grid_id;
                if (auto* g = ids.grid_components.try_to_get(g_id); g)
                    ret += compute(ids, *g);
            } break;

            case component_type::graph: {
                auto g_id = c.id.graph_id;
                if (auto* g = ids.graph_components.try_to_get(g_id); g)
                    ret += compute(ids, *g);
            } break;

            case component_type::hsm:
                ret.hsm_nb++;
                break;

            case component_type::none:
                break;

            case component_type::simulation:
                break;
            }

            path.pop_back();
            map.set(c_id, ret);
        }

        return ret;
    }

public:
    /** Compute the number of @c tree_node required to load the component @c
     * into the @c project and estimates number of @c irt::model and @c
     * @c irt::hierarchical_state_machine, @c irt::simulation to fill the @C
     * irt::simulation structures. */
    static expected<required_data> compute_memory_required(
      const component_access& ids,
      const component_id      c) noexcept
    {
        treenode_require_computer trc;

        if (not ids.exists(c))
            return required_data{};

        const auto ret = trc.compute(ids, c);
        if (trc.recursive)
            return make_error(project_errc::component_recursive);

        return ret;
    }
};

static expected<std::pair<tree_node_id, component_id>> set_project_from_hsm(
  project_to_simulation&  sc,
  const component_access& ids,
  const file_access& /*fs*/,
  const component_id compo_id) noexcept
{
    if (not sc.pj.tree_nodes.can_alloc(1))
        return make_error(project_errc::memory_error);

    auto& compo = ids.components[compo_id];
    auto& tn    = sc.pj.tree_nodes.alloc(compo_id, std::string_view{});
    tn.tree.set_id(&tn);

    auto* com_hsm = ids.hsm_components.try_to_get(compo.id.hsm_id);
    if (not com_hsm)
        return make_error(project_errc::component_unknown);

    const auto sim_hsm_id = sc.get(ids, compo.id.hsm_id);
    if (sim_hsm_id.has_error())
        return sim_hsm_id.error();

    auto* sim_hsm = sc.pj.sim.hsms.try_to_get(*sim_hsm_id);
    if (not sim_hsm)
        return make_error(project_errc::component_unknown);

    auto&      dyn     = sc.pj.sim.alloc<hsm_wrapper>();
    auto&      mdl     = irt::get_model(dyn);
    const auto mdl_id  = sc.pj.sim.models.get_id(mdl);
    const auto mdl_idx = get_index(mdl_id);

    sc.pj.sim.parameters[mdl_idx]
      .set_hsm_wrapper(ordinal(*sim_hsm_id))
      .set_hsm_wrapper(com_hsm->i1, com_hsm->i2, com_hsm->r1, com_hsm->r2,
                       com_hsm->timeout);

    if (const auto* srcs_mod_to_sim = sc.srcs_mod_to_sim.get(compo_id)) {
        if (const auto opt = convert_mod_to_sim_source_id(
              std::span(srcs_mod_to_sim->data(), srcs_mod_to_sim->size()),
              com_hsm->src);
            opt.has_value())
            sc.pj.sim.parameters[mdl_idx].set_hsm_wrapper_value(opt->type,
                                                                opt->sim_id);
    }

    return std::make_pair(sc.pj.tree_nodes.get_id(tn), compo_id);
}

status project::set(const component_access& ids,
                    const file_access&      fs,
                    const component_id      compo_id) noexcept
{
    clear();

    const auto req_or = treenode_require_computer::compute_memory_required(
      ids, compo_id);
    if (not req_or)
        return req_or.error();

    const auto req = *req_or;

    if (not tree_nodes.reserve(req.tree_node_nb))
        return make_error(project_errc::memory_error);

    if (not sim.grow_models_to(req.model_nb) or
        not sim.grow_connections_to(req.model_nb * 8))
        return make_error(project_errc::memory_error);

    log(log_level::debug, [&](auto& m) {
        format(m,
               "project: memory initialization (model: {} - hsm: {} - "
               "tree-nodes: {}",
               req.model_nb, req.hsm_nb, req.tree_node_nb);
    });

    project_to_simulation sc(*this);
    irt_check(sc.make_hsm_mod_to_sim(ids));
    irt_check(sc.make_sim_mod_to_sim(ids));
    irt_check(sc.make_component_cache(ids));

    const auto& compo = ids.components[compo_id];

    if (compo.type == component_type::hsm) {
        if (auto tn_compo = set_project_from_hsm(sc, ids, fs, compo_id);
            tn_compo) {
            m_tn_head = tn_compo->first;
            m_head    = tn_compo->second;
        } else
            return tn_compo.error();
    } else {
        if (auto id = make_tree_from(sc, ids, fs, compo_id); id) {
            m_tn_head = *id;
            m_head    = compo_id;
        } else
            return id.error();
    }

    auto* head = tree_nodes.try_to_get(m_tn_head);
    irt_check(simulation_copy_connections(sc, ids, *head));

    return success();
}

void project::clear() noexcept
{
    sim.clear();

    m_head    = undefined<component_id>();
    m_tn_head = undefined<tree_node_id>();

    tree_nodes.clear();
    variable_observers.clear();
    grid_observers.clear();
    graph_observers.clear();
    memory_observers.clear();
    parameters.clear();
    observables.clear();
}

static void project_build_unique_id_path(const std::string_view uid,
                                         unique_id_path&        out) noexcept
{
    out.clear();
    out.emplace_back(uid);
}

static void project_build_unique_id_path(const tree_node& tn,
                                         unique_id_path&  out) noexcept
{
    out.clear();

    auto* parent = &tn;

    do {
        out.emplace_back(parent->unique_id);
        parent = parent->tree.get_parent();
    } while (parent);

    std::reverse(out.begin(), out.end());
}

static void project_build_unique_id_path(const tree_node&       tn,
                                         const std::string_view mdl,
                                         unique_id_path&        out) noexcept
{
    out.clear();
    out.emplace_back(mdl);

    auto* parent = &tn;

    do {
        out.emplace_back(parent->unique_id);
        parent = parent->tree.get_parent();
    } while (parent);

    std::reverse(out.begin(), out.end());
}

auto project::build_relative_path(const tree_node& from,
                                  const tree_node& to,
                                  const model_id   mdl_id) const noexcept
  -> relative_id_path
{
    debug::ensure(&from != &to);
    debug::ensure(to.tree.parented_by(from.tree));

    relative_id_path ret;

    if (const auto mdl_unique_id = to.get_unique_id(mdl_id);
        not mdl_unique_id.empty()) {
        ret.tn = tree_nodes.get_id(from);
        ret.ids.emplace_back(mdl_unique_id);

        for (auto* tn = &to; tn and tn != &from; tn = tn->tree.get_parent())
            ret.ids.emplace_back(tn->unique_id);
    }

    return ret;
}

auto project::get_model(const tree_node&        tn,
                        const relative_id_path& path) const noexcept
  -> std::pair<tree_node_id, model_id>
{
    debug::ensure(path.ids.size() >= 2);

    if (path.ids.size() < 2)
        return std::make_pair(undefined<tree_node_id>(), undefined<model_id>());

    // The last element names the child of the source tree node: @c tn
    // replaces it to reach the same model in a sibling.
    const auto* from = &tn;
    for (auto i = path.ids.size() - 2; i >= 1; --i) {
        const auto* ptr = from->unique_id_to_tree_node_id.get(path.ids[i]);
        from            = ptr ? tree_nodes.try_to_get(*ptr) : nullptr;

        if (not from)
            return std::make_pair(undefined<tree_node_id>(),
                                  undefined<model_id>());
    }

    const auto* target = from->unique_id_to_model_id.get(path.ids[0]);

    return std::make_pair(tree_nodes.get_id(*from),
                          target ? target->mdl_id : undefined<model_id>());
}

void project::build_unique_id_path(const tree_node_id tn_id,
                                   const model_id     mdl_id,
                                   unique_id_path&    out) const noexcept
{
    out.clear();

    if (auto* tn = tree_nodes.try_to_get(tn_id); tn)
        if (const auto uid = tn->get_unique_id(mdl_id); not uid.empty())
            build_unique_id_path(*tn, uid, out);
}

auto project::build_unique_id_path(const tree_node_id tn_id,
                                   const model_id     mdl_id) const noexcept
  -> unique_id_path
{
    unique_id_path ret;

    if (auto* tn = tree_nodes.try_to_get(tn_id); tn)
        if (const auto uid = tn->get_unique_id(mdl_id); not uid.empty())
            build_unique_id_path(*tn, uid, ret);

    return ret;
}

void project::build_unique_id_path(const tree_node_id tn_id,
                                   unique_id_path&    out) const noexcept
{
    out.clear();

    if (const auto* tn = tree_nodes.try_to_get(tn_id))
        project_build_unique_id_path(*tn, out);
}

void project::build_unique_id_path(const tree_node& model_unique_id_parent,
                                   const std::string_view model_unique_id,
                                   unique_id_path&        out) const noexcept
{
    out.clear();

    return tree_nodes.get_id(model_unique_id_parent) == m_tn_head
             ? project_build_unique_id_path(model_unique_id, out)
             : project_build_unique_id_path(model_unique_id_parent,
                                            model_unique_id, out);
}

/// The paths built by @c build_unique_id_path() start with the unique id of
/// the head when the model or the tree node is not the head.
static auto project_path_from_head(const tree_node&      head,
                                   const unique_id_path& path) noexcept
  -> std::span<const name_str>
{
    std::span<const name_str> stack{ path.begin(), path.end() };

    if (stack.size() > 1 and stack.front().sv() == head.unique_id.sv())
        stack = stack.subspan(1);

    return stack;
}

auto project::get_model_path(const unique_id_path& path) const noexcept
  -> std::optional<std::pair<tree_node_id, model_id>>
{
    if (const auto* head = tree_nodes.try_to_get(m_tn_head)) {
        auto stack = project_path_from_head(*head, path);

        while (not stack.empty()) {
            if (stack.size() == 1) {
                const auto mdl = head->get_model_id(stack.front().sv());
                if (mdl.has_value()) {
                    const auto tn_id  = tree_nodes.get_id(*head);
                    const auto mdl_id = *mdl;

                    return std::make_pair(tn_id, mdl_id);
                }

                return std::nullopt;
            }

            const auto sub = head->get_tree_node_id(stack.front().sv());
            if (sub.has_value()) {
                head  = tree_nodes.try_to_get(*sub);
                stack = stack.subspan(1);
            } else {
                return std::nullopt;
            }
        }
    }

    return std::nullopt;
}

auto project::get_tn_id(const unique_id_path& path) const noexcept
  -> tree_node_id
{
    const auto* head = tree_nodes.try_to_get(m_tn_head);
    if (not head)
        return undefined<tree_node_id>();

    // The previous versions wrote an empty path for the head.
    if (path.size() <= 1)
        return m_tn_head;

    for (const auto& uid : project_path_from_head(*head, path)) {
        const auto sub = head->get_tree_node_id(uid.sv());
        if (not sub.has_value())
            return undefined<tree_node_id>();

        head = tree_nodes.try_to_get(*sub);
        if (not head)
            return undefined<tree_node_id>();
    }

    return tree_nodes.get_id(*head);
}

auto project::get_parameter(const tree_node_id tn_id,
                            const model_id     mdl_id) const noexcept
  -> global_parameter_id
{
    const auto& tn_ids  = parameters.get<tree_node_id>();
    const auto& mdl_ids = parameters.get<model_id>();

    // The tree node indexes the parameters of its configurable children: a
    // project loads one parameter by cell of a large graph, and a linear
    // search for each one makes the loading quadratic.
    if (const auto* tn = tree_nodes.try_to_get(tn_id)) {
        if (const auto* uid = tn->model_id_to_unique_id.get(mdl_id)) {
            if (const auto* id = tn->parameters_ids.get(uid->sv());
                id and parameters.exists(*id) and
                tn_ids[get_index(*id)] == tn_id and
                mdl_ids[get_index(*id)] == mdl_id)
                return *id;
        }
    }

    for (const auto id : parameters) {
        const auto idx = get_index(id);

        if (tn_ids[idx] == tn_id and mdl_ids[idx] == mdl_id)
            return id;
    }

    return undefined<global_parameter_id>();
}

void project::apply_parameter(const global_parameter_id id) noexcept
{
    if (not parameters.exists(id))
        return;

    const auto mdl_id = parameters.get<model_id>(id);
    if (sim.models.try_to_get(mdl_id))
        sim.parameters[get_index(mdl_id)] = parameters.get<parameter>(id);
}

bool project::is_parameter_changed(const global_parameter_id id) const noexcept
{
    if (not parameters.exists(id))
        return false;

    const auto& p     = parameters.get<parameter>(id);
    const auto& built = parameters.get<built_parameter>(id).value;

    // Bit by bit: a NaN equals itself and -0 differs from 0.
    for (sz i = 0; i < std::size(p.reals); ++i)
        if (std::bit_cast<u64>(p.reals[i]) !=
            std::bit_cast<u64>(built.reals[i]))
            return true;

    return not std::ranges::equal(p.integers, built.integers);
}

auto project::head() const noexcept -> component_id { return m_head; }
auto project::tn_head() const noexcept -> tree_node_id { return m_tn_head; }

auto project::tree_nodes_size() const noexcept -> std::pair<int, int>
{
    return std::make_pair(tree_nodes.ssize(), tree_nodes.capacity());
}

template<typename T>
static auto already_name_exists(const T& obs, std::string_view str) noexcept
  -> bool
{
    return std::any_of(
      obs.begin(), obs.end(),
      [str](const auto& o) noexcept -> bool { return o.name == str; });
};

template<typename T>
static void assign_name(const T& obs, name_str& str) noexcept
{
    name_str temp;

    for (auto i = 0; i < INT32_MAX; ++i) {
        format(temp, "New {}", i);

        if (not already_name_exists(obs, temp.sv())) {
            str = temp;
            return;
        }
    }

    str = "New";
};

variable_observer& project::alloc_variable_observer() noexcept
{
    debug::ensure(variable_observers.can_alloc());

    auto& obs = variable_observers.alloc();
    assign_name(variable_observers, obs.name);
    return obs;
}

grid_observer& project::alloc_grid_observer() noexcept
{
    debug::ensure(grid_observers.can_alloc());

    auto& obs = grid_observers.alloc();
    assign_name(grid_observers, obs.name);
    return obs;
}

graph_observer& project::alloc_graph_observer() noexcept
{
    debug::ensure(graph_observers.can_alloc());

    auto& obs = graph_observers.alloc();
    assign_name(graph_observers, obs.name);
    return obs;
}

memory_observer& project::alloc_memory_observer() noexcept
{
    debug::ensure(memory_observers.can_alloc());

    auto& obs = memory_observers.alloc();
    assign_name(memory_observers, obs.name);
    return obs;
}

status memory_observer::init(const project& pj) noexcept
{
    const auto* mdl = pj.sim.models.try_to_get(mdl_id);
    const auto  len = static_cast<i64>(rows) * cols;

    if (not mdl or mdl->type != dynamics_type::logical_memory or rows <= 0 or
        cols <= 0 or address + len > memory_bank::size)
        return make_error(project_errc::memory_observer_error);

    if (not values.resize(static_cast<sz>(len)))
        return make_error(project_errc::memory_error);

    std::ranges::fill(values, zero);

    return success();
}

void memory_observer::update(const project& pj) noexcept
{
    const auto* mdl = pj.sim.models.try_to_get(mdl_id);
    if (not mdl or mdl->type != dynamics_type::logical_memory)
        return;

    const auto* bank = pj.sim.memories.try_to_get(
      get_dyn<logical_memory>(*mdl).id);
    if (not bank or bank->bytes.ssize() < memory_bank::size)
        return;

    for (sz i = 0; i < values.size(); ++i)
        values[i] = bank->bytes[address + static_cast<int>(i)];
}

} // namespace irt
