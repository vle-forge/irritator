// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_2021_MODELING_HPP
#define ORG_VLEPROJECT_IRRITATOR_2021_MODELING_HPP

#include <irritator/container.hpp>
#include <irritator/core.hpp>
#include <irritator/error.hpp>
#include <irritator/ext.hpp>
#include <irritator/file.hpp>
#include <irritator/global.hpp>
#include <irritator/helpers.hpp>
#include <irritator/macros.hpp>
#include <irritator/thread.hpp>

#include <array>
#include <atomic>
#include <optional>
#include <shared_mutex>
#include <thread>
#include <utility>

namespace irt {

enum class port_id : u32;
enum class input_connection_id : u32;
enum class output_connection_id : u32;
enum class component_id : u32;
enum class project_id : u32;
enum class hsm_component_id : u32;
enum class generic_component_id : u32;
enum class graph_component_id : u32;
enum class grid_component_id : u32;
enum class simulation_component_id : u32;
enum class tree_node_id : u64;
enum class child_id : u64;
enum class connection_id : u64;
enum class variable_observer_id : u64;
enum class grid_observer_id : u64;
enum class graph_observer_id : u64;
enum class memory_observer_id : u64;
enum class global_parameter_id : u64;
enum class global_observable_id : u64;

enum class graph_node_id : irt::u64;
enum class graph_edge_id : irt::u64;

using port_str           = small_string<8>;
using description_str    = small_string<1024>;
using registred_path_str = path;
using directory_path_str = small_string<64>;
using file_path_str      = small_string<64>;
using color              = std::array<float, 4>;

/// Maximum deepth of the component tree.
constexpr i32 max_component_stack_size = 16;

/// Stores the path from the head of the project to the model by following
/// the path of tree_node and/or component @c unique_id.
using unique_id_path = small_vector<name_str, max_component_stack_size>;

/// Stores the path from the @c tree_node_id @c tn to the model, from the
/// model to the child of @c tn. Use the functions of class project:
///
///    const auto rel_path = project.build_relative_path(tn, to, mdl_id);
///    ...
///    const auto [tn_id, mdl_id] = project.get_model(sibling, rel_path);
struct relative_id_path {
    tree_node_id   tn;
    unique_id_path ids;
};

enum class fs_flag : u8 {
    read,
    read_only,
    access_error,
};

using fs_flags = bitflags<fs_flag>;

enum class child_type : u8 { model, component };

enum class internal_component : u8 {
    qss1_izhikevich,
    qss1_lif,
    qss1_lotka_volterra,
    qss1_negative_lif,
    qss1_seirs,
    qss1_van_der_pol,
    qss2_izhikevich,
    qss2_lif,
    qss2_lotka_volterra,
    qss2_negative_lif,
    qss2_seirs,
    qss2_van_der_pol,
    qss3_izhikevich,
    qss3_lif,
    qss3_lotka_volterra,
    qss3_negative_lif,
    qss3_seirs,
    qss3_van_der_pol,
};

constexpr int
  internal_component_count = ordinal(internal_component::qss3_van_der_pol) + 1;

enum class component_type : u8 {
    none,      ///< The component does not reference any container.
    generic,   ///< A classic component-model graph coupling.
    grid,      ///< Grid with 4, 8 neighbourhood.
    graph,     ///< Random graph generator
    hsm,       ///< HSM component
    simulation ///< Simulation wrapper component
};

constexpr int component_type_count = ordinal(component_type::simulation) + 1;

/// Synchronization between a component in memory and its file.
enum class component_file_status : u8 {
    pending,    ///< Not read yet, or waiting for the components it depends on.
    unreadable, ///< The file can not be opened or its content is invalid.
    saved,      ///< Same content as its file.
    modified,   ///< Changed since the last read or save, or not saved yet.
};

/// The component is read: its ports and content can be used.
constexpr bool is_loaded(const component_file_status s) noexcept
{
    return s == component_file_status::saved or
           s == component_file_status::modified;
}

enum class modeling_status : u8 { modified, unmodified };

struct connection;
class generic_component;
class grid_component;
class graph_component;
struct component_access;
struct file_access;
struct component;
class modeling;
struct cache_rw;
struct tree_node;
class variable_observer;
class grid_observer;
class graph_observer;
class memory_observer;
class project;

enum class child_flags : u8 {
    configurable,
    observable,
};

struct position {
    float x = 0.f;
    float y = 0.f;

    void reset() noexcept;
};

enum class port_option : u8 {
    classic, /**< Classic connection between two components. */
    sum,     /**< Sum of all inputs messages (Adding @a abstract_sum models to
                perform the sum for all input connections) between components. */
};

inline void position::reset() noexcept { x = y = 0.f; }

struct connection {
    struct port {
        port_id compo = undefined<port_id>();
        int     model = -1;

        void clear() noexcept
        {
            compo = undefined<port_id>();
            model = -1;
        }

        friend bool operator==(const port& left, const port& right) noexcept
        {
            return left.compo == right.compo and left.model == right.model;
        }
    };

    child_id src;
    child_id dst;
    port     index_src;
    port     index_dst;

    connection(child_id src_,
               port     index_src_,
               child_id dst_,
               port     index_dst_) noexcept;
    connection(child_id src,
               port_id  p_src,
               child_id dst,
               port_id  p_dst) noexcept;
    connection(child_id src, port_id p_src, child_id dst, int p_dst) noexcept;
    connection(child_id src, int p_src, child_id dst, port_id p_dst) noexcept;
    connection(child_id src, int p_src, child_id dst, int p_dst) noexcept;

    friend bool operator==(const connection& left,
                           const connection& right) noexcept
    {
        return left.src == right.src and left.dst == right.dst and
               left.index_src == right.index_src and
               left.index_dst == right.index_dst;
    }
};

/**
   A wrapper to the simulation @c hierarchical_state_machine class.

   This component is different from others. It does not have any child nor
   connection. @c project class during import, the @c
   hierarchical_state_machine is copied into the simulation HSM data array. The
   parameter @c a and @c b are store into the @c children_parameters of the @c
   generic_component.
 */
class hsm_component
{
public:
    static constexpr auto
      max_size = hierarchical_state_machine::max_number_of_state;
    static constexpr auto
      invalid = hierarchical_state_machine::invalid_state_id;

    /**
      Clear the @c machine state, reinit constants, and reset the positions.
     */
    void clear() noexcept;

    hierarchical_state_machine     machine;
    std::array<position, max_size> positions;
    std::array<name_str, max_size> names;

    i32                            i1      = 0;
    i32                            i2      = 0;
    real                           r1      = 0.0;
    real                           r2      = 0.0;
    time                           timeout = time_domain::infinity;
    external_source_definition::id
      src = undefined<external_source_definition::id>();
};

inline void hsm_component::clear() noexcept
{
    machine.clear();
    (void)machine.set_state(0); // @TODO Is it really necessary?

    std::fill_n(positions.begin(), positions.size(),
                position{ .x = 0.f, .y = 0.f });

    for (auto& str : names)
        str.clear();

    i1      = 0;
    i2      = 0;
    r1      = 0.0;
    r2      = 0.0;
    timeout = time_domain::infinity;
    src     = undefined<external_source_definition::id>();
}

class generic_component
{
public:
    using child_limiter      = clamped_value<i32, 64, 64 * 16>;
    using connection_limiter = clamped_value<i32, 64 * 4, 64 * 16 * 4>;

    generic_component() noexcept;

    generic_component(const child_limiter      child_limit,
                      const connection_limiter connection_limit) noexcept;

    struct child {
        explicit child(dynamics_type type) noexcept;
        explicit child(component_id component) noexcept;

        union {
            dynamics_type mdl_type;
            component_id  compo_id;
        } id;

        child_type            type{ child_type::model };
        bitflags<child_flags> flags;
    };

    struct input_connection {
        input_connection() noexcept = default;

        input_connection(const port_id          x_,
                         const child_id         dst_,
                         const connection::port port_) noexcept
          : x(x_)
          , dst(dst_)
          , port(port_)
        {}

        void clear() noexcept
        {
            x   = undefined<port_id>();
            dst = child_id{ 0 };
            port.clear();
        }

        //! The input port_id in this component.
        port_id x = undefined<port_id>();

        //! The child destination of the input connection.
        child_id         dst = child_id{ 0 };
        connection::port port;
    };

    struct output_connection {
        output_connection() noexcept = default;

        output_connection(port_id          y_,
                          child_id         src_,
                          connection::port port_) noexcept

          : y(y_)
          , src(src_)
          , port(port_)
        {}

        void clear() noexcept
        {
            y   = undefined<port_id>();
            src = child_id{ 0 };
            port.clear();
        }

        //! The output port_id in this component.
        port_id          y   = undefined<port_id>();
        child_id         src = child_id{ 0 };
        connection::port port;
    };

    data_array<child, child_id>                         children;
    data_array<connection, connection_id>               connections;
    data_array<input_connection, input_connection_id>   input_connections;
    data_array<output_connection, output_connection_id> output_connections;

    vector<position>  children_positions;
    vector<name_str>  children_names;
    vector<parameter> children_parameters;

