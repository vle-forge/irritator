// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#ifndef ORG_VLEPROJECT_IRRITATOR_APP_COMPONENT_IO_EDITOR_2026
#define ORG_VLEPROJECT_IRRITATOR_APP_COMPONENT_IO_EDITOR_2026

#include "component-io.hpp"

#include <array>

namespace irt {

class application;

/// The ports, the connections and the connection packs of a component, in
/// collapsible sections.
class component_io_editor
{
public:
    /// Shows the sections of the component @a id, edited in the copy @a compo.
    /// The connections are not in @a compo: their changes are posted to the
    /// modeling.
    /// @return True if @a compo is changed.
    bool show(application& app, component_id id, component& compo) noexcept;

private:
    /// The connection and the pack being built on each side.
    struct side_state {
        port_id         parent = undefined<port_id>();
        io_target       target;
        connection_pack pack;
    };

    bool show_ports(component& compo, io_side side) noexcept;

    void show_connections(application&            app,
                          const component_access& ids,
                          component_id            id,
                          const component&        compo,
                          io_side                 side) noexcept;

    void show_new_connection(application&            app,
                             const component_access& ids,
                             component_id            id,
                             const component&        compo,
                             io_side                 side) noexcept;

    void show_target(const component_access& ids,
                     const component&        compo,
                     io_target&              target) noexcept;

    bool show_packs(const component_access& ids,
                    component&              compo,
                    io_side                 side) noexcept;

    std::array<side_state, 2> m_sides;
    small_string<64>          m_filter;

    // Rebuilt at each use, kept to reuse their memory.
    vector<io_connection> m_connections;
    vector<io_target>     m_targets;
    vector<io_port>       m_ports;
    vector<component_id>  m_children;
};

} // namespace irt

#endif
