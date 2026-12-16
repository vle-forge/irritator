// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "component-list.hpp"

#include <irritator/modeling.hpp>

#include <boost/ut.hpp>

int main()
{
    using namespace boost::ut;

    "the filter searches every word in the name and the place"_test = [] {
        irt::component_entry e;
        e.name     = "Leaf-Cell";
        e.registry = "user";
        e.dir      = "leaf";
        e.file     = "cell.irt";

        expect(irt::matches(e, ""));
        expect(irt::matches(e, "  "));
        expect(irt::matches(e, "cell"));
        expect(irt::matches(e, "LEAF user"));
        expect(irt::matches(e, "user cell.irt"));
        expect(not irt::matches(e, "cell grid"));
        expect(not irt::matches(e, "system"));
    };

    "the unsaved components are listed, sorted by name"_test = [] {
        irt::modeling mod;
        mod.write([](auto&, auto& ids) {
            for (const auto name : { "zeta", "alpha", "mid" }) {
                const auto id           = ids.alloc_generic_component();
                ids.components[id].name = name;
            }
        });

        irt::component_list list;
        list.update(mod);

        const auto e = list.entries();
        expect(fatal(eq(e.size(), 3u)));
        expect(e[0].name.sv() == "alpha");
        expect(e[1].name.sv() == "mid");
        expect(e[2].name.sv() == "zeta");
        expect(not e[0].is_saved());
        expect(e[0].type == irt::component_type::generic);

        // A new component after a write: the version of the modeling changed.
        mod.write([](auto&, auto& ids) {
            ids.components[ids.alloc_grid_component()].name = "beta";
        });
        list.update(mod);
        expect(fatal(eq(list.entries().size(), 4u)));
        expect(list.entries()[1].name.sv() == "beta");
        expect(list.entries()[1].type == irt::component_type::grid);
    };

    "a component that contains the parent makes a loop"_test = [] {
        irt::modeling     mod;
        irt::component_id inner{}, middle{}, outer{}, other{};

        mod.write([&](auto&, auto& ids) {
            inner = ids.alloc_generic_component();
            other = ids.alloc_generic_component();

            middle   = ids.alloc_generic_component();
            auto& mg = ids.generic_components.get(
              ids.components[middle].id.generic_id);
            expect(fatal(mg.grow_children(1)));
            mg.alloc(inner);

            outer = ids.alloc_grid_component();
            ids.grid_components.get(ids.components[outer].id.grid_id)
              .resize(3, 3, middle);
        });

        irt::component_list list;
        list.update(mod);

        mod.read([&](const auto&, const auto& ids) {
            expect(list.makes_loop(ids, inner, inner));
            expect(list.makes_loop(ids, inner, middle));
            expect(list.makes_loop(ids, inner, outer));
            expect(not list.makes_loop(ids, inner, other));
            expect(not list.makes_loop(ids, outer, inner));
            expect(not list.makes_loop(ids, middle, inner));
            expect(list.makes_loop(ids, middle, outer));
            expect(not list.makes_loop(ids, irt::undefined<irt::component_id>(),
                                       outer));

            const auto& grid = ids.grid_components.get(
              ids.components[outer].id.grid_id);
            expect(irt::find_recursive_use(ids, inner, grid.uses()) == middle);
            expect(irt::is_undefined(
              irt::find_recursive_use(ids, other, grid.uses())));
        });
    };

    "the grid counts the components of its cells"_test = [] {
        const auto a = irt::enum_cast<irt::component_id>(1);
        const auto b = irt::enum_cast<irt::component_id>(2);

        const auto count = [](const irt::grid_component& g, auto id) {
            for (const auto& u : g.uses())
                if (u.id == id)
                    return u.count;
            return 0;
        };

        irt::grid_component g;
        g.resize(3, 4, a);
        expect(fatal(eq(g.uses().size(), 1u)));
        expect(eq(count(g, a), 12));

        g.set_child(g.pos(1, 2), b);
        g.set_child(g.pos(2, 2), b);
        g.set_child(g.pos(2, 2), b);
        expect(eq(count(g, a), 10) and eq(count(g, b), 2));

        g.set_child(g.pos(0, 0), irt::undefined<irt::component_id>());
        expect(eq(count(g, a), 9) and eq(g.uses().size(), 2u));

        g.reshape(2, 4, b);
        expect(eq(count(g, a), 6) and eq(count(g, b), 1));

        g.set_child(g.pos(1, 2), a);
        expect(eq(count(g, b), 0) and eq(g.uses().size(), 1u));

        g.fill(irt::undefined<irt::component_id>());
        expect(g.uses().empty());
    };

    "a graph that uses the parent makes a loop"_test = [] {
        irt::modeling     mod;
        irt::component_id inner{}, graph_id{};

        mod.write([&](auto&, auto& ids) {
            inner    = ids.alloc_generic_component();
            graph_id = ids.alloc_graph_component();

            auto* g = ids.graph_of(
              ids.graph_components.get(ids.components[graph_id].id.graph_id));
            expect(fatal(g != nullptr));

            for (int i = 0; i < 100; ++i) {
                const auto n = g->alloc_node();
                expect(fatal(n.has_value()));
                g->node_components[*n] = i == 50 ? inner
                                                 : irt::undefined<
                                                     irt::component_id>();
            }
            g->update_component_uses();

            expect(fatal(eq(g->component_uses.size(), 1u)));
            expect(eq(g->component_uses[0].count, 1));
        });

        irt::component_list list;
        list.update(mod);

        mod.read([&](const auto&, const auto& ids) {
            expect(list.makes_loop(ids, inner, graph_id));
            expect(not ids.can_add(inner, graph_id));
            expect(ids.can_add(graph_id, inner));
        });
    };

    "the library sorts the entries of each directory"_test = [] {
        irt::modeling    mod;
        irt::dir_path_id first{}, second{};

        mod.write([&](auto& fs, auto& ids) {
            const auto reg = fs.alloc_registred("user", 0);

            const auto add_dir = [&](const char* name) {
                auto& dir  = fs.dir_paths.alloc();
                dir.path   = name;
                dir.parent = reg;
                return fs.dir_paths.get_id(dir);
            };

            const auto add_file = [&](const auto dir, const char* name,
                                      const irt::file_type type) {
                auto& f  = fs.file_paths.alloc();
                f.path   = name;
                f.parent = dir;
                f.type   = type;
                return fs.file_paths.get_id(f);
            };

            first  = add_dir("first");
            second = add_dir("second");

            const auto add_component = [&](const char* name, const auto file) {
                const auto id                     = ids.alloc_component();
                ids.components[id].name           = name;
                ids.component_file_paths[id].file = file;
            };

            constexpr auto irt_file = irt::file_type::component_file;
            add_component("zeta", add_file(first, "a.irt", irt_file));
            add_component("other", add_file(second, "o.irt", irt_file));
            add_component("", add_file(first, "broken.irt", irt_file));
            add_component("new", irt::undefined<irt::file_path_id>());
            add_file(first, "a.pirt", irt::file_type::project_file);
        });

        irt::library_list list;
        list.update(mod);

        const auto in_first = list.in_directory(first);
        expect(fatal(eq(in_first.size(), 3u)));
        expect(in_first[0].label() == "broken.irt");
        expect(in_first[1].label() == "zeta");
        expect(in_first[1].info.registry.sv() == "user");
        expect(in_first[2].kind == irt::file_type::project_file);
        expect(irt::is_undefined(in_first[2].info.id));
        expect(irt::matches(in_first[2].info, "first pirt"));

        expect(eq(list.in_directory(second).size(), 1u));

        const auto unsaved = list.in_directory(
          irt::undefined<irt::dir_path_id>());
        expect(fatal(eq(unsaved.size(), 1u)));
        expect(unsaved[0].label() == "new");
        expect(not unsaved[0].info.is_saved());
    };

    "a copy gets a free name"_test = [] {
        irt::modeling mod;

        mod.write([](auto&, auto& ids) {
            const auto add = [&](const std::string_view name) {
                ids.components[ids.alloc_generic_component()].name = name;
            };

            expect(irt::make_unique_name(ids, "cell").sv() == "cell");
            add("cell");
            expect(irt::make_unique_name(ids, "cell").sv() == "cell-2");
            add("cell-2");
            expect(irt::make_unique_name(ids, "cell").sv() == "cell-3");

            // A long name is cut before the number, between two characters.
            std::string name(irt::name_str::capacity() - 4, 'a');
            name += "\xC3\xA9";
            add(name);
            const auto copy = irt::make_unique_name(ids, name);
            expect(copy.sv().ends_with("a-2"));
            expect(copy.sv() != std::string_view(name));
            add(copy.sv());
            expect(irt::make_unique_name(ids, name).sv().ends_with("a-3"));
        });
    };

    "the cells are grouped by component"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id grid_id{}, a{}, b{};

        mod.write([&](auto&, auto& ids) {
            a                      = ids.alloc_generic_component();
            b                      = ids.alloc_generic_component();
            ids.components[a].name = "a";
            ids.components[b].name = "b";

            grid_id = ids.alloc_grid_component();
            auto& g = ids.grid_components.get(
              ids.components[grid_id].id.grid_id);
            g.resize(2, 3, a);
            g.set_child(g.pos(1, 2), b);
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, grid_id).has_value()));

            irt::vector<irt::cell_entry> cells;
            irt::build_cell_entries(pj, ids, pj.tn_head(), cells);

            expect(fatal(eq(cells.size(), 2u)));
            expect(cells[0].id == a and eq(cells[0].count, 5));
            expect(cells[1].id == b and eq(cells[1].count, 1));
            expect(cells[1].name.sv() == "b");
            expect(pj.tree_nodes.try_to_get(cells[0].tn) != nullptr);

            irt::build_cell_entries(pj, ids,
                                    irt::undefined<irt::tree_node_id>(), cells);
            expect(cells.empty());
        });
    };
}
