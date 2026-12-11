// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "leaf.hpp"

#include <irritator/container.hpp>
#include <irritator/core.hpp>
#include <irritator/dot-parser.hpp>
#include <irritator/file.hpp>
#include <irritator/format.hpp>
#include <irritator/modeling.hpp>

#include <boost/ut.hpp>

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

namespace {

using irt::u32;

/// A small leaf (2 mm²) keeps the tests fast.
irt::leaf::parameters small_leaf() noexcept
{
    irt::leaf::parameters p;
    p.leaf_area_mm2 = 2.f;
    return p;
}

/// The text written by @a write in a temporary file.
template<typename Write>
irt::vector<char> written(Write&& write) noexcept
{
    auto f = irt::file::open_tmp();
    if (not f or not write(*f))
        return {};

    return f->read_entire_file();
}

/// FNV-1a of the bits of the cells and of the edges.
irt::u64 fingerprint(const irt::leaf::leaf_graph& g) noexcept
{
    irt::u64   h   = 14695981039346656037ull;
    const auto mix = [&](const irt::u64 v) noexcept {
        for (int i = 0; i < 8; ++i) {
            h ^= (v >> (8 * i)) & 0xffu;
            h *= 1099511628211ull;
        }
    };
    const auto mix_vec = [&](const irt::leaf::vec3& v) noexcept {
        mix(std::bit_cast<irt::u32>(v.x));
        mix(std::bit_cast<irt::u32>(v.y));
        mix(std::bit_cast<irt::u32>(v.z));
    };

    for (const auto& c : g.cells()) {
        mix_vec(c.pos);
        mix_vec(c.size);
        mix_vec(c.axis);
        mix(std::bit_cast<irt::u32>(c.volume));
        mix(c.group);
        mix(static_cast<irt::u64>(c.type));
        mix(static_cast<irt::u64>(c.shape));
    }
    for (const auto& e : g.edges())
        mix((irt::u64{ e.a } << 32) | e.b);

    return h;
}

/// Replaces the only @a from of the file @a p by @a to.
bool edit_file(const irt::path&       p,
               const std::string_view from,
               const std::string_view to) noexcept
{
    std::string text;
    {
        auto f = irt::file::open(p,
                                 irt::file_mode(irt::file_open_options::read));
        if (not f)
            return false;
        const auto bytes = f->read_entire_file();
        text.assign(bytes.data(), bytes.size());
    }

    const auto pos = text.find(from);
    if (pos == std::string::npos or
        text.find(from, pos + 1) != std::string::npos)
        return false;
    text.replace(pos, from.size(), to);

    auto f = irt::file::open(p, irt::file_mode(irt::file_open_options::write));
    return f.has_value() and
           std::fwrite(text.data(), 1, text.size(), f->to_file()) ==
             text.size() and
           f->close();
}

/// Replaces every @a from of the file @a p by @a to.
bool edit_file_all(const irt::path&       p,
                   const std::string_view from,
                   const std::string_view to) noexcept
{
    std::string text;
    {
        auto f = irt::file::open(p,
                                 irt::file_mode(irt::file_open_options::read));
        if (not f)
            return false;
        const auto bytes = f->read_entire_file();
        text.assign(bytes.data(), bytes.size());
    }

    std::size_t n = 0;
    for (auto pos = text.find(from); pos != std::string::npos;
         pos      = text.find(from, pos + to.size())) {
        text.replace(pos, from.size(), to);
        ++n;
    }

    auto f = irt::file::open(p, irt::file_mode(irt::file_open_options::write));
    return n > 0 and f.has_value() and
           std::fwrite(text.data(), 1, text.size(), f->to_file()) ==
             text.size() and
           f->close();
}

irt::path path_in(const irt::path& dir, const std::string_view name) noexcept
{
    auto ret = dir;
    ret /= name;
    return ret;
}

} // namespace

