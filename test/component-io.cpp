// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "component-io.hpp"

#include <irritator/modeling.hpp>

#include <boost/ut.hpp>

static irt::port_id add_port(irt::component&        c,
                             const irt::io_side     side,
                             const std::string_view name) noexcept
{
    return side == irt::io_side::input ? c.get_or_add_x(name)
                                       : c.get_or_add_y(name);
}

/// Connects the first port of @a target with the port @a parent, then checks
/// the list, the text, the duplicates and the removal.
static void check_connection(irt::component_access&  ids,
                             const irt::component_id id,
                             const irt::io_side      side,
                             const irt::port_id      parent,
                             irt::io_target          target,
                             const std::string_view  text)
{
    using namespace boost::ut;

    const auto& compo = ids.components[id];

    irt::vector<irt::io_port> ports;
    irt::list_ports(ids, compo, side, target, ports);
    expect(fatal(not ports.empty()));
    target.port = ports.back().port;
    expect(target.has_port());

    expect(fatal(irt::connect(ids, id, side, parent, target).has_value()));

    irt::vector<irt::io_connection> cons;
    irt::list_connections(ids, compo, side, cons);
    expect(fatal(eq(cons.size(), 1u)));
    expect(cons[0].parent == parent);
    expect(cons[0].target == target);
    const auto desc = irt::describe(ids, compo, side, cons[0]);
    expect(desc.sv() == text) << desc.sv();

    auto broken        = cons[0];
    broken.target.port = { .compo = irt::enum_cast<irt::port_id>(0xfff0fff) };
    expect(irt::describe(ids, compo, side, broken).empty());

    irt::disconnect(ids, id, side, cons[0].id);
    irt::list_connections(ids, compo, side, cons);
    expect(cons.empty());
}