    child& alloc(const component_id id) noexcept;
    child& alloc(const dynamics_type type) noexcept;

    /// Copies the child, its parameters and its position moved by @a dx and
    /// @a dy, under a new name and without its connections.
    /// @return The copy or nothing when @a id is unknown or the children
    /// cannot grow.
    child* duplicate(const child_id id,
                     const float    dx,
                     const float    dy) noexcept;

    /** Grow the children @a data_array until @a count children can be
     *  allocated and resize the @a children_positions, @a children_names and
     *  @a children_parameters vectors to match the new capacity.
     *
     *  @return `true` if the operation is successful, otherwise `false`.
     */
    [[nodiscard]] inline bool grow_children(const int count = 1) noexcept
    {
        if (children.can_alloc(count))
            return true;

        while (not children.can_alloc(count))
            if (not children.grow<2, 1>())
                return false;

        return children_positions.resize(children.capacity()) and
               children_names.resize(children.capacity()) and
               children_parameters.resize(children.capacity());
    }

    bool exists(const child&           src,
                const connection::port p_src,
                const child&           dst,
                const connection::port p_dst) const noexcept;

    //! @brief Add a new connection into `connections` data_array.
    //!
    //! This function checks if none connection already exists with the same
    //! parameter and if the child are compatible (at `model` and `component`
    //! level).
    //!
    //! @param components
    //! @param src
    //! @param p_src
    //! @param dst
    //! @param p_dst
    //!
    //! @return `success()` or `already_exists_connection_error` or
    //! `incompatible_connection_error`.
    status connect(const child&           src,
                   const connection::port p_src,
                   const child&           dst,
                   const connection::port p_dst) noexcept;
    status connect_input(const port_id          x,
                         const child&           dst,
                         const connection::port port) noexcept;
    status connect_output(const port_id          y,
                          const child&           src,
                          const connection::port port) noexcept;

    bool     exists_child(const std::string_view name) const noexcept;
    child_id find_child(const std::string_view name) const noexcept;
    name_str make_unique_name_id(const child_id from_id) const noexcept;
};

/// A component used by the cells of a grid or the nodes of a graph, with the
/// number of cells or nodes that use it.
struct component_use {
    component_id id    = undefined<component_id>();
    i32          count = 0;
};

/// Adds @a delta to the count of @a id in @a uses, removes it at zero. An
/// undefined @a id is not counted.
void add_component_use(vector<component_use>& uses,
                       component_id           id,
                       i32                    delta) noexcept;

class grid_component
{
public:
    using slimit = clamped_value<i32, 1, 1024>;

private:
    i32                   m_row    = slimit::lower_bound();
    i32                   m_column = slimit::lower_bound();
    vector<component_id>  m_children;
    vector<component_use> m_uses;

    void count_uses() noexcept;

public:
    /// The borders joined: `vertical` joins the top and bottom rows,
    /// `horizontal` the left and right columns.
    enum class wrap : u8 { none = 0, vertical, horizontal, torus };

    struct child {
        child(const component_id compo_id_,
              const i32          r_,
              const i32          c_) noexcept;

        component_id compo_id;
        i32          row = 0;
        i32          col = 0;

        bitflags<child_flags> flags;
    };

    /**
     * The ports a cell uses to talk with a neighbor. An output port names the
     * neighbor's direction, an input port the sender's direction. Rows grow
     * to the south and columns to the east.
     */
    enum class port_names : u8 {
        single,   //!< One port "out" or "in" for every neighbor.
        cardinal, //!< "N", "S", "W", "E", "NW", "NE", "SW" and "SE".
        offset    //!< Row then column offset plus 5: "45" is the north
                  //!< neighbor, "56" the east one and "44" the north-west.
    };

    /// `six` makes a hexagonal grid: odd rows are shifted half a cell to the
    /// east, and a cell has the W, E, NW, NE, SW and SE neighbors.
    enum class neighborhood : u8 {
        four,
        eight,
        six,
    };

    constexpr i32 row() const noexcept { return m_row; }
    constexpr i32 column() const noexcept { return m_column; }

    constexpr std::span<const component_id> children() const noexcept
    {
        return std::span(m_children.data(), m_children.size());
    }

    /// The distinct components of the cells, kept up to date by the writes:
    /// a search in the children does not read every cell.
    std::span<const component_use> uses() const noexcept
    {
        return std::span(m_uses.data(), m_uses.size());
    }

    /// @param pos The index of the cell, see @c pos().
    void set_child(i32 pos, component_id id) noexcept;

    void fill(component_id id) noexcept;

    void resize(slimit rows, slimit cols, component_id id) noexcept
    {
        m_row    = rows.value();
        m_column = cols.value();

        m_children.resize(m_row * m_column);
        fill(id);
    }

    /// Changes the size and keeps the cells inside both sizes: the new cells
    /// get @a fill and the input and output connections outside the new size
    /// are removed.
    void reshape(slimit rows, slimit cols, component_id fill) noexcept;

    /// The neighbor ports, without their `_*` suffix, the cells need to send
    /// to (`out_ports`) or to receive from (`in_ports`) their neighbors.
    small_vector<std::string_view, 8> neighbor_output_ports() const noexcept;
    small_vector<std::string_view, 8> neighbor_input_ports() const noexcept;

    /// A hexagonal grid takes neither offset ports nor an odd number of
    /// vertically wrapped rows.
    bool is_layout_valid() const noexcept;

    name_str make_unique_name_id(int row, int col) const noexcept;

    /**
     * @brief Compute the number of cells in the grid.
     * @return A integer between @a slimit::lower_bound() squared to @a
     * slimit::upper_bound() squared.
     */
    constexpr i32 cells_number() const noexcept { return m_column * m_row; }

    constexpr bool is_coord_valid(std::integral auto r,
                                  std::integral auto c) const noexcept
    {
        return std::cmp_greater_equal(r, 0) and std::cmp_greater_equal(c, 0) and
               std::cmp_less(r, m_row) and std::cmp_less(c, m_column);
    }

    constexpr int pos(std::integral auto r, std::integral auto c) const noexcept
    {
        debug::ensure(is_coord_valid(r, c));

        return c * m_row + r;
    }

    struct input_connection {
        input_connection() noexcept = default;

        input_connection(port_id x_, i32 row_, i32 col_, port_id id_) noexcept
          : x(x_)
          , row(row_)
          , col(col_)
          , id(id_)
        {}

        port_id x   = undefined<port_id>(); //! The port_id in this component.
        i32     row = -1;                   //! The row in children vector.
        i32     col = -1;                   //! The col in children vector.
        port_id
          id = undefined<port_id>(); //! The port_id of the @c children[idx].
    };

    struct output_connection {
        output_connection() noexcept = default;

        output_connection(port_id y_, i32 row_, i32 col_, port_id id_) noexcept
          : y(y_)
          , row(row_)
          , col(col_)
          , id(id_)
        {}

        port_id y   = undefined<port_id>(); //! The port_id in this component.
        i32     row = -1;                   //! The row in children vector.
        i32     col = -1;                   //! The col in children vector.
        port_id
          id = undefined<port_id>(); //! The port_id of the @c children[idx].
    };

    //! @brief Tries to add this input connection if it does not already exist.
    //! @return `success()` or `connection_already_exists`.
    expected<input_connection_id> connect_input(const port_id x,
                                                const i32     row,
                                                const i32     col,
                                                const port_id id) noexcept;

    //! @brief Tries to add this output connection if it does not already exist.
    //! @return `success()` or `connection_already_exists`.
    expected<output_connection_id> connect_output(const port_id y,
                                                  const i32     row,
                                                  const i32     col,
                                                  const port_id id) noexcept;

    data_array<input_connection, input_connection_id>   input_connections;
    data_array<output_connection, output_connection_id> output_connections;

    //! Builds the children and the connections between neighbors.
    //! @return success(), a container full error or `grid_hexagon_error`.
    expected<void> build_cache(
      const component_access&                      ids,
      data_array<grid_component::child, child_id>& cache,
      data_array<connection, connection_id>&       cache_connections,
      vector<name_str>&                            cache_names) const noexcept;

    wrap         wrapping  = wrap::none;
    port_names   in_ports  = port_names::cardinal;
    port_names   out_ports = port_names::single;
    neighborhood neighbors = neighborhood::four;
};

/**
 * A generic graph structure to stores nodes, edges, properties.
 */
class graph
{
public:
    using edge = std::pair<graph_node_id, std::string_view>;

    enum class option_flags : u8 {
        strict,
        directed,
    };

    graph() noexcept = default;

    explicit graph(const graph& other) noexcept;
    explicit graph(graph&& other) noexcept;

    graph& operator=(const graph& other) noexcept;
    graph& operator=(graph&& other) noexcept;

    id_array<graph_node_id> nodes;
    id_array<graph_edge_id> edges;

    vector<std::string_view>     node_names;
    vector<std::string_view>     node_labels;
    vector<std::array<float, 3>> node_positions;
    vector<component_id>         node_components;

