// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/archiver.hpp>
#include <irritator/dot-parser.hpp>
#include <irritator/modeling.hpp>

#include <boost/ut.hpp>

#include <string_view>

using namespace std::literals;

namespace {

/// Two registries with the same directory `leaf`: `system`, searched first,
/// and `user`. Each holds a component `cell.irt` and the files `top.irt` and
/// `leaf.dot`.
struct registries {
    struct files {
        irt::registred_path_id reg;
        irt::file_path_id      cell, top, dot;
        irt::component_id      cell_compo;
    };

    irt::modeling mod;
    files         system, user;

    registries() noexcept
    {
        using namespace boost::ut;

        mod.files.write([&](auto& fs) {
            const auto make = [&](const std::string_view name, const int prio) {
                files f;
                f.reg = fs.alloc_registred(name, prio);
                fs.registred_paths.get(f.reg).path = name;
                auto d = fs.alloc_dir(f.reg, "leaf");
                f.cell = fs.alloc_file(d, "cell.irt",
                                       irt::file_type::component_file);
                f.top  = fs.alloc_file(d, "top.irt",
                                       irt::file_type::component_file);
                f.dot  = fs.alloc_file(d, "leaf.dot", irt::file_type::dot_file);
                return f;
            };

            system = make("system", 20);
            user   = make("user", 0);
        });

        mod.ids.write([&](auto& ids) {
            for (auto* f : { &system, &user }) {
                f->cell_compo = ids.alloc_generic_component();
                ids.components[f->cell_compo]
                  .file_status = irt::component_file_status::saved;
                ids.component_file_paths[f->cell_compo].file = f->cell;
            }
        });
    }

    /// A component of the file @c file whose only child is @c child.
    irt::component_id make_top(const irt::file_path_id file,
                               const irt::component_id child) noexcept
    {
        return mod.ids.write([&](auto& ids) {
            const auto id = ids.alloc_generic_component();
            auto&      g  = ids.generic_components.get(
              ids.components[id].id.generic_id);
            g.alloc(child);
            ids.component_file_paths[id].file = file;
            return id;
        });
    }

    irt::vector<char> save(const irt::component_id id) noexcept
    {
        return mod.ids.read([&](const auto& ids, auto) {
            return mod.files.read([&](const auto& fs, auto) {
                auto ret = irt::save_component(fs, ids, id);
                boost::ut::expect(boost::ut::fatal(ret.has_value()));
                return std::move(*ret);
            });
        });
    }

    /// Reads @c json as the component of the file @c file and returns its
    /// only child.
    irt::component_id load_child(const irt::vector<char>& json,
                                 const irt::file_path_id  file) noexcept
    {
        return mod.ids.write([&](auto& ids) {
            return mod.files.read([&](const auto& fs, auto) {
                const auto id                     = ids.alloc_component();
                ids.component_file_paths[id].file = file;

                boost::ut::expect(boost::ut::fatal(
                  irt::load_component(fs, ids, id,
                                      std::span(json.data(), json.size()))
                    .has_value()));

                const auto& g = ids.generic_components.get(
                  ids.components[id].id.generic_id);
                boost::ut::expect(boost::ut::fatal(g.children.size() == 1u));
                return g.children.begin()->id.compo_id;
            });
        });
    }
};

bool contains(const irt::vector<char>& v, const std::string_view s) noexcept
{
    return std::string_view(v.data(), v.size()).find(s) !=
           std::string_view::npos;
}

} // namespace

int main()
{
    using namespace boost::ut;

#if defined(IRRITATOR_ENABLE_DEBUG)
    irt::on_error_callback = irt::debug::breakpoint;
#endif

    "find-file-relative-to-a-registry"_test = [] {
        registries r;

        r.mod.files.read([&](const auto& fs, auto) {
            expect(fs.registry_of(r.user.cell) == r.user.reg);
            expect(fs.find_file("", "leaf", "cell.irt") == r.system.cell);
            expect(fs.find_file("", "leaf", "cell.irt", r.user.reg) ==
                   r.user.cell);
            expect(fs.find_file("system", "leaf", "cell.irt", r.user.reg) ==
                   r.system.cell);
            expect(fs.find_file("user", "leaf", "cell.irt") == r.user.cell);
            expect(fs.find_file("unknown", "leaf", "cell.irt", r.user.reg) ==
                   r.user.cell);
            expect(irt::is_undefined(
              fs.find_file("", "leaf", "none.irt", r.user.reg)));
        });
    };

    "child-of-the-same-registry-is-relative"_test = [] {
        registries r;

        const auto top  = r.make_top(r.user.top, r.user.cell_compo);
        const auto json = r.save(top);
        expect(not contains(json, R"("path")"));

        expect(r.load_child(json, r.user.top) == r.user.cell_compo);
        expect(r.load_child(json, r.system.top) == r.system.cell_compo);
    };

    "child-of-another-registry-is-named"_test = [] {
        registries r;

        const auto top  = r.make_top(r.user.top, r.system.cell_compo);
        const auto json = r.save(top);
        expect(contains(json, R"("path":"system")"));

        expect(r.load_child(json, r.user.top) == r.system.cell_compo);
    };

    "dot-nodes-relative-to-the-dot-file"_test = [] {
        registries r;

        constexpr auto buf = R"(graph G { a [component="leaf:cell.irt"]; })"sv;

        r.mod.files.read([&](const auto& fs, auto) {
            r.mod.ids.read([&](const auto& ids, auto) {
                auto g = irt::parse_dot_buffer(fs, ids, buf, r.user.reg);
                expect(fatal(g.has_value()));
                const auto a = *g->nodes.begin();
                expect(g->node_components[irt::get_index(a)] ==
                       r.user.cell_compo);

                auto same = irt::write_dot_buffer(fs, ids, *g, r.user.reg);
                expect(fatal(same.has_value()));
                expect(contains(*same, R"(component="leaf:cell.irt")"));

                auto other = irt::write_dot_buffer(fs, ids, *g, r.system.reg);
                expect(fatal(other.has_value()));
                expect(contains(*other, R"(component="user:leaf:cell.irt")"));

                auto sys = irt::parse_dot_buffer(fs, ids, buf);
                expect(fatal(sys.has_value()));
                expect(
                  sys->node_components[irt::get_index(*sys->nodes.begin())] ==
                  r.system.cell_compo);
            });
        });
    };
}