int main()
{
    using namespace boost::ut;
    using irt::io_side;

    irt::on_error_callback = nullptr;

    "a child without input is connected by its output"_test = [] {
        irt::modeling mod;
        mod.write([](auto&, auto& ids) {
            // More outputs than inputs: their identifiers are not the same.
            const auto src = ids.alloc_generic_component();
            ids.components[src].get_or_add_y("a");
            ids.components[src].get_or_add_y("b");

            const auto id  = ids.alloc_generic_component();
            const auto out = add_port(ids.components[id], io_side::output,
                                      "out");
            auto&      gen = ids.generic_components.get(
              ids.components[id].id.generic_id);
            expect(fatal(gen.grow_children(2)));

            auto&      ch                             = gen.alloc(src);
            const auto ch_id                          = gen.children.get_id(ch);
            gen.children_names[irt::get_index(ch_id)] = "gen";

            check_connection(ids, id, io_side::output, out,
                             irt::io_target{ .child = ch_id }, "gen:b -> out");

            irt::vector<irt::io_port> ports;
            irt::list_ports(ids, ids.components[id], io_side::input,
                            irt::io_target{ .child = ch_id }, ports);
            expect(ports.empty());
        });
    };

    "a model without name is connected on both sides"_test = [] {
        irt::modeling mod;
        mod.write([](auto&, auto& ids) {
            const auto id  = ids.alloc_generic_component();
            auto&      c   = ids.components[id];
            const auto in  = add_port(c, io_side::input, "in");
            const auto out = add_port(c, io_side::output, "out");
            auto&      gen = ids.generic_components.get(c.id.generic_id);
            expect(fatal(gen.grow_children(1)));

            const auto ch = gen.children.get_id(
              gen.alloc(irt::dynamics_type::queue));
            gen.children_names[irt::get_index(ch)].clear();

            check_connection(ids, id, io_side::input, in,
                             irt::io_target{ .child = ch },
                             "in -> queue #0:in");
            check_connection(ids, id, io_side::output, out,
                             irt::io_target{ .child = ch },
                             "queue #0:out -> out");
        });
    };

    "the new ports have distinct names"_test = [] {
        irt::component c;
        const auto     a = irt::add_port(c.x, "in");
        const auto     b = irt::add_port(c.x, "in");
        const auto     d = irt::add_port(c.x, "in");
        expect(c.x.get<irt::port_str>(a).sv() == "in");
        expect(c.x.get<irt::port_str>(b).sv() == "in-2");
        expect(c.x.get<irt::port_str>(d).sv() == "in-3");
        expect(irt::is_port_name_used(c.x, "in"));
        expect(not irt::is_port_name_used(c.x, "in", a));

        for (auto i = 0; i < 150; ++i)
            expect(irt::is_defined(irt::add_port(c.y, "out")));
        expect(eq(c.y.size(), 150u));

        for (const auto id : c.y)
            expect(not irt::is_port_name_used(
              c.y, c.y.get<irt::port_str>(id).sv(), id));
    };

    "the children are searched by name"_test = [] {
        irt::modeling mod;
        mod.write([](auto&, auto& ids) {
            const auto  src = ids.alloc_generic_component();
            const auto  id  = ids.alloc_generic_component();
            const auto& c   = ids.components[id];
            auto&       gen = ids.generic_components.get(c.id.generic_id);
            expect(fatal(gen.grow_children(3)));

            const auto a = gen.children.get_id(gen.alloc(src));
            const auto b = gen.children.get_id(gen.alloc(src));
            const auto m = gen.children.get_id(
              gen.alloc(irt::dynamics_type::queue));
            gen.children_names[irt::get_index(a)] = "Root";
            gen.children_names[irt::get_index(b)] = "leaf";
            gen.children_names[irt::get_index(m)].clear();

            irt::vector<irt::io_target> targets;
            irt::list_targets(ids, c, "", targets);
            expect(eq(targets.size(), 3u));
            irt::list_targets(ids, c, "roo", targets);
            expect(fatal(eq(targets.size(), 1u)));
            expect(targets[0].child == a);
            irt::list_targets(ids, c, "queue", targets);
            expect(fatal(eq(targets.size(), 1u)));
            expect(targets[0].child == m);

            irt::vector<irt::component_id> children;
            irt::list_child_components(ids, c, children);
            expect(fatal(eq(children.size(), 1u)));
            expect(children[0] == src);
        });
    };

    "the cells and the nodes are connected on both sides"_test = [] {
        irt::modeling mod;
        mod.write([](auto&, auto& ids) {
            const auto cell = ids.alloc_generic_component();
            ids.components[cell].get_or_add_x("x");
            ids.components[cell].get_or_add_y("y1");
            ids.components[cell].get_or_add_y("y2");

            const auto grid = ids.alloc_grid_component();
            ids.grid_components.get(ids.components[grid].id.grid_id)
              .resize(2, 3, cell);

            const auto graph = ids.alloc_graph_component();
            auto*      g     = ids.graph_of(
              ids.graph_components.get(ids.components[graph].id.graph_id));
            expect(fatal(g != nullptr));
            const auto node = g->alloc_node();
            expect(fatal(node.has_value()));
            g->node_components[irt::get_index(*node)] = cell;
            g->node_names[irt::get_index(*node)]      = "n";

            const irt::io_target at_cell{ .row = 1, .col = 2 };
            const irt::io_target at_node{ .node = *node };

            for (const auto side : { io_side::input, io_side::output }) {
                const auto is_in = side == io_side::input;
                const auto p     = add_port(ids.components[grid], side, "p");
                const auto q     = add_port(ids.components[graph], side, "q");

                check_connection(ids, grid, side, p, at_cell,
                                 is_in ? "p -> cell 1,2:x"
                                       : "cell 1,2:y2 -> p");
                check_connection(ids, graph, side, q, at_node,
                                 is_in ? "q -> node n:x" : "node n:y2 -> q");
            }

            expect(not irt::connect(ids, grid, io_side::input,
                                    irt::undefined<irt::port_id>(), at_cell)
                         .has_value());
            expect(not irt::connect(ids, grid, io_side::input,
                                    ids.components[grid].get_x("p"),
                                    irt::io_target{ .row = 2, .col = 0 })
                         .has_value());
        });
    };
}