    /// The distinct components of @c node_components: the reading of a dot
    /// file and the editor compute them, a code that changes the nodes of a
    /// graph calls @c update_component_uses().
    vector<component_use>        component_uses;
    vector<float>                node_areas;
    vector<std::array<edge, 2>>  edges_nodes;
    vector<float>                edges_penwidths;

    std::string_view main_id;

    string_buffer buffer; /**< Stores all strings from @a node_names, @a
                             node_ids, node_labels and @a main_id.*/

    file_path_id file = undefined<file_path_id>();

    /// Default an unstrict undirected graph.
    bitflags<option_flags> flags;

    /** Reserve memory for nodes @a data_array and resize memory for @c
     * vector for at least @a i nodes.
     * @param n Nodes number.
     * @param e Edges number.
     * @return @a success() or an @a error_code.
     */
    expected<void> reserve(int n, int e) noexcept;

    /** Call @a clear or @a resize(0) for each containers.
     */
    void clear() noexcept;

    void update_component_uses() noexcept;

    /**
     * Add a new node in graph. Grow containers if necessary.
     * @return
     */
    expected<graph_node_id> alloc_node() noexcept;

    /**
     * Add a new edge in graph in constant time. Multiple edges between the
     * same nodes are allowed: use @a exists_edge before or
     * @a remove_duplicated_edges after to build a strict graph.
     */
    expected<graph_edge_id> alloc_edge(graph_node_id src,
                                       graph_node_id dst) noexcept;

    /**
     * Keep only the first edge of each pair of nodes, the order of the nodes
     * is ignored in undirected graph. Runs in O(E log E).
     */
    expected<void> remove_duplicated_edges() noexcept;

    /** Return true if an edge exists in vector.
     * The input and output ports names are not used in the comparison result.
     */
    bool exists_edge(graph_node_id src, graph_node_id dst) const noexcept
    {
        return std::any_of(edges.begin(), edges.end(),
                           [&](const auto id) noexcept -> bool {
                               return edges_nodes[id][0].first == src and
                                      edges_nodes[id][1].first == dst;
                           });
    }

    /**
     * @brief Build a @c irt::table from node name to node identifier.
     * This function use the @c node_names and @c nodes object, do not
     * change this object after building a toc.
     * @return A string-to-node table.
     */
    table<std::string_view, graph_node_id> make_toc() const noexcept;
};

/// The children of a graph component are the vertices of the graph of a dot
/// file, its connections are the edges.
class graph_component
{
public:
    struct child {
        child(const component_id  compo_id_,
              const graph_node_id node_id_) noexcept;

        component_id  compo_id;
        graph_node_id node_id;

        bitflags<child_flags> flags;
    };

    struct input_connection {
        input_connection() noexcept = default;

        input_connection(port_id x_, graph_node_id v_, port_id id_) noexcept
          : x(x_)
          , v(v_)
          , id(id_)
        {}

        port_id x = undefined<port_id>();     //! The port_id in this component.
        graph_node_id v = graph_node_id{ 0 }; //! The index in children vector.
        port_id
          id = undefined<port_id>(); //! The port_id of the @c children[idx].
    };

    struct output_connection {
        output_connection() noexcept = default;

        output_connection(port_id y_, graph_node_id v_, port_id id_) noexcept
          : y(y_)
          , v(v_)
          , id(id_)
        {}

        port_id y = undefined<port_id>(); //! The port_id in this component.
        graph_node_id v = graph_node_id{
            0
        }; //! The graph_node_id in children vector.
        port_id
          id = undefined<port_id>(); //! The port_id of the @c children[idx].
    };

    enum class connection_type : u8 {
        in_out,      //!< Connect only output port 'out' to input port 'in'.
        name,        //!< Connect output port to input port with same name.
        name_suffix, //!< Connect output port to inport port with the same
                     //!< name and an integer.
    };

    /// The graph in @c component_access::graphs: the graph of a dot file,
    /// shared by the components that use this file, or a graph built in the
    /// editor, without file until the component is saved.
    graph_id g_id = undefined<graph_id>();

    data_array<input_connection, input_connection_id>   input_connections;
    data_array<output_connection, output_connection_id> output_connections;

    connection_type type = connection_type::name;

    static name_str make_unique_name_id(const graph_node_id v) noexcept;

    //! @brief Check if the input connection already exits.
    bool exists_input_connection(const port_id       x,
                                 const graph_node_id v,
                                 const port_id       id) const noexcept;

    //! @brief Check if the output connection already exits.
    bool exists_output_connection(const port_id       y,
                                  const graph_node_id v,
                                  const port_id       id) const noexcept;

    //! @brief Tries to add this input connection if it does not already
    //! exist.
    //! @return `success()` or `connection_already_exists`.
    expected<input_connection_id> connect_input(const port_id       x,
                                                const graph_node_id v,
                                                const port_id id) noexcept;

    //! @brief Tries to add this output connection if it does not already
    //! exist.
    //! @return `success()` or `connection_already_exists`.
    expected<output_connection_id> connect_output(const port_id       y,
                                                  const graph_node_id v,
                                                  const port_id id) noexcept;

    //! build the @c cache and @c cache_connection data_array according to
    //! current attributes @c children, @c edges.
    //!
    //! @param mod Necessary to read, check and build components and
    //! connections.
    //! @return success() or @c project::error::not_enough_memory.
    expected<void> build_cache(
      const component_access&                       ids,
      data_array<graph_component::child, child_id>& cache,
      data_array<connection, connection_id>&        cache_connections,
      vector<name_str>&                             cache_names) const noexcept;
};

/// A connection pack links a X or Y port of a component to a port of all its
/// children (grid, graph or generic children) of the component
/// @c child_component, or, without @c child_component, to the port named
/// @c child_port_name of all its children that have one.
struct connection_pack {
    /// The input or output port.
    port_id parent_port = undefined<port_id>();

    /// The port of @c child_component.
    port_id child_port = undefined<port_id>();

    /// The name of the port of the children for a pack without
    /// @c child_component.
    port_str child_port_name;

    component_id child_component = undefined<component_id>();

    void clear() noexcept
    {
        parent_port     = undefined<port_id>();
        child_port      = undefined<port_id>();
        child_component = undefined<component_id>();
        child_port_name.clear();
    }

    auto operator<=>(const connection_pack&) const noexcept = default;
};

struct component {

    using port_type = id_data_array<void,
                                    port_id,
                                    allocator<new_delete_memory_resource>,
                                    port_option,
                                    port_str,
                                    position>;

    component() noexcept  = default;
    ~component() noexcept = default;

    component(const component& other) noexcept;
    component(component&& other) noexcept;
    component& operator=(const component& other) noexcept;
    component& operator=(component&& other) noexcept;

    /** Stores input ports with names and positions. */
    port_type x;

    /** Stores output ports with names and positions. */
    port_type y;

    /** Stores input connection pack (links input port with all component
     * children with @a component_port::component identifier and @a
     * component_port::port port identifier. */
    vector<connection_pack> input_connection_pack;

    /** Stores input connection pack (links input port with all component
     * children with @a component_port::component identifier and @a
     * component_port::port port identifier. */
    vector<connection_pack> output_connection_pack;

    /** Get the port identifier of the input port with the name @a str.
     * @param str The name of the input port.
     * @return The port identifier or @c undefined<port_id>() if not found.
     */
    port_id get_x(std::string_view str) const noexcept;

    /** Get the port identifier of the output port with the name @a str.
     * @param str The name of the input port.
     * @return The port identifier or @c undefined<port_id>() if not found.
     */
    port_id get_y(std::string_view str) const noexcept;

    /** Get or add the input port with the name @a str.
     * If the port does not exist, it is created and added to the @c x
     * data_array.
     * @param str The name of the input port.
     * @return The port identifier or @c undefined<port_id>() if allocation
     * fails.
     */
    port_id get_or_add_x(std::string_view str) noexcept;

    /** Get or add the output port with the name @a str.
     * If the port does not exist, it is created and added to the @c x
     * data_array.
     * @param str The name of the output port.
     * @return The port identifier or @c undefined<port_id>() if allocation
     * fails.
     */
    port_id get_or_add_y(std::string_view str) noexcept;

    name_str name;

    union sub_id {
        generic_component_id    generic_id;
        grid_component_id       grid_id;
        graph_component_id      graph_id;
        hsm_component_id        hsm_id;
        simulation_component_id sim_id;
    } id = {};

    component_type   type  = component_type::none;
    component_file_status file_status = component_file_status::pending;

    /**< Each component stores potential external source. */
    external_source_definition srcs;
};

struct registred_path;
struct dir_path;
struct file_path;

struct registred_path {
    registred_path_str path; /**< Stores an absolute path in utf8 format. */
    name_str           name; /**< Stores a user name, the same name as in the
                                configuration file. */

    vector<dir_path_id> children;
    fs_flags            flags;
    i8                  priority = 0;
};

struct dir_path {

    directory_path_str path; /**< stores a directory name in utf8. */
    registred_path_id  parent{ 0 };

    vector<file_path_id> children;

    fs_flags flags;
};

struct file_path {
    file_path_str path; /**< stores the file name as utf8 string. */

