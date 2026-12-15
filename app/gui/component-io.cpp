// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "component-io.hpp"
#include "component-list.hpp"

#include <irritator/format.hpp>
#include <irritator/helpers.hpp>
#include <irritator/io.hpp>

#include <algorithm>

namespace irt {

component::port_type& ports_of(component& c, const io_side side) noexcept
{
    return side == io_side::input ? c.x : c.y;
}

const component::port_type& ports_of(const component& c,
                                     const io_side    side) noexcept
{
    return side == io_side::input ? c.x : c.y;
}

vector<connection_pack>& packs_of(component& c, const io_side side) noexcept
{
    return side == io_side::input ? c.input_connection_pack
                                  : c.output_connection_pack;
}

bool has_children(const component_type type) noexcept
{
    return type == component_type::generic or type == component_type::grid or
           type == component_type::graph;
}

/// Calls @a fn with the generic, grid or graph component of @a compo.
template<typename Access, typename Function>
static void visit_parent(Access&          ids,
                         const component& compo,
                         Function&&       fn) noexcept
{
    switch (compo.type) {
    case component_type::generic:
        if (auto* g = ids.generic_components.try_to_get(compo.id.generic_id))
            fn(*g);
        break;

    case component_type::grid:
        if (auto* g = ids.grid_components.try_to_get(compo.id.grid_id))
            fn(*g);
        break;

    case component_type::graph:
        if (auto* g = ids.graph_components.try_to_get(compo.id.graph_id))
            fn(*g);
        break;

    case component_type::none:
    case component_type::hsm:
    case component_type::simulation:
        break;
    }
}

static io_target target_of(
  const generic_component::input_connection& con) noexcept
{
    return io_target{ .child = con.dst, .port = con.port };
}

static io_target target_of(
  const generic_component::output_connection& con) noexcept
{
    return io_target{ .child = con.src, .port = con.port };
}

template<typename Connection>
    requires requires(const Connection& con) { con.row; }
static io_target target_of(const Connection& con) noexcept
{
    return io_target{ .row  = con.row,
                      .col  = con.col,
                      .port = connection::port{ .compo = con.id } };
}

template<typename Connection>
    requires requires(const Connection& con) { con.v; }
static io_target target_of(const Connection& con) noexcept
{
    return io_target{ .node = con.v,
                      .port = connection::port{ .compo = con.id } };
}

void list_connections(const component_access& ids,
                      const component&        compo,
                      const io_side           side,
                      vector<io_connection>&  out) noexcept
{
    out.clear();

    visit_parent(ids, compo, [&](const auto& g) noexcept {
        if (side == io_side::input) {
            for (const auto& con : g.input_connections)
                out.emplace_back(
                  io_connection{ .id = ordinal(g.input_connections.get_id(con)),
                                 .parent = con.x,
                                 .target = target_of(con) });
        } else {
            for (const auto& con : g.output_connections)
                out.emplace_back(io_connection{
                  .id     = ordinal(g.output_connections.get_id(con)),
                  .parent = con.y,
                  .target = target_of(con) });
        }
    });
}

/// @return The component of the target, undefined for a model.
static component_id component_of(const component_access& ids,
                                 const component&        compo,
                                 const io_target&        target) noexcept
{
    auto ret = undefined<component_id>();

    if (compo.type == component_type::generic) {
        if (const auto* g = ids.generic_components.try_to_get(
              compo.id.generic_id))
            if (const auto* ch = g->children.try_to_get(target.child);
                ch and ch->type == child_type::component)
                ret = ch->id.compo_id;
    } else if (compo.type == component_type::grid) {
        if (const auto* g = ids.grid_components.try_to_get(compo.id.grid_id);
            g and g->is_coord_valid(target.row, target.col))
            ret = g->children()[g->pos(target.row, target.col)];
    } else if (compo.type == component_type::graph) {
        if (const auto* gc = ids.graph_components.try_to_get(compo.id.graph_id))
            if (const auto* g = ids.graph_of(*gc);
                g and g->nodes.exists(target.node))
                ret = g->node_components[get_index(target.node)];
    }

    return ret;
}

void list_ports(const component_access& ids,
                const component&        compo,
                const io_side           side,
                const io_target&        target,
                vector<io_port>&        out) noexcept
{
    out.clear();

    if (const auto id = component_of(ids, compo, target); ids.exists(id)) {
        const auto& ports = ports_of(ids.components[id], side);
        for (const auto p : ports)
            out.emplace_back(io_port{ .port = connection::port{ .compo = p },
                                      .name = ports.get<port_str>(p).sv() });
        return;
    }

    if (compo.type != component_type::generic)
        return;

    const auto* g  = ids.generic_components.try_to_get(compo.id.generic_id);
    const auto* ch = g ? g->children.try_to_get(target.child) : nullptr;
    if (not ch or ch->type != child_type::model)
        return;

    const auto names = side == io_side::input
                         ? get_input_port_names(ch->id.mdl_type)
                         : get_output_port_names(ch->id.mdl_type);

    for (auto i = 0; std::cmp_less(i, names.size()); ++i)
        out.emplace_back(
          io_port{ .port = connection::port{ .model = i }, .name = names[i] });
}

small_string<128> target_name(const component_access& ids,
                              const component&        compo,
                              const io_target&        target) noexcept
{
    if (compo.type == component_type::grid)
        return format_n<128>("cell {},{}", target.row, target.col);

    if (compo.type == component_type::graph) {
        const auto* gc = ids.graph_components.try_to_get(compo.id.graph_id);
        const auto* g  = gc ? ids.graph_of(*gc) : nullptr;
        const auto  i  = get_index(target.node);

        return g and g->nodes.exists(target.node) and
                   not g->node_names[i].empty()
                 ? format_n<128>("node {}", g->node_names[i])
                 : format_n<128>("node #{}", i);
    }

    if (compo.type == component_type::generic) {
        const auto* g  = ids.generic_components.try_to_get(compo.id.generic_id);
        const auto* ch = g ? g->children.try_to_get(target.child) : nullptr;
        const auto  i  = get_index(target.child);

        if (ch) {
            if (not g->children_names[i].empty())
                return format_n<128>("{}", g->children_names[i].sv());

            if (ch->type == child_type::model)
                return format_n<128>(
                  "{} #{}", dynamics_type_names[ordinal(ch->id.mdl_type)], i);

            if (ids.exists(ch->id.compo_id))
                return format_n<128>(
                  "{} #{}", ids.components[ch->id.compo_id].name.sv(), i);
        }
    }

    return {};
}

void list_targets(const component_access& ids,
                  const component&        compo,
                  const std::string_view  filter,
                  vector<io_target>&      out) noexcept
{
    out.clear();

    const auto add = [&](const io_target& target) noexcept {
        if (contains_nocase(target_name(ids, compo, target).sv(), filter))
            out.push_back(target);
    };

    if (compo.type == component_type::generic) {
        if (const auto* g = ids.generic_components.try_to_get(
              compo.id.generic_id))
            for (const auto& ch : g->children)
                add(io_target{ .child = g->children.get_id(ch) });
    } else if (compo.type == component_type::graph) {
        if (const auto* gc = ids.graph_components.try_to_get(compo.id.graph_id))
            if (const auto* g = ids.graph_of(*gc))
                for (const auto id : g->nodes)
                    add(io_target{ .node = id });
    }
}

void list_child_components(const component_access& ids,
                           const component&        compo,
                           vector<component_id>&   out) noexcept
{
    out.clear();

    const auto add = [&](const component_id id) noexcept {
        if (ids.exists(id) and std::ranges::find(out, id) == out.end())
            out.push_back(id);
    };

    if (compo.type == component_type::generic) {
        if (const auto* g = ids.generic_components.try_to_get(
              compo.id.generic_id))
            for (const auto& ch : g->children)
                if (ch.type == child_type::component)
                    add(ch.id.compo_id);
    } else if (compo.type == component_type::grid) {
        if (const auto* g = ids.grid_components.try_to_get(compo.id.grid_id))
            for (const auto& use : g->uses())
                add(use.id);
    } else if (compo.type == component_type::graph) {
        if (const auto* gc = ids.graph_components.try_to_get(compo.id.graph_id))
            if (const auto* g = ids.graph_of(*gc))
                for (const auto& use : g->component_uses)
                    add(use.id);
    }
}

bool is_port_name_used(const component::port_type& ports,
                       const std::string_view      name,
                       const port_id               except) noexcept
{
    for (const auto id : ports)
        if (id != except and ports.get<port_str>(id).sv() == name)
            return true;

    return false;
}

port_id add_port(component::port_type&  ports,
                 const std::string_view prefix) noexcept
{
    if (not ports.can_alloc(1))
        return undefined<port_id>();

    // A truncated number would give a name already used, forever: the prefix
    // is shortened instead.
    port_str name = prefix;
    for (auto i = 2; is_port_name_used(ports, name.sv()); ++i) {
        const auto number = format_n<16>("-{}", i);
        const auto room   = port_str{}.capacity() - 1 - number.size();

        name = prefix.substr(0, room);
        name.append(number.sv());
    }

    const auto id              = ports.alloc_id();
    ports.get<port_str>(id)    = name;
    ports.get<port_option>(id) = port_option::classic;
    ports.get<position>(id).reset();

    return id;
}

small_string<254> describe(const component_access& ids,
                           const component&        compo,
                           const io_side           side,
                           const io_connection&    con) noexcept
{
    const auto& parents = ports_of(compo, side);
    if (not parents.exists(con.parent))
        return {};

    vector<io_port> ports;
    list_ports(ids, compo, side, con.target, ports);

    const auto it = std::ranges::find_if(
      ports, [&](const auto& p) noexcept { return p.port == con.target.port; });
    if (it == ports.end())
        return {};

    const auto name   = target_name(ids, compo, con.target);
    const auto parent = parents.get<port_str>(con.parent).sv();

    return side == io_side::input
             ? format_n<254>("{} -> {}:{}", parent, name.sv(), it->name)
             : format_n<254>("{}:{} -> {}", name.sv(), it->name, parent);
}

static status connect_to(generic_component& g,
                         const io_side      side,
                         const port_id      parent,
                         const io_target&   target) noexcept
{
    const auto* child = g.children.try_to_get(target.child);
    if (not child)
        return make_error(modeling_errc::component_not_found);

    return side == io_side::input
             ? g.connect_input(parent, *child, target.port)
             : g.connect_output(parent, *child, target.port);
}

static status connect_to(grid_component&  g,
                         const io_side    side,
                         const port_id    parent,
                         const io_target& target) noexcept
{
    if (not g.is_coord_valid(target.row, target.col))
        return make_error(modeling_errc::component_not_found);

    if (side == io_side::input) {
        if (auto r = g.connect_input(parent, target.row, target.col,
                                     target.port.compo);
            r.has_error())
            return r.error();
    } else {
        if (auto r = g.connect_output(parent, target.row, target.col,
                                      target.port.compo);
            r.has_error())
            return r.error();
    }

    return success();
}

static status connect_to(graph_component& g,
                         const io_side    side,
                         const port_id    parent,
                         const io_target& target) noexcept
{
    if (side == io_side::input) {
        if (auto r = g.connect_input(parent, target.node, target.port.compo);
            r.has_error())
            return r.error();
    } else {
        if (auto r = g.connect_output(parent, target.node, target.port.compo);
            r.has_error())
            return r.error();
    }

    return success();
}

status connect(component_access&  ids,
               const component_id id,
               const io_side      side,
               const port_id      parent,
               const io_target&   target) noexcept
{
    status ret = error_code(modeling_errc::component_not_found);

    if (ids.exists(id) and ports_of(ids.components[id], side).exists(parent))
        visit_parent(ids, ids.components[id], [&](auto& g) noexcept {
            ret = connect_to(g, side, parent, target);
        });

    return ret;
}

void disconnect(component_access&  ids,
                const component_id id,
                const io_side      side,
                const u32          con) noexcept
{
    if (not ids.exists(id))
        return;

    visit_parent(ids, ids.components[id], [&](auto& g) noexcept {
        if (side == io_side::input)
            g.input_connections.free(enum_cast<input_connection_id>(con));
        else
            g.output_connections.free(enum_cast<output_connection_id>(con));
    });
}

} // namespace irt