int main()
{
    using namespace boost::ut;
    namespace leaf = irt::leaf;

    "invalid-parameters"_test = [] {
        leaf::leaf_graph g;
        auto             p = small_leaf();
        p.spongy_layers    = 0;
        expect(not g.generate(p).has_value());

        p                 = small_leaf();
        p.veins[2].radius = 3.f; // thinner than its bundle sheath
        expect(not g.generate(p).has_value());
    };

    "edges-are-sorted-unique-and-valid"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        const auto n     = g.cells().size();
        const auto edges = g.edges();
        expect(not edges.empty());

        bool valid = true;
        for (std::size_t i = 0; i < edges.size(); ++i) {
            valid = valid and edges[i].a < edges[i].b and edges[i].b < n;
            if (i > 0)
                valid = valid and (edges[i - 1].a < edges[i].a or
                                   (edges[i - 1].a == edges[i].a and
                                    edges[i - 1].b < edges[i].b));
        }
        expect(valid);
    };

    "every-cell-type-is-present"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        for (std::size_t t = 0; t < leaf::cell_type_count; ++t)
            expect(g.stats().cells_per_type[t] > 0u)
              << leaf::cell_type_names[t];
    };

    "graph-is-connected"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        const auto       n = g.cells().size();
        irt::vector<u32> start(n + 1u, 0u);
        for (const auto& e : g.edges()) {
            ++start[e.a + 1u];
            ++start[e.b + 1u];
        }
        for (std::size_t i = 1; i <= n; ++i)
            start[i] += start[i - 1u];

        irt::vector<u32> fill(start.begin(), start.end());
        irt::vector<u32> adjacency(start[n], 0u);
        for (const auto& e : g.edges()) {
            adjacency[fill[e.a]++] = e.b;
            adjacency[fill[e.b]++] = e.a;
        }

        irt::vector<char> seen(n, 0);
        irt::vector<u32>  queue(n, irt::reserve_tag);
        queue.push_back(0u);
        seen[0] = 1;
        for (std::size_t h = 0; h < queue.size(); ++h)
            for (auto k = start[queue[h]]; k < start[queue[h] + 1u]; ++k)
                if (not seen[adjacency[k]]) {
                    seen[adjacency[k]] = 1;
                    queue.push_back(adjacency[k]);
                }

        expect(eq(queue.size(), n));
    };

    "stomata-are-never-neighbours"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        const auto cells = g.cells();
        bool       ok    = true;
        for (const auto& e : g.edges())
            ok = ok and not(cells[e.a].type == leaf::cell_type::stomata and
                            cells[e.b].type == leaf::cell_type::stomata);
        expect(ok);
    };

    "vascular-cells-only-touch-bundle-sheath-or-veins"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        const auto cells       = g.cells();
        const auto is_vascular = [](const leaf::cell& c) noexcept {
            return c.type == leaf::cell_type::xylem or
                   c.type == leaf::cell_type::phloem;
        };

        bool ok = true;
        for (const auto& e : g.edges()) {
            const auto& a = cells[e.a];
            const auto& b = cells[e.b];
            if (is_vascular(a) and b.layer != leaf::vascular_layer)
                ok = false;
            if (is_vascular(b) and a.layer != leaf::vascular_layer)
                ok = false;
        }
        expect(ok);
    };

    "same-seed-same-leaf"_test = [] {
        leaf::leaf_graph g1, g2;
        expect(fatal(g1.generate(small_leaf()).has_value()));
        expect(fatal(g2.generate(small_leaf()).has_value()));

        expect(fatal(g1.cells().size() == g2.cells().size()));
        expect(fatal(g1.edges().size() == g2.edges().size()));

        bool same = true;
        for (std::size_t i = 0; i < g1.cells().size(); ++i)
            same = same and g1.cells()[i].pos.x == g2.cells()[i].pos.x and
                   g1.cells()[i].pos.y == g2.cells()[i].pos.y and
                   g1.cells()[i].type == g2.cells()[i].type;
        for (std::size_t i = 0; i < g1.edges().size(); ++i)
            same = same and g1.edges()[i] == g2.edges()[i];
        expect(same);

        auto p = small_leaf();
        p.seed = 7;
        leaf::leaf_graph g3;
        expect(fatal(g3.generate(p).has_value()));
        expect(g3.cells().size() != g1.cells().size() or
               g3.edges().size() != g1.edges().size());
    };

    // The CI builds with gcc, clang and MSVC, on x86-64 and arm64: the same
    // seed must give the same leaf, bit for bit, everywhere.
    "same-seed-same-leaf-on-every-platform"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));
        expect(eq(fingerprint(g), 17800926245670345495ull));
    };

    "generate-again-replaces-the-leaf"_test = [] {
        leaf::leaf_graph g1, g2;
        expect(fatal(g1.generate(small_leaf()).has_value()));

        auto p          = small_leaf();
        p.leaf_area_mm2 = 1.f;
        expect(fatal(g2.generate(p).has_value()));
        expect(fatal(g2.generate(small_leaf()).has_value()));

        expect(eq(g1.cells().size(), g2.cells().size()));
        expect(eq(g1.edges().size(), g2.edges().size()));
        expect(eq(g1.vein_paths().size(), g2.vein_paths().size()));
    };

    "cells-lie-inside-the-blade"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        const auto& b   = g.leaf_blade();
        const float top = g.stats().thickness;
        bool        ok  = true;
        for (const auto& c : g.cells())
            ok = ok and std::abs(c.pos.x) <= b.half_width(c.pos.y) + 60.f and
                 c.pos.z >= 0.f and c.pos.z <= top;
        expect(ok);
    };

    "vein-length-density-is-reached"_test = [] {
        leaf::parameters p;
        p.leaf_area_mm2 = 10.f;
        leaf::leaf_graph g;
        expect(fatal(g.generate(p).has_value()));

        const auto& s = g.stats();
        expect(s.vein_length_mm / s.blade_area_mm2 >=
               0.95f * p.vein_length_density);
    };

    "dot-output"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        leaf::output_options opt;
        opt.class_prefix = "leaf:cells:";
        const auto text  = written(
          [&](irt::file& f) { return leaf::write_dot(g, f, opt).has_value(); });

        const std::string_view sv(text.data(), text.size());
        expect(sv.starts_with("strict graph leaf {\n"));
        expect(sv.ends_with("}\n"));
        expect(sv.find("class=\"leaf:cells:stomata.irt\"") !=
               std::string_view::npos);

        std::size_t lines = 0;
        for (const char c : sv)
            lines += c == '\n';
        expect(eq(lines, g.cells().size() + g.edges().size() + 2u));
    };

    "csv-output"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        const auto text = written(
          [&](irt::file& f) { return leaf::write_csv(g, f, {}).has_value(); });

        const std::string_view sv(text.data(), text.size());
        expect(sv.starts_with("id,type,x,y,z,"));

        std::size_t lines = 0;
        for (const char c : sv)
            lines += c == '\n';
        expect(eq(lines, g.cells().size() + 1u));
    };

    "dot-parser-reads-the-leaf"_test = [] {
        leaf::leaf_graph g;
        expect(fatal(g.generate(small_leaf()).has_value()));

        leaf::output_options opt;
        opt.class_prefix = "temp:leafcells:";
        opt.geometry     = false;
        const auto text  = written(
          [&](irt::file& f) { return leaf::write_dot(g, f, opt).has_value(); });
        expect(fatal(not text.empty()));

        irt::modeling                                        mod;
        std::array<irt::component_id, leaf::cell_type_count> compos{};
        mod.files.write([&](auto& fs) {
            const auto reg = fs.alloc_registred("temp", 0);
            const auto dir = fs.alloc_dir(reg, "leafcells");

            mod.ids.write([&](auto& ids) {
                for (std::size_t i = 0; i < compos.size(); ++i) {
                    irt::small_string<32> file(leaf::cell_type_names[i]);
                    file.append(".irt");
                    const auto file_id = fs.alloc_file(
                      dir, file.sv(), irt::file_type::component_file);
                    compos[i] = ids.alloc_generic_component();
                    ids.component_file_paths[compos[i]].file = file_id;
                }
            });
        });

        const auto graph = mod.files.read([&](const auto& fs, auto) {
            return mod.ids.read([&](const auto& ids, auto) {
                return irt::parse_dot_buffer(
                  fs, ids, std::string_view(text.data(), text.size()));
            });
        });
        expect(fatal(graph.has_value()));

        expect(
          eq(static_cast<std::size_t>(graph->nodes.size()), g.cells().size()));
        expect(
          eq(static_cast<std::size_t>(graph->edges.size()), g.edges().size()));

        std::array<std::size_t, leaf::cell_type_count> per_type{};
        for (const auto id : graph->nodes) {
            const auto compo = graph->node_components[irt::get_index(id)];
            for (std::size_t i = 0; i < compos.size(); ++i)
                per_type[i] += compo == compos[i];
        }

        for (std::size_t i = 0; i < compos.size(); ++i)
            expect(eq(static_cast<irt::u64>(per_type[i]),
                      g.stats().cells_per_type[i]))
              << leaf::cell_type_names[i];
    };

    "cell-automaton"_test = [] {
        struct input {
            int       port;
            irt::real value;
            irt::real date;
        };

        // The values received on the three outputs of the automaton.
        const auto run = [](const std::initializer_list<input> inputs,
                            const irt::real                    horizon) {
            irt::simulation sim(irt::simulation_reserve_definition(),
                                irt::external_source_reserve_definition{});
            auto&           machine = sim.hsms.alloc();
            leaf::fill_cell_automaton(machine);

            auto& w = sim.alloc<irt::hsm_wrapper>();
            sim.parameters[sim.get_id(w)]
              .set_hsm_wrapper(ordinal(sim.hsms.get_id(machine)))
              .set_hsm_wrapper(0, 0, 0.0, 0.0, irt::time_domain::infinity);

            for (const auto& in : inputs) {
                auto& c = sim.alloc<irt::constant>();
                sim.parameters[sim.get_id(c)].set_constant(in.value, in.date);
                expect(!!sim.connect_dynamics(c, 0, w, in.port));
            }

            std::array<irt::counter*, 3> outputs{};
            for (int p = 0; p < 3; ++p) {
                outputs[p] = &sim.alloc<irt::counter>();
                expect(!!sim.connect_dynamics(w, p, *outputs[p], 0));
            }

            sim.limits.set_bound(irt::time_domain::zero,
                                 irt::time_domain::from_real(horizon));
            expect(fatal(sim.srcs.prepare().has_value()));
            expect(fatal(sim.initialize().has_value()));
            auto st = irt::status{ irt::success() };
            do {
                st = sim.run();
            } while (st and not sim.current_time_expired());
            expect(fatal(st.has_value()));

            std::array<std::pair<irt::i64, irt::real>, 3> received{};
            for (int p = 0; p < 3; ++p)
                received[p] = { outputs[p]->event_number,
                                outputs[p]->last_value };
            return received;
        };

        // The alert emits at half level then stops after 10.
        auto r = run({ { 0, 1.0, 1.0 } }, 5.0);
        expect(eq(r[0].first, 1) and eq(r[0].second, 0.5));
        r = run({ { 0, 1.0, 1.0 } }, 15.0);
        expect(eq(r[0].first, 2) and eq(r[0].second, 0.0));

        // An ended alert needs a new up crossing: a down then an up crossing
        // alert the cell again, a damage message alone does not.
        r = run({ { 0, 1.0, 1.0 }, { 1, -1.0, 12.0 } }, 15.0);
        expect(eq(r[0].first, 2) and eq(r[0].second, 0.0));
        r = run({ { 0, 1.0, 1.0 }, { 0, -1.0, 12.0 }, { 0, 1.0, 13.0 } }, 15.0);
        expect(eq(r[0].first, 3) and eq(r[0].second, 0.5));

        // The defense emits at full level until the damage goes down.
        r = run({ { 1, 1.0, 1.0 } }, 5.0);
        expect(eq(r[0].first, 1) and eq(r[0].second, 1.0));
        r = run({ { 1, 1.0, 1.0 }, { 1, -1.0, 3.0 } }, 5.0);
        expect(eq(r[0].first, 2) and eq(r[0].second, 0.0));

        // The death sends the necrosis, stops the emission and the damage.
        r = run({ { 2, 1.0, 1.0 } }, 5.0);
        expect(eq(r[1].first, 1) and eq(r[1].second, 1.0));
        expect(eq(r[0].second, 0.0));
        expect(eq(r[2].first, 2) and eq(r[2].second, 0.0));
    };

    // The same directory `leaf` in two registries: the project of the user
    // leaf is built from the files of the user registry, not from the ones of
    // the system registry searched first.
    "leaf-in-two-registries"_test = [] {
        const auto sys_dir  = irt::temp_directory{ "leaf-system" };
        const auto user_dir = irt::temp_directory{ "leaf-user" };
        expect(fatal(sys_dir.success() and user_dir.success()));
        expect(fatal(leaf::generate(sys_dir.sv()).has_value()));
        expect(fatal(leaf::generate(user_dir.sv(), small_leaf()).has_value()));

        irt::modeling mod;
        const auto [sys, user] = mod.files.write([&](auto& fs) {
            const auto s                   = fs.alloc_registred("system", 20);
            const auto u                   = fs.alloc_registred("user", 0);
            fs.registred_paths.get(s).path = sys_dir.c_str();
            fs.registred_paths.get(u).path = user_dir.c_str();
            return std::pair{ s, u };
        });
        expect(fatal(mod.fill_components().has_value()));

        const auto cells = [&](const irt::registred_path_id reg) {
            auto pj = mod.ids.read([&](const auto& ids, auto) {
                return mod.files.read([&](const auto& fs, auto) {
                    auto file = irt::undefined<irt::file_path_id>();
                    for (const auto& f : fs.file_paths)
                        if (f.path.sv() == "leaf.pirt" and
                            fs.registry_of(fs.file_paths.get_id(f)) == reg)
                            file = fs.file_paths.get_id(f);

                    return irt::project::load(fs, ids, file);
                });
            });
            expect(fatal(pj.has_value()));

            std::size_t n = 0;
            for (const auto& mdl : pj->sim.models)
                n += mdl.type == irt::dynamics_type::hsm_wrapper;
            return n;
        };

        const auto sys_cells  = cells(sys);
        const auto user_cells = cells(user);
        expect(gt(sys_cells, 0u));
        expect(gt(user_cells, sys_cells));
    };

    // The leaf publishes the dead cells and the sum of s with two packs by
    // port name; a generic component above the leaf counts the deaths and
    // quantizes the sum.
    "aggregates-of-the-leaf"_test = [] {
        const auto temp = irt::temp_directory{ "leaf-aggregates" };
        expect(fatal(temp.success()));
        expect(fatal(leaf::generate(temp.sv()).has_value()));

        const auto dir = path_in(temp.get(), "leaf");
        expect(fatal(edit_file(
          path_in(dir, "leaf.irt"), R"("type":"graph")",
          R"("y":[{"name":"dead","type":"classic","x":0.0,"y":0.0},)"
          R"({"name":"total","type":"sum","x":0.0,"y":0.0}],"type":"graph")")));
        expect(fatal(edit_file(
          path_in(dir, "leaf.irt"), R"("connections":[])",
          R"("connections":[)"
          R"({"type":"output-pack","port":"dead","child-port":"n"},)"
          R"({"type":"output-pack","port":"total","child-port":"m"}])")));

        constexpr std::string_view top = R"({"name":"top",
"colors":[1.0,1.0,1.0,1.0],"type":"simple","children":[
{"id":0,"x":0.0,"y":0.0,"name":"leaf","configurable":false,
 "observable":false,"type":"component","component-type":"graph",
 "path":"system","directory":"leaf","file":"leaf.irt"},
{"id":1,"x":0.0,"y":0.0,"name":"deaths","configurable":false,
 "observable":true,"type":"counter","dynamics":{}},
{"id":2,"x":0.0,"y":0.0,"name":"total","configurable":false,
 "observable":true,"type":"qss3_quantizer","dynamics":{"step":1.0}},
{"id":3,"x":0.0,"y":0.0,"name":"levels","configurable":false,
 "observable":true,"type":"counter","dynamics":{}}],
"connections":[
{"type":"internal","source":0,"port-source":"dead","destination":1,
 "port-destination":0},
{"type":"internal","source":0,"port-source":"total","destination":2,
 "port-destination":0},
{"type":"internal","source":2,"port-source":0,"destination":3,
 "port-destination":0}]})";
        {
            auto f = irt::file::open(
              path_in(dir, "top.irt"),
              irt::file_mode(irt::file_open_options::write));
            expect(fatal(f.has_value()));
            expect(fatal(std::fwrite(top.data(), 1, top.size(), f->to_file()) ==
                         top.size()));
            expect(fatal(f->close()));
        }

        // The project starts from top: the cells are under its child "leaf".
        const auto pirt = path_in(dir, "leaf.pirt");
        expect(fatal(edit_file(pirt, R"("component-type": "graph")",
                               R"("component-type": "simple")")));
        expect(fatal(edit_file(pirt, R"("component-file": "leaf.irt")",
                               R"("component-file": "top.irt")")));
        expect(
          fatal(edit_file_all(pirt, R"(["root", )", R"(["root", "leaf", )")));

        irt::modeling mod;
        mod.files.write([&](auto& fs) {
            const auto reg                   = fs.alloc_registred("system", 0);
            fs.registred_paths.get(reg).path = temp.c_str();
        });
        expect(fatal(mod.fill_components().has_value()));

        auto pj = std::make_unique<irt::project>();
        mod.ids.read([&](const auto& ids, auto) {
            mod.files.read([&](const auto& fs, auto) {
                for (const auto& f : fs.file_paths)
                    if (f.path.sv() == "leaf.pirt")
                        pj->project_file = fs.file_paths.get_id(f);
                expect(fatal(pj->load(fs, ids).has_value()));
            });
        });

        // A graph observer of the s of the cells of one type: the
        // continuous values set the range of its colors.
        irt::unique_id_path leaf_path;
        leaf_path.emplace_back("leaf");
        irt::unique_id_path leaf_tn_path;
        leaf_tn_path.emplace_back("root");
        leaf_tn_path.emplace_back("leaf");
        const auto leaf_tn = pj->get_tn_id(leaf_tn_path);
        expect(fatal(irt::is_defined(leaf_tn)));
        expect(fatal(leaf_tn != pj->tn_head()));

        auto observed = std::optional<
          std::pair<irt::tree_node_id, irt::model_id>>{};
        for (int k = 0; k < 16 and not observed; ++k) {
            irt::unique_id_path path = leaf_path;
            path.emplace_back(fmt::format("{}", k));
            path.emplace_back("s");
            if (const auto mdl = pj->get_model_path(path))
                observed = *mdl;
        }
        expect(fatal(observed.has_value()));

        expect(fatal(pj->graph_observers.can_alloc(1) or
                     pj->graph_observers.grow<3, 2>(8)));
        auto& graph_obs     = pj->alloc_graph_observer();
        graph_obs.parent_id = leaf_tn;
        graph_obs.tn_id     = observed->first;
        graph_obs.mdl_id    = observed->second;
        graph_obs.compo_id  = pj->tree_nodes.try_to_get(observed->first)->id;
        pj->tree_nodes.try_to_get(leaf_tn)->graph_observer_ids.emplace_back(
          pj->graph_observers.get_id(graph_obs));

        pj->sim.limits.set_bound(irt::time_domain::zero,
                                 irt::time_domain::from_real(6.0));
        expect(fatal(pj->simulation_init(mod).has_value()));

        auto run = irt::status{ irt::success() };
        do {
            run = pj->sim.run();
        } while (run and not pj->sim.current_time_expired());
        expect(fatal(run.has_value()));

        int dead = 0;
        for (const auto& mdl : pj->sim.models) {
            if (mdl.type != irt::dynamics_type::hsm_wrapper)
                continue;
            const auto& w = irt::get_dyn<irt::hsm_wrapper>(mdl);
            dead += pj->sim.hsms.get(w.id)
                      .states[w.exec.current_state]
                      .is_terminal();
        }

        {
            graph_obs.update(*pj);

            auto min = std::numeric_limits<irt::real>::infinity();
            auto max = -std::numeric_limits<irt::real>::infinity();
            for (const auto id : graph_obs.observers)
                if (const auto* o = pj->sim.observers.try_to_get(id)) {
                    min = std::min(min, o->last_value());
                    max = std::max(max, o->last_value());
                }

            const auto [lo, hi] = graph_obs.color_range();
            expect(eq(lo, min) and eq(hi, max)) << lo << min << hi << max;
            expect(lt(lo, hi));

            graph_obs.auto_scale            = false;
            graph_obs.scale_min             = 0.f;
            graph_obs.scale_max             = 15.f;
            const auto [fixed_lo, fixed_hi] = graph_obs.color_range();
            expect(eq(fixed_lo, 0.0) and eq(fixed_hi, 15.0));
        }

        // The project keeps the scale of its graph observer.
        graph_obs.color_map = 2;
        mod.ids.read([&](const auto& ids, auto) {
            mod.files.read([&](const auto& fs, auto) {
                expect(fatal(pj->save(fs, ids).has_value()));

                irt::project copy;
                copy.project_file = pj->project_file;
                expect(fatal(copy.load(fs, ids).has_value()));
                expect(fatal(eq(copy.graph_observers.size(), 1u)));

                for (const auto& g : copy.graph_observers) {
                    expect(not g.auto_scale);
                    expect(eq(g.scale_min, 0.f) and eq(g.scale_max, 15.f));
                    expect(eq(g.color_map, 2));
                }
            });
        });

        const auto model_of = [&](const char* name) -> const irt::model& {
            irt::unique_id_path path;
            path.emplace_back(name);
            const auto mdl = pj->get_model_path(path);
            expect(fatal(mdl.has_value()));
            return pj->sim.models.get(mdl->second);
        };

        const auto& deaths = irt::get_dyn<irt::counter>(model_of("deaths"));
        const auto& total  = irt::get_dyn<irt::qss3_quantizer>(
          model_of("total"));
        const auto& levels = irt::get_dyn<irt::counter>(model_of("levels"));

        // Every child with a port "n": the dying cells and the attack node,
        // which sends the infection once.
        expect(dead > 1);
        expect(eq(deaths.event_number, dead + 1));

        const auto t   = pj->sim.current_time();
        double     sum = 0.0;
        for (int k = 0, missing = 0; missing < 16; ++k) {
            irt::unique_id_path path;
            path.emplace_back("leaf");
            path.emplace_back(fmt::format("{}", k));
            path.emplace_back("s");
            const auto mdl = pj->get_model_path(path);
            if (not mdl) {
                ++missing;
                continue;
            }
            const auto& m = pj->sim.models.get(mdl->second);
            sum += irt::get_dyn<irt::qss3_integrator>(m)
                     .observation(t, t - m.tl)
                     .value;
        }

        // The level is within a quantum of the sum of s, plus the QSS error of
        // the cells.
        expect(sum > 10.0);
        expect(std::abs(total.level - sum) < 1.5) << total.level << sum;
        expect(levels.event_number >= static_cast<irt::i64>(sum));
    };

    "components-of-the-graphical-interface"_test = [] {
        const auto temp = irt::temp_directory{ "leaf-generate" };
        expect(fatal(temp.success()));
        expect(fatal(leaf::generate(temp.sv()).has_value()));

        // The cells keep the parameters of their components: the project
        // file writes none of them.
        {
            auto f = irt::file::open(
              path_in(path_in(temp.get(), "leaf"), "leaf.pirt"),
              irt::file_mode(irt::file_open_options::read));
            expect(fatal(f.has_value()));
            const auto bytes = f->read_entire_file();
            const auto text  = std::string_view(bytes.data(), bytes.size());
            const auto first = text.find(R"("parameters")");
            const auto last  = text.find(R"("observations")");
            expect(fatal(first < last and last != std::string_view::npos));
            const auto  params = text.substr(first, last - first);
            std::size_t count  = 0;
            for (auto p = params.find(R"("access")"); p != params.npos;
                 p      = params.find(R"("access")", p + 1))
                ++count;
            expect(eq(count, 0u)) << params;
        }

        irt::modeling mod;
        mod.files.write([&](auto& fs) {
            const auto reg                   = fs.alloc_registred("system", 0);
            fs.registred_paths.get(reg).path = temp.c_str();
        });
        expect(fatal(mod.fill_components().has_value()));

        auto pj = mod.ids.read([&](const auto& ids, auto) {
            return mod.files.read([&](const auto& fs, auto) {
                std::size_t components = 0;
                for (const auto id : ids) {
                    expect(irt::is_loaded(ids.components[id].file_status))
                      << ids.components[id].name.sv();
                    ++components;
                }
                expect(eq(components, leaf::cell_type_count + 3u));

                auto file = irt::undefined<irt::file_path_id>();
                for (const auto& f : fs.file_paths)
                    if (f.path.sv() == "leaf.pirt")
                        file = fs.file_paths.get_id(f);

                return irt::project::load(fs, ids, file);
            });
        });
        expect(fatal(pj.has_value()));
        expect(eq(pj->variable_observers.size(), 2u));
        // The attacked stomata dies before t = 3: a short simulation keeps the
        // test fast.
        pj->sim.limits.set_bound(irt::time_domain::zero,
                                 irt::time_domain::from_real(5.0));
        expect(fatal(pj->simulation_init(mod).has_value()));
        expect(pj->sim.observers.size() > 1u);

        auto run = irt::status{ irt::success() };
        do {
            run = pj->sim.run();
        } while (run and not pj->sim.current_time_expired());
        expect(fatal(run.has_value()));

        // At t = 5, only the attacked stomata is dead: the necrosis spreads
        // later.
        int dead = 0;
        for (const auto& mdl : pj->sim.models) {
            if (mdl.type != irt::dynamics_type::hsm_wrapper)
                continue;

            const auto& w = irt::get_dyn<irt::hsm_wrapper>(mdl);
            const auto& m = pj->sim.hsms.get(w.id);
            dead += m.states[w.exec.current_state].is_terminal();
        }
        expect(eq(dead, 1));

        const auto variable = [&](const irt::name_str&   cell,
                                  const std::string_view name) {
            irt::unique_id_path path;
            path.emplace_back(cell.sv());
            path.emplace_back(name);
            const auto mdl = pj->get_model_path(path);
            return mdl ? irt::get_dyn<irt::qss3_integrator>(
                           pj->sim.models.get(mdl->second))
                           .X
                       : -1.0;
        };

        const auto cells = mod.ids.read([&](const auto& ids, auto) {
            irt::vector<irt::name_str> names;
            for (const auto& g : ids.graph_components) {
                const auto& gr = g.g;
                for (const auto e : gr.edges) {
                    const auto& ends = gr.edges_nodes[e];
                    if (gr.node_names[ends[0].first] == "attack")
                        names.emplace_back(
                          g.make_unique_name_id(ends[1].first));
                    else if (gr.node_names[ends[1].first] == "attack")
                        names.emplace_back(
                          g.make_unique_name_id(ends[0].first));
                }
            }
            return names;
        });
        expect(fatal(eq(cells.size(), 1u)));
        // The QSS integrator stops within a quantum of the death threshold.
        expect(variable(cells[0], "d") >= 0.99);
        expect(variable(cells[0], "s") > 1.0);
    };
}