    dir_path_id parent = undefined<dir_path_id>();
    file_type   type   = file_type::undefined_file;
    fs_flags    flags;
};

struct component_file_path {
    file_path_id file = undefined<file_path_id>();
};

struct tree_node {
    tree_node(component_id id_, const std::string_view unique_id_) noexcept;

    /// A copy without links: @c tree is empty and the @c child_node::tn point
    /// to the children of the original. The container of the copy links them
    /// (see @c tree_node_array).
    tree_node(const tree_node& other) noexcept;

    /// The parent of the new node points to it in @c tree and in @c children.
    tree_node(tree_node&& other) noexcept;

    tree_node& operator=(const tree_node&) = delete;
    tree_node& operator=(tree_node&&)      = delete;

    /// Intrusive hierarchy to the children, sibling and parent @c
    /// tree_node.
    hierarchy<tree_node> tree;

    /// Reference the current component
    component_id id = undefined<component_id>();

    struct child_node {
        union {
            model_id   mdl; /* `mdl_id` Always valid in `data_array`. */
            tree_node* tn;  /* `tn_id` is valid in `data_array`. */
        };

        enum class type : u8 { empty, model, tree_node } type = type::empty;

        constexpr auto is_model() const noexcept { return type == type::model; }
        constexpr auto is_tree_node() const noexcept
        {
            return type == type::tree_node;
        }

        void disable() noexcept
        {
            mdl  = undefined<model_id>();
            type = type::empty;
        }

        void set(const model_id id) noexcept
        {
            mdl  = id;
            type = type::model;
        }

        void set(tree_node* id) noexcept
        {
            tn   = id;
            type = type::tree_node;
        }
    };

    //! Filled during the `project::set` or `project::rebuild` functions,
    //! the size of this vector is the same as
    //! `generic_component::children`, `grid_component::cache` or
    //! `graph_component::cache` capacity. Use the `get_index(child_id)` to
    //! get the correct value.
    vector<child_node> children;

    bool is_model(const child_id id) const noexcept
    {
        return children[id].type == child_node::type::model;
    }

    bool is_tree_node(const child_id id) const noexcept
    {
        return children[id].type == child_node::type::tree_node;
    }

    /// A unique identifier provided by component parent.
    name_str unique_id;

    struct name_str_compare {
        bool operator()(const auto& left, const auto& right) const noexcept
        {
            if constexpr (std::is_same_v<decltype(left), name_str>) {
                if constexpr (std::is_same_v<decltype(right), name_str>) {
                    return left.sv() < right.sv();
                } else {
                    return left.sv() < right;
                }
            } else {
                if constexpr (std::is_same_v<decltype(right), name_str>) {
                    return left < right.sv();
                } else {
                    return left < right;
                }
            }
        }
    };

    struct target {
        model_id            mdl_id     = undefined<model_id>();
        global_parameter_id g_param_id = undefined<global_parameter_id>();
        bool                observable = false;
    };

    table<name_str, tree_node_id, name_str_compare> unique_id_to_tree_node_id;
    table<name_str, target, name_str_compare>       unique_id_to_model_id;
    table<model_id, name_str>                       model_id_to_unique_id;

    table<name_str, global_parameter_id, name_str_compare>  parameters_ids;
    table<name_str, global_observable_id, name_str_compare> observables_ids;

    table<name_str, variable_observer_id, name_str_compare>
      variable_observer_ids;

    vector<graph_observer_id> graph_observer_ids;
    vector<grid_observer_id>  grid_observer_ids;

    auto get_model_id(const std::string_view u_id) const noexcept
      -> std::optional<model_id>
    {
        auto* ptr = unique_id_to_model_id.get(u_id);

        return ptr ? std::make_optional(ptr->mdl_id) : std::nullopt;
    }

    auto get_tree_node_id(const std::string_view u_id) const noexcept
      -> std::optional<tree_node_id>
    {
        auto* ptr = unique_id_to_tree_node_id.get(u_id);

        return ptr ? std::make_optional(*ptr) : std::nullopt;
    }

    auto get_unique_id(const model_id mdl_id) const noexcept -> std::string_view
    {
        const auto* uid = model_id_to_unique_id.get(mdl_id);

        return uid ? uid->sv() : std::string_view{};
    }
};

/// The @c tree_node of a @c project: a copy links its nodes as the nodes of
/// the original, in its own tree.
class tree_node_array
  : public id_data_array<tree_node,
                         tree_node_id,
                         allocator<new_delete_memory_resource>,
                         sz>
{
public:
    using base_type = id_data_array<tree_node,
                                    tree_node_id,
                                    allocator<new_delete_memory_resource>,
                                    sz>;

    tree_node_array() noexcept = default;
    tree_node_array(const tree_node_array& other) noexcept;
    tree_node_array(tree_node_array&& other) noexcept = default;
    tree_node_array& operator=(const tree_node_array& other) noexcept;
    tree_node_array& operator=(tree_node_array&& other) noexcept = default;

private:
    void link_as(const tree_node_array& src) noexcept;
};

struct project_reserve_definition {
    clamped_value<int, 256, INT_MAX> nodes;
    clamped_value<int, 256, INT_MAX> grids;
    clamped_value<int, 256, INT_MAX> graphs;
    clamped_value<int, 256, INT_MAX> vars;
};

enum class simulation_status : u8 {
    not_started,
    initializing,
    initialized,
    run_requiring,
    running,
    paused,
    finish_requiring,
    finishing,
    finished,
};

enum class command_type {
    none,
    new_model,
    free_model,
    copy_model,
    new_connection,
    free_connection,
    new_observer,
    free_observer,
    send_message
};

struct command {
    struct none_t {};

    struct new_model_t {
        tree_node_id  tn_id;
        dynamics_type type;
        float         x;
        float         y;
    };

    struct free_model_t {
        tree_node_id tn_id;
        model_id     mdl_id;
    };

    struct copy_model_t {
        tree_node_id tn_id;
        model_id     mdl_id;
    };

    struct new_connection_t {
        tree_node_id tn_id;
        model_id     mdl_src_id;
        model_id     mdl_dst_id;
        i8           port_src;
        i8           port_dst;
    };

    struct free_connection_t {
        tree_node_id tn_id;
        model_id     mdl_src_id;
        model_id     mdl_dst_id;
        i8           port_src;
        i8           port_dst;
    };

    struct new_observer_t {
        tree_node_id tn_id;
        model_id     mdl_id;
    };

    struct free_observer_t {
        tree_node_id tn_id;
        model_id     mdl_id;
    };

    /// The constant model @c mdl_id sends @c value at the current date.
    struct send_message_t {
        model_id mdl_id;
        real     value;
    };

    union data_t {
        none_t            none;
        new_model_t       new_model;
        free_model_t      free_model;
        copy_model_t      copy_model;
        new_connection_t  new_connection;
        free_connection_t free_connection;
        new_observer_t    new_observer;
        free_observer_t   free_observer;
        send_message_t    send_message;
    };

    command_type type = command_type::none;
    data_t       data;
};

/**
 * The commands of one producer (the user interface, a game) applied by the
 * thread that owns the simulation, between two steps (see @c
 * simulation_player::edit() and @c project::apply_commands()): the simulation
 * is never changed during a step and needs no lock.
 *
 * Single producer, single consumer: @c push() is called by one thread, @c
 * consume() by one other thread.
 */
class command_queue
{
public:
    static constexpr std::size_t capacity = 64;

    /// @return false if the queue is full: the command is not added.
    bool push(const command& cmd) noexcept;

    bool empty() const noexcept;

    /// Calls @c fn for each command pushed before the call, in order.
    template<typename Fn>
    void consume(Fn&& fn) noexcept;

    /// Drops the commands pushed before the call. Only for the consumer, as
    /// @c consume(): the commands of a simulation that is built again name
    /// models that do not exist anymore.
    void clear() noexcept;

private:
    std::array<command, capacity> m_buffer{};

    // Counters that only grow: the index is the counter modulo capacity.
    std::atomic<std::size_t> m_head{ 0 }; ///< written by the consumer
    std::atomic<std::size_t> m_tail{ 0 }; ///< written by the producer
};

class project
{
public:
    enum class simulation_flag : u8 {
        write_irtb, /**< flush observation into @c irb file. */
    };

    using simulation_flags = bitflags<simulation_flag>;

    simulation_status simulation_state = simulation_status::not_started;
    simulation_flags  flags;

    status simulation_init_observation(const component_access& ids) noexcept;

    /// Builds the simulation from the components: for a caller that holds the
    /// modeling (see @c modeling::read()).
    status simulation_init(const file_access&      fs,
                           const component_access& ids) noexcept;

    /// Reads the modeling then builds the simulation: it waits for the lock,
    /// a thread that must not wait uses the other overload in a @c try_read().
    status simulation_init(const modeling& mod) noexcept;

    /// Applies all the commands of the queue to the simulation, between two
    /// steps (see @c simulation_player::edit()).
    ///
    /// @return The error of the first command that fails: the next commands
    /// are applied.
    status apply_commands(command_queue& queue) noexcept;

    status apply_command(const command& cmd) noexcept;

