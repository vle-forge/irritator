// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_COMPONENT_IO_2026
#define ORG_VLEPROJECT_IRRITATOR_APP_COMPONENT_IO_2026

#include <irritator/modeling.hpp>

#include <string_view>

namespace irt {

/// The input and the output ports, connections and packs are edited by the
/// same code.
enum class io_side : u8 { input, output };

component::port_type&       ports_of(component& c, io_side side) noexcept;
const component::port_type& ports_of(const component& c, io_side side) noexcept;

vector<connection_pack>& packs_of(component& c, io_side side) noexcept;

/// @return True if the ports of @a type are connected to its children: a
/// generic, a grid or a graph component.
bool has_children(component_type type) noexcept;

/// What a port of a component is connected to: a port of a child of a generic
/// component, of a cell of a grid or of a node of a graph. Only the members
/// of the type of the component are used.
struct io_target {
    child_id         child = undefined<child_id>();
    graph_node_id    node  = undefined<graph_node_id>();
    i32              row   = 0;
    i32              col   = 0;
    connection::port port  = {};

    bool has_port() const noexcept
    {
        return is_defined(port.compo) or port.model >= 0;
    }

    friend bool operator==(const io_target&,
                           const io_target&) noexcept = default;
};

/// A connection of any type of component.
struct io_connection {
    u32       id     = 0; ///< An input or output connection identifier.
    port_id   parent = undefined<port_id>();
    io_target target;
};

/// A port of a target: of a component or of a model.
struct io_port {
    connection::port port = {};
    std::string_view name;
};

void list_connections(const component_access& ids,
                      const component&        compo,
                      io_side                 side,
                      vector<io_connection>&  out) noexcept;

/// The ports on the @a side of the child, cell or node of @a target. The list
/// is empty if it does not exist.
void list_ports(const component_access& ids,
                const component&        compo,
                io_side                 side,
                const io_target&        target,
                vector<io_port>&        out) noexcept;

/// The name of the child, cell or node. One without name is described by its
/// type and its index.
small_string<128> target_name(const component_access& ids,
                              const component&        compo,
                              const io_target&        target) noexcept;

/// The children of a generic component or the nodes of a graph whose name
/// contains @a filter. The cells of a grid are not listed: their row and
/// column are enough.
void list_targets(const component_access& ids,
                  const component&        compo,
                  std::string_view        filter,
                  vector<io_target>&      out) noexcept;

/// The distinct components used by the children, the cells or the nodes.
void list_child_components(const component_access& ids,
                           const component&        compo,
                           vector<component_id>&   out) noexcept;

/// @return True if a port other than @a except is named @a name.
bool is_port_name_used(const component::port_type& ports,
                       std::string_view            name,
                       port_id except = undefined<port_id>()) noexcept;

/// Adds a port named @a prefix, followed by a number if the name is used: the
/// ports with the same name are merged when the file is read.
/// @return Undefined if there is not enough memory.
port_id add_port(component::port_type& ports, std::string_view prefix) noexcept;

/// The text of a connection, empty if one of its ports or its target no longer
/// exists.
small_string<254> describe(const component_access& ids,
                           const component&        compo,
                           io_side                 side,
                           const io_connection&    con) noexcept;

/// Adds the connection to the component @a id.
/// @return An error if it already exists, if its target does not exist or if
/// there is not enough memory.
status connect(component_access& ids,
               component_id      id,
               io_side           side,
               port_id           parent,
               const io_target&  target) noexcept;

/// @param con The identifier given by @c list_connections().
void disconnect(component_access& ids,
                component_id      id,
                io_side           side,
                u32               con) noexcept;

} // namespace irt

#endif