    /// Writes the raw samples of the observers to the @c .irb file (only with
    /// @c simulation_flag::write_irtb). Give it to the player of the
    /// simulation (@c simulation_player::set_observation_sink()): the samples
    /// replayed after a rewind are not written again.
    observation_sink& observation_file_sink() noexcept { return obs_files; }

    /// Writes to the disk the samples kept by the buffers of the @c .irb file.
    status flush_observations() noexcept;

    /// Writes the end of the manifest, then closes the observation files.
    /// Call it once the simulation is finalized. Nothing happens if the files
    /// are already closed.
    status close_observations() noexcept;

    /// Empty paths without @c simulation_flag::write_irtb.
    const path& observation_irb_path() const noexcept
    {
        return obs_files.bin_path;
    }

private:
    status simulation_new_model(const command::new_model_t& data) noexcept;
    status simulation_free_model(const command::free_model_t& data) noexcept;
    status simulation_copy_model(const command::copy_model_t& data) noexcept;

    status simulation_new_observer(
      const command::new_observer_t& data) noexcept;
    status simulation_free_observer(
      const command::free_observer_t& data) noexcept;
    status simulation_new_connection(
      const command::new_connection_t& data) noexcept;
    status simulation_free_connection(
      const command::free_connection_t& data) noexcept;

public:
    project() noexcept = default;

    static expected<project> load(const file_access&      fs,
                                  const component_access& cs,
                                  const file_path_id      file_id) noexcept;

    status load(const file_access& fs, const component_access& ids) noexcept;

    status save(const file_access& fs, const component_access& ids) noexcept;

    name_str   name;
    simulation sim;

    /// The input ports @c port_option::sum become sum ports of the simulation
    /// (@c simulation::alloc_sum_port), otherwise chains of @c qss3_sum_4.
    /// Not saved: the realizations give the same simulation.
    bool native_sum_ports = true;

    /// Assign a new @c component head. The previously allocated tree_node
    /// hierarchy is removed and a newly one is allocated.
    status set(const component_access& ids,
               const file_access&      fs,
               const component_id      compo_id) noexcept;

    /// Remove @c tree_node hierarchy and clear the @c component head.
    void clear() noexcept;

    auto head() const noexcept -> component_id;
    auto tn_head() const noexcept -> tree_node_id;

    /// Return the size and the capacity of the tree_nodes data_array.
    auto tree_nodes_size() const noexcept -> std::pair<int, int>;

    /// Builds the path from @c from (excluded) to the model @c mdl_id of
    /// @c to. @c from must be an ancestor of @c to.
    auto build_relative_path(const tree_node& from,
                             const tree_node& to,
                             const model_id   mdl_id) const noexcept
      -> relative_id_path;

    /// Follows a path from @c build_relative_path() where @c tn replaces the
    /// child of the source tree node: it reaches the same model in a sibling.
    ///
    /// @return Undefined identifiers if the path does not exist from @c tn.
    auto get_model(const tree_node&        tn,
                   const relative_id_path& path) const noexcept
      -> std::pair<tree_node_id, model_id>;

    void build_unique_id_path(const tree_node_id tn_id,
                              const model_id     mdl_id,
                              unique_id_path&    out) const noexcept;

    auto build_unique_id_path(const tree_node_id tn_id,
                              const model_id     mdl_id) const noexcept
      -> unique_id_path;

    void build_unique_id_path(const tree_node_id tn_id,
                              unique_id_path&    out) const noexcept;

    void build_unique_id_path(const tree_node&       model_unique_id_parent,
                              const std::string_view model_unique_id,
                              unique_id_path&        out) const noexcept;

    /** Search a model from the @c path. The first element is the root node
     * (top of the hierarchy), next element are tree nodes and finally, at
     * the last position in the @c unique_id_path, the name of the model. */
    auto get_model_path(const unique_id_path& path) const noexcept
      -> std::optional<std::pair<tree_node_id, model_id>>;

    auto get_tn_id(const unique_id_path& path) const noexcept -> tree_node_id;

    using output_state = sz;

    using tree_nodes_type = tree_node_array;

    tree_nodes_type tree_nodes;

    data_array<variable_observer, variable_observer_id> variable_observers;
    data_array<grid_observer, grid_observer_id>         grid_observers;
    data_array<graph_observer, graph_observer_id>       graph_observers;
    data_array<memory_observer, memory_observer_id>     memory_observers;

    /// Search the @c global_parameter_id of the model @c mdl_id of the tree
    /// node @c tn_id: in the parameters of the configurable children of the
    /// tree node, then in all the parameters.
    ///
    /// @return The @c global_parameter_id identifier if it exsits, @c
    /// undefined<global_parameter_id>() otherwise.
    auto get_parameter(const tree_node_id tn_id,
                       const model_id     mdl_id) const noexcept
      -> global_parameter_id;

    /// Copies the global parameter @c id in the parameter of its model in the
    /// simulation: the next initialization of the simulation uses it.
    void apply_parameter(const global_parameter_id id) noexcept;

    /// @return true if the global parameter @c id differs, bit by bit, from
    /// the parameter the project build gave to its model: only these are
    /// saved.
    bool is_parameter_changed(const global_parameter_id id) const noexcept;

    /// The parameter of a model just after the project build.
    struct built_parameter {
        parameter value;
    };

    id_data_array<void,
                  global_parameter_id,
                  allocator<new_delete_memory_resource>,
                  name_str,
                  tree_node_id, //!< model's parent
                  model_id,     //!< model to parametrize
                  parameter,    //!< Default parameter
                  built_parameter>
      parameters;

    using show_in_output = bool;

    id_data_array<void,
                  global_observable_id,
                  allocator<new_delete_memory_resource>,
                  name_str,
                  tree_node_id, //!< model's parent
                  model_id,     //!< model to observe
                  show_in_output>
      observables;

    /**
       @brief Alloc a new variable observer and assign a name.
       @return The new instance. Be carreful, use `can_alloc()` before
       running this function to ensure allocation is possible.
     */
    variable_observer& alloc_variable_observer() noexcept;

    /**
       @brief Alloc a new grid observer and assign a name.
       @return The new instance. Be carreful, use `can_alloc()` before
       running this function to ensure allocation is possible.
     */
    grid_observer& alloc_grid_observer() noexcept;

    /**
       @brief Alloc a new graph observer and assign a name.
       @return The new instance. Be carreful, use `can_alloc()` before
       running this function to ensure allocation is possible.
     */
    graph_observer& alloc_graph_observer() noexcept;

    /**
       @brief Alloc a new memory observer and assign a name.
       @return The new instance. Be carreful, use `can_alloc()` before
       running this function to ensure allocation is possible.
     */
    memory_observer& alloc_memory_observer() noexcept;

    registred_path_id observation_dir; /**< The output directory used by all
                                          text observation file. If undefined,
                                          the current repertory is used. */

    /// An identifier to the @c file_path. Assign this variable before using
    /// @c load() or @c save() functions.
    file_path_id project_file = file_path_id{ 0 };

private:
    component_id m_head    = undefined<component_id>();
    tree_node_id m_tn_head = undefined<tree_node_id>();

    class observation_files final : public observation_sink
    {
    public:
        file json_irtb;
        file bin_irtb;
        path json_path;
        path bin_path;

        /// Number of raw samples written for each observer, indexed by
        /// @c get_index(observer_id).
        struct written_samples {
            observer_id id    = undefined<observer_id>();
            u64         count = 0;
        };

        vector<written_samples> written;

        observation_files() noexcept = default;

        observation_files(observation_files&&) noexcept            = default;
        observation_files& operator=(observation_files&&) noexcept = default;

        observation_files(const observation_files&) noexcept
          : observation_sink()
        {}
        observation_files& operator=(const observation_files&) noexcept
        {
            (void)json_irtb.close();
            (void)bin_irtb.close();

            return *this;
        }

        status consume(const observation_batch& batch) noexcept override;
        void   rewind(const simulation& /*sim*/) noexcept override {}
    };

    observation_files obs_files;

    u32 m_simulation_id  = 0;
    u32 m_simulation_run = 0;
};

/// Converts the observation files of a run to a CSV file with the columns
/// `t,model_id,name,value`, in the order of the chunks of @c irb: the memory
/// does not depend on the size of the files. The raw samples are resampled
/// with the time step and the interpolation of the @c manifest, like the
/// curves of the simulation. An empty path or a missing file gives empty
/// names and the raw samples.
status write_observations_csv(const path& irb,
                              const path& manifest,
                              const path& csv) noexcept;

class grid_observer
{
public:
    name_str name;

    tree_node_id parent_id; /**< @c tree_node identifier ancestor of the model.
                               A grid component. */
    component_id compo_id;  /**< @c component in the grid to observe. */
    tree_node_id tn_id;     /**< @c tree_node identifier parent of the model. */
    model_id     mdl_id;    /**< @c model to observe. */

    vector<observer_id> observers;

private:
    vector<real> values;
    real         m_value_min = zero;
    real         m_value_max = zero;

public:
    std::span<const real> get_values() const noexcept
    {
        return { values.data(), values.size() };
    }

    /// The range of the colors: [scale_min, scale_max], or with @c auto_scale
    /// the range of the values observed at the last update().
    std::pair<real, real> color_range() const noexcept
    {
        return auto_scale ? std::pair{ m_value_min, m_value_max }
                          : std::pair{ static_cast<real>(scale_min),
                                       static_cast<real>(scale_max) };
    }

    fraction timestep = { 1, 10 }; /**< Affect resampler::m_dt. */

    /// Allocates or reuses an observer for each model.
    status init(project& pj, const component_access& ids) noexcept;

    /**
     * @brief For each observer in @c observers get the last observed value
     * (@c observer::last_value()).
     *
     * @param pj Get access of @c project::observations and @c
     * project::simulation::observers
     */
    void update(const project& pj) noexcept;

    float scale_min = -100.f;
    float scale_max = +100.f;
    i32   color_map = 0;
    i32   rows      = 0;
    i32   cols      = 0;
    bool  hexagon   = false; ///< The grid has the six neighborhood.

    /// The colors follow the values observed rather than [scale_min,
    /// scale_max]: the values of a QSS model leave any fixed range, while the
    /// states of a HSM keep one.
    bool auto_scale = true;
};

/** Draws the bytes of a @c logical_memory as an image, the screen of a CPU
 * mapped in its memory: @c rows lines of @c cols bytes from @c address. */
class memory_observer
{
public:
    name_str name;

    tree_node_id tn_id;  /**< @c tree_node identifier parent of the model. */
    model_id     mdl_id; /**< The @c logical_memory to observe. */

    u16   address   = 0x0200;
    i32   rows      = 32;
    i32   cols      = 32;
    float scale_min = 0.f;
    float scale_max = 15.f;
    i32   color_map = 0;

    /** Checks that the model is a @c logical_memory and that the area fits
     * in its memory. */
    status init(const project& pj) noexcept;

    /** Copies the bytes of the area, row by row, from the memory of the
     * simulation. */
    void update(const project& pj) noexcept;

    std::span<const real> get_values() const noexcept
    {
        return { values.data(), values.size() };
    }

private:
    vector<real> values;
};

class graph_observer
{
public:
    name_str name;

    tree_node_id parent_id; /**< @c tree_node identifier ancestor of the model.
                               A graph component. */
    component_id compo_id;  /**< @c component in the graph to observe. */
    tree_node_id tn_id;     /**< @c tree_node identifier parent of the model. */
    model_id     mdl_id;    /**< @c model to observe. */

    vector<observer_id> observers;

private:
    vector<real> values;
    real         m_value_min  = zero;
    real         m_value_max  = zero;
    u32          m_generation = 0;

public:
    /// Changes at each init(): the observed nodes may have changed.
    u32 generation() const noexcept { return m_generation; }

    auto get_values() const noexcept -> std::span<const real>
    {
        return { values.data(), values.size() };
    }

    /// The range of the colors: [scale_min, scale_max], or with @c auto_scale
    /// the range of the values observed at the last update().
    std::pair<real, real> color_range() const noexcept
    {
        return auto_scale ? std::pair{ m_value_min, m_value_max }
                          : std::pair{ static_cast<real>(scale_min),
                                       static_cast<real>(scale_max) };
    }

    fraction timestep = { 1, 10 }; /**< Affect resampler::m_dt. */

    /// Allocates or reuses an observer for each model.
    status init(project& pj, const component_access& ids) noexcept;

    /**
     * @brief For each observer in @c observers get the last observed value
     * (@c observer::last_value()).
     *
     * @param pj Get access of @c project::observations and @c
     * project::simulation::observers
     */
    void update(const project& pj) noexcept;

    float scale_min = -100.f;
    float scale_max = +100.f;
    i32   color_map = 0;

    /// The colors follow the values observed rather than [scale_min,
    /// scale_max]: the values of a QSS model leave any fixed range, while the
    /// states of a HSM keep one.
    bool auto_scale = true;

    /// The display shows only the nodes with an observer.
    bool hide_unobserved = false;
};

enum class plot_type_options : u8 {
    none,
    line,
    dash,
};

class variable_observer
{
public:
    name_str name;

    fraction timestep = { 1, 100 }; //!< Affect resampler::m_dt.

    enum class sub_id : u32;

    id_data_array<void,
                  sub_id,
                  irt::allocator<new_delete_memory_resource>,
                  tree_node_id,
                  model_id,
                  observer_id,
                  color,
                  plot_type_options,
                  name_str>
      subs;

public:
    //! @brief Fill the `observer_id` vector and initialize buffers.
    //!
    //! @details Build or reuse existing observer in `obs_id` vector for
    //! each pair `tn_id` and `mdl_id` and (re)initialize buffer reserve
    //! buffer.
    status init(project& pj) noexcept;

    //! @brief Fill the `observer_id` vector with undefined value.
    void clear() noexcept;

    //! @brief Search a `sub_id`  `tn` and `mdl`.
    sub_id find(const tree_node_id tn, const model_id mdl) noexcept;
    bool   exists(const tree_node_id tn) const noexcept;

    //! @brief Remove `sub_id` for all ` m_tn_ids` equal to `tn` and
    //! `mdl_ids` equal to `mdl`.
    //!
    //! @details Do nothing if `tn` and `mdl` is not found.
    void erase(const tree_node_id tn, const model_id mdl) noexcept;

    //! @brief Push data in all vectors if pair (`tn`, `mdl`) does not
    //! already exists.
    sub_id push_back(const tree_node_id      tn,
                     const model_id          mdl,
                     const color&            c = color{ 0.5f, 0.5f, 0.5f, 0.f },
                     const plot_type_options t = plot_type_options::line,
                     const std::string_view name = std::string_view{}) noexcept;

    bool     exists(const sub_id id) const noexcept { return subs.exists(id); }
    unsigned size() const noexcept { return subs.size(); }
};

struct modeling_reserve_definition {
    clamped_value<int, 512, INT_MAX> components{};
    clamped_value<int, 512, INT_MAX> grid_compos{};
    clamped_value<int, 512, INT_MAX> graph_compos{};
    clamped_value<int, 512, INT_MAX> generic_compos{};
    clamped_value<int, 512, INT_MAX> hsm_compos{};
    clamped_value<int, 16, INT_MAX>  regs{};
    clamped_value<int, 32, INT_MAX>  dirs{};
    clamped_value<int, 512, INT_MAX> files{};
};

/** A wrapper to a simulation project. Stores a references to the project file
 * (.pirt) file and a list of factors (parameters) and selections (observers).
 *
 * The simulation-component json file stores an access to the projet file via
 * but for each factor or selection/observation a unique_path_id is used. This
 * unique_path_id is unpack into the project in @c project or in
 * @c simulation_component_editor_data.
 */
class simulation_component
{
public:
    simulation_component() noexcept = default;

    /**
     * @brief  Moves project data into the simulation component and assign the
     * @c factor and @c selection data structure.
     * @param pj The project to take
     * @return
     */
    status assign(project&& pj_to_move) noexcept;

    /** Copy factors and selections data into @c embedded_simulation structure.
     * The @c unique_id_path and the @c tree_node_id are removes from
     * simulations factors and selections. */
    status copy_to(embedded_simulation& sim) const noexcept;

    /// The factors change the first real parameter of the model: only these
    /// dynamics use it as a value or a delay.
    static bool can_be_factor(const dynamics_type type) noexcept;

    using factor_t = id_data_array<void,
                                   factor_id,
                                   allocator<new_delete_memory_resource>,
                                   unique_id_path, //!< used in json
                                   tree_node_id,   //!< model's parent
                                   model_id,       //!< model to parametrize
                                   name_str,
                                   factor_type,
                                   single_factor,
                                   fixed_factor,
                                   random_factor,
                                   factor_link>;

    using selection_t = id_data_array<void,
                                      selection_id,
                                      allocator<new_delete_memory_resource>,
                                      unique_id_path, //!< used in json
                                      tree_node_id,   //!< model's parent
                                      model_id,       //!< model to parametrize
                                      name_str,
                                      criteria_type //!< Observation selection
                                                    //!< function
                                      >;

    factor_t           factors;
    selection_t        selections;
    objective_function objective;

    static constexpr u64 default_seed = 0x1357209348203948u;

    /// The number of sub-simulations of each scenario, at least 1.
    u32 replications = 1u;

    /// The seed of the replications: the replication r of each scenario uses
    /// a seed derived from this one and r.
    u64 seed = default_seed;

    /** pointer to the project file (.pirt) to load the project. */
    file_path_id file_id = undefined<file_path_id>();

    /** the project loaded before running a simulation or before modeling
     * activities. */
    project pj;
};

struct component_access {
    component_access() noexcept = default;

    component_access(const modeling_reserve_definition& ret) noexcept;

    using iterator       = typename id_array<component_id>::iterator;
    using const_iterator = typename id_array<component_id>::const_iterator;

    id_array<component_id>      ids;
    vector<component>           components;
    vector<color>               component_colors;
    vector<component_file_path> component_file_paths;
    vector<description_str>     component_descriptions;

    data_array<generic_component, generic_component_id> generic_components;
    data_array<grid_component, grid_component_id>       grid_components;
    data_array<graph_component, graph_component_id>     graph_components;
    data_array<hsm_component, hsm_component_id>         hsm_components;
    data_array<simulation_component, simulation_component_id> sim_components;

    data_array<hierarchical_state_machine, hsm_id> hsms;
    data_array<graph, graph_id>                    graphs;

    void free(const component_id id) noexcept;
    void clear(const component_id id) noexcept;

    bool exists(const component_id id) const noexcept { return ids.exists(id); }

    iterator       begin() noexcept { return ids.begin(); }
    iterator       end() noexcept { return ids.end(); }
    const_iterator begin() const noexcept { return ids.begin(); }
    const_iterator end() const noexcept { return ids.end(); }
    unsigned       size() const noexcept { return ids.size(); }
    int            ssize() const noexcept { return ids.ssize(); }

    /// Try to copy component @c src and its specific data (grid, generic)
    /// into a new component_id.
    expected<component_id> copy(const component_id src) noexcept;

    status copy(const internal_component src, const component_id dst) noexcept;

    /// Checks if the child can be added to the parent to avoid recursive
    /// loop (ie. a component child which need the same component in
    /// sub-child).
    bool can_add(const component_id parent,
                 const component_id other) const noexcept;

    /// @return The first child of @a id that is @a id or contains it, an
    /// undefined id if @a id does not contain itself.
    component_id find_recursive_child(const component_id id) const noexcept;

    /// @return The first other component that uses @a id: as a child, a cell,
    /// a node, through a HSM or simulation wrapper or in the project of a
    /// simulation. An undefined id if @a id is not used.
    component_id find_user(const component_id id) const noexcept;

    /// @return The first component that reads @a id: the file of a source, the
    /// dot file of a graph or the project of a simulation. An undefined id if
    /// @a id is not used.
    component_id find_file_user(const file_path_id id) const noexcept;

    bool can_alloc_component(int count) noexcept;
    bool can_alloc_grid_component(int count) noexcept;
    bool can_alloc_generic_component(int count) noexcept;
    bool can_alloc_graph_component(int count) noexcept;
    bool can_alloc_hsm_component(int count) noexcept;
    bool can_alloc_sim_component(int count) noexcept;

    component_id alloc_component() noexcept;
    component_id alloc_grid_component() noexcept;
    component_id alloc_generic_component() noexcept;
    /// A new graph component has its own empty graph, without file.
    component_id alloc_graph_component() noexcept;
    component_id alloc_hsm_component() noexcept;
    component_id alloc_sim_component() noexcept;

    /// The graph of @a g, null if it has none.
    graph*       graph_of(const graph_component& g) noexcept;
    const graph* graph_of(const graph_component& g) const noexcept;

    /// The graph of the dot file @a file, null if it is not read.
    graph* find_graph(const file_path_id file) noexcept;
};

struct file_access {
    file_access() noexcept = default;

    file_access(int r, int d, int f) noexcept
      : registred_paths(r)
      , dir_paths(d)
      , file_paths(f)
      , recorded_paths(r, reserve_tag)
    {}

    data_array<registred_path, registred_path_id> registred_paths;
    data_array<dir_path, dir_path_id>             dir_paths;
    data_array<file_path, file_path_id>           file_paths;
    vector<registred_path_id>                     recorded_paths;

    /// Adds the directories and the files of the registry not already known.
    /// @return the number of new files.
    int browse_registred(const registred_path_id id) noexcept;
    int browse_registreds() noexcept;

    /// Search a existing filename in the @c dir_path::children and with
    /// the type @c type. Use @c undefined_file to select any file with
    /// the corresponding @c filename.
    file_path_id find_file_in_directory(
      const dir_path_id      id,
      const std::string_view filename,
      const file_type        type = file_type::undefined_file) const noexcept;

    /**
     * Search the file @c reg:dir:file. Without @c reg, or with an unknown
     * one, the reference is relative: the registry @c from, the one of the
     * file that holds the reference, is searched first, then the others by
     * priority.
     * @return Founded @c file_path_id or @c undefined<file_path_id>().
     */
    file_path_id find_file(const std::string_view  reg,
                           const std::string_view  dir,
                           const std::string_view  file,
                           const registred_path_id from =
                             undefined<registred_path_id>()) const noexcept;

    /// The registry that holds the file, or @c undefined<registred_path_id>().
    registred_path_id registry_of(const file_path_id id) const noexcept;

    /// Search a directory name in the children directories of the @c
    /// registred_path lists.
    dir_path_id find_directory(const std::string_view name) const noexcept;

    /// Search a directory name in the @c registred_path_id
    dir_path_id find_directory_in_registry(
      const registred_path_id id,
      std::string_view        name) const noexcept;

    registred_path_id find_registred_path_by_name(
      const std::string_view name) const noexcept;

    file_path_id alloc_file(
      const dir_path_id      id,
      const std::string_view name = std::string_view(),
      const file_type        type = file_type::undefined_file) noexcept;

    dir_path_id alloc_dir(
      const registred_path_id id,
      const std::string_view  path = std::string_view()) noexcept;

    registred_path_id alloc_registred(const std::string_view name,
                                      const int              priority) noexcept;

    bool create_directories(const registred_path_id id) const noexcept;
    bool create_directories(const dir_path_id id) const noexcept;

    /// Removes @c dir_path_id and all @c file_id @c dir_path::children then
    /// remove directory from filesystem.
    void remove_directory(const dir_path_id id) noexcept;

    /// Removes @c file_id from the file system.
    /// @return false if the system refuses: the file keeps its identifier.
    bool remove_file(const file_path_id file) noexcept;

    /// Removes the file of a component and its description, the `.desc` file
    /// with the same name, from the file system.
    /// @return false if the system refuses to remove the component: its files
    /// are kept.
    bool remove_component_files(const file_path_id file) noexcept;

    expected<path> get_fs_path(const file_path_id id) const noexcept;

    struct full_file_access_result {
        registred_path_id reg_id  = undefined<registred_path_id>();
        dir_path_id       dir_id  = undefined<dir_path_id>();
        file_path_id      file_id = undefined<file_path_id>();
    };

    /// Returns the full access to the @c file_id. If @c file_id, @c dir_path_id
    /// or registred_path_id are undefined, the full struct is empty.
    full_file_access_result get_full_access(
      const file_path_id file_id) const noexcept;
};

/**
 * The components and the files of the user.
 *
 * The owner thread, the thread that builds the modeling (the thread of the
 * GUI, the game thread of Unreal Engine, the command line tools), is its only
 * writer:
 * - the owner reads without lock, its reads and writes may nest;
 * - another thread only reads, under a shared lock, and never nests its
 *   reads: a callback passes its references instead. A task that changes the
 *   modeling posts the change to the owner.
 */
class modeling
{
public:
    /**
     * Ctor parameters are used to initialized the default stock of all
     * data-array and observations objects.
     *
     * \param res A definition of capacity for all containers.
     */
    modeling(const modeling_reserve_definition& res =
               modeling_reserve_definition()) noexcept;

    /// Browse the file system then reads the content of the components and the
    /// graphs not already read: call it again to add new files.
    status fill_components() noexcept;

    status save(const component_access& ids,
                const file_access&      fs,
                const component_id      id) noexcept;

    /// Runs `fn(const file_access&, const component_access&)`.
    template<typename Fn>
    auto read(Fn&& fn) const noexcept -> std::decay_t<
      std::invoke_result_t<Fn, const file_access&, const component_access&>>
    {
        if (is_owner_thread())
            return std::invoke(std::forward<Fn>(fn), m_files, m_ids);

        const reader_guard guard;
        std::shared_lock   lock(m_mutex);
        return std::invoke(std::forward<Fn>(fn), m_files, m_ids);
    }

    /// Owner thread only: waits for the readers of the other threads, then
    /// runs `fn(file_access&, component_access&)`.
    template<typename Fn>
    auto write(Fn&& fn) noexcept
      -> std::decay_t<std::invoke_result_t<Fn, file_access&, component_access&>>
    {
        debug::ensure(is_owner_thread() and not m_writing);

        std::unique_lock   lock(m_mutex);
        const writer_guard guard(*this);
        return std::invoke(std::forward<Fn>(fn), m_files, m_ids);
    }

    /**
     * Owner thread only: runs `fn(file_access&, component_access&)` if no
     * other thread reads, without waiting.
     * @return @c bool for a void callback, otherwise a @c std::optional of the
     * result: false or empty if another thread reads.
     */
    template<typename Fn>
    auto try_write(Fn&& fn) noexcept
    {
        using result_type = std::decay_t<
          std::invoke_result_t<Fn, file_access&, component_access&>>;

        debug::ensure(is_owner_thread() and not m_writing);

        std::unique_lock lock(m_mutex, std::try_to_lock);

        if constexpr (std::is_void_v<result_type>) {
            if (not lock.owns_lock())
                return false;

            const writer_guard guard(*this);
            std::invoke(std::forward<Fn>(fn), m_files, m_ids);
            return true;
        } else {
            if (not lock.owns_lock())
                return std::optional<result_type>{};

            const writer_guard guard(*this);
            return std::optional<result_type>{ std::invoke(std::forward<Fn>(fn),
                                                           m_files, m_ids) };
        }
    }

    bool is_owner_thread() const noexcept
    {
        return std::this_thread::get_id() == m_owner;
    }

    /// Incremented by each write: a reader compares it to skip an unchanged
    /// modeling.
    u64 version() const noexcept
    {
        return m_version.load(std::memory_order_acquire);
    }

    modeling_status state = modeling_status::unmodified;

private:
    // Counts the reads of the calling thread: they must not nest, a shared
    // lock taken twice deadlocks behind a waiting writer.
    struct reader_guard {
        reader_guard() noexcept;
        ~reader_guard() noexcept;
    };

    // The version changes before the unlock: a reader that sees the new
    // modeling also sees the new version.
    struct writer_guard {
        explicit writer_guard(modeling& m) noexcept
          : mod(m)
        {
            mod.m_writing = true;
        }

        ~writer_guard() noexcept
        {
            mod.m_writing = false;
            mod.m_version.fetch_add(1, std::memory_order_acq_rel);
        }

        modeling& mod;
    };

    void fill_graphs(std::span<const graph_id> graph_ids) noexcept;
    void fill_pending_components() noexcept;

    std::thread::id           m_owner = std::this_thread::get_id();
    mutable std::shared_mutex m_mutex;
    std::atomic<u64>          m_version{ 0 };
    bool                      m_writing = false;

    file_access      m_files;
    component_access m_ids;
};

/* ------------------------------------------------------------------
   Child part
 */

inline connection::connection(child_id src_,
                              port     p_src_,
                              child_id dst_,
                              port     p_dst_) noexcept
  : src{ src_ }
  , dst{ dst_ }
  , index_src{ p_src_ }
  , index_dst{ p_dst_ }
{}

inline connection::connection(child_id src_,
                              port_id  p_src_,
                              child_id dst_,
                              port_id  p_dst_) noexcept
  : src{ src_ }
  , dst{ dst_ }
  , index_src{ .compo = p_src_, .model = 0 }
  , index_dst{ .compo = p_dst_, .model = 0 }
{}

inline connection::connection(child_id src_,
                              int      p_src_,
                              child_id dst_,
                              port_id  p_dst_) noexcept
  : src{ src_ }
  , dst{ dst_ }
  , index_src{ .compo = {}, .model = p_src_ }
  , index_dst{ .compo = p_dst_, .model = 0 }
{}

inline connection::connection(child_id src_,
                              port_id  p_src_,
                              child_id dst_,
                              int      p_dst_) noexcept
  : src{ src_ }
  , dst{ dst_ }
  , index_src{ .compo = p_src_, .model = 0 }
  , index_dst{ .compo = {}, .model = p_dst_ }
{}

inline connection::connection(child_id src_,
                              int      p_src_,
                              child_id dst_,
                              int      p_dst_) noexcept
  : src{ src_ }
  , dst{ dst_ }
  , index_src{ .compo = {}, .model = p_src_ }
  , index_dst{ .compo = {}, .model = p_dst_ }
{}

inline grid_component::child::child(const component_id compo_id_,
                                    const i32          r_,
                                    const i32          c_) noexcept
  : compo_id(compo_id_)
  , row(r_)
  , col(c_)
{}

inline graph_component::child::child(const component_id  compo_id_,
                                     const graph_node_id node_id_) noexcept
  : compo_id(compo_id_)
  , node_id(node_id_)
{}

inline generic_component::child::child(dynamics_type type) noexcept
  : id{ .mdl_type = type }
  , type{ child_type::model }
{}

inline generic_component::child::child(component_id component) noexcept
  : id{ .compo_id = component }
  , type{ child_type::component }
{}

inline tree_node::tree_node(component_id           id_,
                            const std::string_view uid) noexcept
  : id(id_)
  , unique_id(uid)
{}

inline tree_node::tree_node(const tree_node& other) noexcept
  : id(other.id)
  , children(other.children)
  , unique_id(other.unique_id)
  , unique_id_to_tree_node_id(other.unique_id_to_tree_node_id)
  , unique_id_to_model_id(other.unique_id_to_model_id)
  , model_id_to_unique_id(other.model_id_to_unique_id)
  , parameters_ids(other.parameters_ids)
  , observables_ids(other.observables_ids)
  , variable_observer_ids(other.variable_observer_ids)
  , graph_observer_ids(other.graph_observer_ids)
  , grid_observer_ids(other.grid_observer_ids)
{}

inline tree_node::tree_node(tree_node&& other) noexcept
  : tree(std::move(other.tree))
  , id(other.id)
  , children(std::move(other.children))
  , unique_id(other.unique_id)
  , unique_id_to_tree_node_id(std::move(other.unique_id_to_tree_node_id))
  , unique_id_to_model_id(std::move(other.unique_id_to_model_id))
  , model_id_to_unique_id(std::move(other.model_id_to_unique_id))
  , parameters_ids(std::move(other.parameters_ids))
  , observables_ids(std::move(other.observables_ids))
  , variable_observer_ids(std::move(other.variable_observer_ids))
  , graph_observer_ids(std::move(other.graph_observer_ids))
  , grid_observer_ids(std::move(other.grid_observer_ids))
{
    if (auto* parent = tree.get_parent())
        for (auto& child : parent->children)
            if (child.is_tree_node() and child.tn == &other)
                child.tn = this;
}

inline tree_node_array::tree_node_array(const tree_node_array& other) noexcept
  : base_type(other)
{
    link_as(other);
}

inline tree_node_array& tree_node_array::operator=(
  const tree_node_array& other) noexcept
{
    if (this != &other) {
        base_type::clear();
        base_type::operator=(other);
        link_as(other);
    }

    return *this;
}

inline void tree_node_array::link_as(const tree_node_array& src) noexcept
{
    const auto to_this = [&](const tree_node* tn) noexcept -> tree_node* {
        return tn ? try_to_get(src.get_id(*tn)) : nullptr;
    };

    const auto to_this_tree =
      [&](const hierarchy<tree_node>* h) noexcept -> hierarchy<tree_node>* {
        auto* tn = h ? to_this(h->id()) : nullptr;
        return tn ? &tn->tree : nullptr;
    };

    for (const auto& from : src) {
        auto& to = *try_to_get(src.get_id(from));

        to.tree.link_as(from.tree, &to, to_this_tree);

        for (auto& child : to.children)
            if (child.is_tree_node())
                child.tn = to_this(child.tn);
    }
}

/**
 * The journal of the commands applied to the simulation of a project: each
 * command with the step after which it was applied and the date of the
 * clock. The player of the simulation applies them again when it replays the
 * steps (see @c simulation_player::set_edition_replay()): the history is kept
 * through the editions, and a game can be replayed after a new build of the
 * simulation (@c project::simulation_init() then @c
 * simulation_player::start()), or saved (@c save_journal()).
 *
 * To start a new game, @c clear() the journal before the start.
 */
class command_journal final : public edition_replay
{
public:
    struct entry {
        u64     step = 0;
        time    t    = time_domain::zero;
        command cmd;
    };

    explicit command_journal(project& pj) noexcept
      : m_pj(pj)
    {}

    /**
     * Applies the commands of @c queue (see @c project::apply_commands()) and
     * records the commands that succeed at the step @c step and at the date
     * of the clock. Call it inside @c simulation_player::edit() with @c
     * simulation_player::step().
     */
    status apply(command_queue& queue, u64 step) noexcept;

    time   edition_time(u64 step) const noexcept override;
    status replay(u64 step) noexcept override;
    void   forget_after(u64 step) noexcept override;

    /// Sorted by step, then in the order of the editions.
    std::span<const entry> entries() const noexcept
    {
        return std::span(m_entries.data(), m_entries.size());
    }

    /// Adds an entry after the others (a journal read from a file).
    /// @return false if @c e is before the last entry or without memory.
    bool push(const entry& e) noexcept;

    void clear() noexcept { m_entries.clear(); }

private:
    project&      m_pj;
    vector<entry> m_entries;
};

/*
   Project part
 */

inline bool command_queue::push(const command& cmd) noexcept
{
    const auto tail = m_tail.load(std::memory_order_relaxed);
    const auto head = m_head.load(std::memory_order_acquire);

    if (tail - head >= capacity)
        return false;

    m_buffer[tail % capacity] = cmd;
    m_tail.store(tail + 1u, std::memory_order_release);

    return true;
}

inline bool command_queue::empty() const noexcept
{
    return m_head.load(std::memory_order_acquire) ==
           m_tail.load(std::memory_order_acquire);
}

template<typename Fn>
inline void command_queue::consume(Fn&& fn) noexcept
{
    auto       head = m_head.load(std::memory_order_relaxed);
    const auto tail = m_tail.load(std::memory_order_acquire);

    for (; head != tail; ++head)
        fn(std::as_const(m_buffer[head % capacity]));

    m_head.store(head, std::memory_order_release);
}

inline void command_queue::clear() noexcept
{
    m_head.store(m_tail.load(std::memory_order_acquire),
                 std::memory_order_release);
}

} // namespace irt

#endif
