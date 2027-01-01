// Copyright (c) 2023 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/archiver.hpp>
#include <irritator/binary.hpp>
#include <irritator/core.hpp>
#include <irritator/dot-parser.hpp>
#include <irritator/error.hpp>
#include <irritator/format.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>
#include <irritator/simulation-player.hpp>
#include <irritator/thread.hpp>

#include "utils.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <optional>
#include <string>
#include <thread>

#include <boost/ut.hpp>

using namespace std::literals;

static irt::vector<char> json_save_component(irt::modeling&          mod,
                                             const irt::component_id id)
{
    irt::vector<char> out;

    mod.read([&](const auto& files, const auto& ids) {
        auto ret = irt::save_component(
          files, ids, id, irt::json_pretty_print::indent_2_one_line_array);
        boost::ut::expect(ret.has_value());
        if (ret.has_value())
            out = std::move(*ret);
    });

    return out;
}

/// The component read gets the file @c file: its references without registry
/// are searched in the registry of this file.
static irt::expected<irt::component_id> json_load_component(
  irt::modeling&          mod,
  const std::string_view  json,
  const irt::file_path_id file = irt::undefined<irt::file_path_id>())
{
    // The write holds the read of the files: one lock protects both.
    return mod.write(
      [&](const auto& files, auto& ids) -> irt::expected<irt::component_id> {
          const auto id                     = ids.alloc_generic_component();
          ids.component_file_paths[id].file = file;
          if (auto ret = irt::load_component(files, ids, id, json);
              ret.has_error())
              return ret.error();

          return id;
      });
}

static bool same_buffers(const irt::vector<char>& a, const irt::vector<char>& b)
{
    return std::ranges::equal(a, b);
}

irt::expected<irt::graph> irt_parse_dot_buffer(irt::modeling&   mod,
                                               std::string_view str)
{
    return mod.read(
      [&](const auto& files, const auto& ids) -> irt::expected<irt::graph> {
          return irt::parse_dot_buffer(files, ids, str);
      });
}

irt::expected<irt::vector<char>> irt_write_dot_buffer(const irt::modeling& mod,
                                                      const irt::graph& graph)
{
    return mod.read([&](const auto& files,
                        const auto& ids) -> irt::expected<irt::vector<char>> {
        return irt::write_dot_buffer(files, ids, graph);
    });
}

/// The graph of the graph component @a g.
static irt::graph& graph_of(irt::component_access&      ids,
                            const irt::graph_component& g) noexcept
{
    auto* graph = ids.graph_of(g);
    boost::ut::expect(boost::ut::fatal(graph != nullptr));
    return *graph;
}

/// A ring of @a n vertices and a chord from each even vertex to the fifth
/// next one: a fixed graph with several degrees.
static void make_test_graph(irt::graph&             g,
                            const irt::component_id compo,
                            const int               n) noexcept
{
    boost::ut::expect(boost::ut::fatal(g.reserve(n, 2 * n).has_value()));

    irt::vector<irt::graph_node_id> v(n, irt::reserve_tag);
    for (int i = 0; i < n; ++i) {
        const auto id = g.alloc_node();
        boost::ut::expect(boost::ut::fatal(id.has_value()));
        g.node_components[*id] = compo;
        g.node_names[*id] = g.buffer.append(irt::format_n<16>("{}", i).sv());
        v.emplace_back(*id);
    }

    for (int i = 0; i < n; ++i) {
        boost::ut::expect(g.alloc_edge(v[i], v[(i + 1) % n]).has_value());
        if (i % 2 == 0)
            boost::ut::expect(g.alloc_edge(v[i], v[(i + 5) % n]).has_value());
    }
}

/// The grid connections as sorted "row,col:out->row,col:in" strings. Every
/// cell is a component with all the ports of all the port names.
struct grid_links {
    irt::status              status;
    std::vector<std::string> links;

    bool has(const std::string_view link) const
    {
        return std::ranges::find(links, link) != links.end();
    }
};

static grid_links make_grid_links(const int                       rows,
                                  const int                       cols,
                                  const irt::grid_component::wrap wrapping,
                                  const irt::grid_component::port_names   out,
                                  const irt::grid_component::port_names   in,
                                  const irt::grid_component::neighborhood n)
{
    static constexpr std::string_view names[] = { "in", "out", "N",  "S",  "W",
                                                  "E",  "NW",  "NE", "SW", "SE",
                                                  "45", "65",  "54", "56", "44",
                                                  "46", "64",  "66" };

    irt::modeling mod;
    grid_links    ret;

    const auto grid_id = mod.write([&](auto&, auto& ids) {
        const auto cell_id = ids.alloc_generic_component();
        for (const auto name : names) {
            ids.components[cell_id].get_or_add_x(name);
            ids.components[cell_id].get_or_add_y(name);
        }

        const auto id = ids.alloc_grid_component();
        auto&      g  = ids.grid_components.get(ids.components[id].id.grid_id);
        g.resize(rows, cols, cell_id);
        g.wrapping  = wrapping;
        g.out_ports = out;
        g.in_ports  = in;
        g.neighbors = n;
        return id;
    });

    mod.read([&](const auto&, const auto& ids) {
        irt::data_array<irt::grid_component::child, irt::child_id> cache;
        irt::data_array<irt::connection, irt::connection_id>       cons;
        irt::vector<irt::name_str>                                 cache_names;

        const auto& g = ids.grid_components.get(
          ids.components[grid_id].id.grid_id);
        ret.status = g.build_cache(ids, cache, cons, cache_names);

        for (const auto& con : cons) {
            const auto& src      = cache.get(con.src);
            const auto& dst      = cache.get(con.dst);
            const auto  out_name = ids.components[src.compo_id]
                                    .y.template get<irt::port_str>(
                                      con.index_src.compo);
            const auto in_name = ids.components[dst.compo_id]
                                   .x.template get<irt::port_str>(
                                     con.index_dst.compo);

            ret.links.emplace_back(fmt::format("{},{}:{}->{},{}:{}", src.row,
                                               src.col, out_name.sv(), dst.row,
                                               dst.col, in_name.sv()));
        }
    });

    std::ranges::sort(ret.links);
    return ret;
}

static auto get_connection_number(const irt::simulation& sim) noexcept
{
    const auto block_node_number = std::accumulate(
      sim.nodes.begin(), sim.nodes.end(), std::size_t(0u),
      [](std::size_t acc, const irt::block_node& elem) {
          return acc + elem.nodes.size();
      });

    const auto output_port_number = std::accumulate(
      sim.output_ports.begin(), sim.output_ports.end(), std::size_t(0u),
      [](std::size_t acc, const irt::output_port& port) {
          return acc + port.connections.size();
      });

    return block_node_number + output_port_number;
}

static auto get_input_connection_number(const irt::simulation& sim,
                                        const irt::model_id    id,
                                        const int              port) noexcept
{
    std::size_t sum = 0;

    for (const auto& block : sim.nodes) {
        sum += std::ranges::count_if(block.nodes, [&](const irt::node& elem) {
            return id == elem.model and port == elem.port_index;
        });
    }

    for (const auto& y : sim.output_ports) {
        sum += std::ranges::count_if(y.connections, [&](const irt::node& elem) {
            return id == elem.model and port == elem.port_index;
        });
    }

    return sum;
}

// static auto display_connection(
//   const irt::data_array<irt::block_node, irt::block_node_id>& data) noexcept
// {
//     fmt::print("{0:-^{1}}\n", "", 70);
//     for (const auto& elem : data) {
//         fmt::print("block ({})\n", elem.nodes.size());
//         for (const auto subelem : elem.nodes) {
//             fmt::print("  mdl: {} to port {}\n",
//                        irt::get_index(subelem.model),
//                        subelem.port_index);
//         }
//     }
//     fmt::print("{0:-^{1}}\n", "", 70);
// }

// template<typename T>
// static auto write_dot_graph(const irt::simulation& sim, T suffix) noexcept
// {
//     if (std::ofstream ofs(fmt::format("file-{}", suffix)); ofs.is_open()) {
//         irt::write_dot_graph_simulation(ofs, sim);
//         ofs.close();
//     }
// }

static void simulation_component_tester(
  const std::span<const irt::real> c1,
  const std::span<const irt::real> c2,
  const std::span<const irt::real> result) noexcept
{
    using namespace boost::ut;

    const auto temp_path = irt::temp_directory{ "sim-compo-tester"sv };

    irt::modeling mod;

    irt::registred_path_id reg_id{ 0 };
    irt::dir_path_id       dir_id{ 0 };
    irt::file_path_id      gen_component_file_id{ 0 };
    irt::file_path_id      project_file_id{ 0 };

    mod.write([&](auto& fs, auto&) {
        reg_id                              = fs.alloc_registred("temp", 0);
        fs.registred_paths.get(reg_id).path = temp_path.sv();

        dir_id                          = fs.alloc_dir(reg_id);
        fs.dir_paths.get(dir_id).parent = reg_id;
        fs.dir_paths.get(dir_id).path   = "test-sim-compo";

        fs.create_directories(reg_id);
        fs.create_directories(dir_id);

        expect(fatal(fs.file_paths.can_alloc(3)));

        gen_component_file_id = fs.alloc_file(dir_id, "gen-compo.irt",
                                              irt::file_type::component_file);
        project_file_id       = fs.alloc_file(dir_id, "project.pirt",
                                              irt::file_type::project_file);
    });

    const auto gen_compo = mod.write([&](auto& fs, auto& ids) {
        auto  compo_id = ids.alloc_generic_component();
        auto& compo    = ids.components[compo_id];
        auto& gen      = ids.generic_components.get(compo.id.generic_id);

        auto& cst_a = gen.alloc(irt::dynamics_type::constant);
        auto& cst_b = gen.alloc(irt::dynamics_type::constant);
        auto& adder = gen.alloc(irt::dynamics_type::qss1_sum_2);

        cst_a.flags = irt::child_flags::configurable;
        cst_b.flags = irt::child_flags::configurable;
        adder.flags = irt::child_flags::observable;

        const auto cst_a_id = gen.children.get_id(cst_a);
        const auto cst_b_id = gen.children.get_id(cst_b);
        const auto adder_id = gen.children.get_id(adder);

        gen.children_names[cst_a_id] = "a";
        gen.children_names[cst_b_id] = "b";
        gen.children_names[adder_id] = "+";

        gen.children_parameters[cst_a_id].set_constant(-1.0, 0.5);
        gen.children_parameters[cst_b_id].set_constant(-1.0, 1.0);

        expect(fatal(gen
                       .connect(cst_a, irt::connection::port{ .model = 0 },
                                adder, irt::connection::port{ .model = 0 })
                       .has_value()));

        expect(fatal(gen
                       .connect(cst_b, irt::connection::port{ .model = 0 },
                                adder, irt::connection::port{ .model = 1 })
                       .has_value()));

        ids.component_file_paths[compo_id].file = gen_component_file_id;

        {
            expect(mod.save(ids, fs, compo_id).has_value());
        }

        return compo_id;
    });

    mod.write([&](auto& fs, auto& ids) {
        irt::project pj;
        pj.project_file = project_file_id;
        pj.sim.limits.set_bound(0_t, 2_t);

        expect(pj.set(ids, fs, gen_compo).has_value());
        expect(pj.save(fs, ids).has_value());
    });

    expect(fatal(mod.fill_components().has_value()));

    irt::file_path_id simulation_component_file_id = mod.write(
      [&](auto& fs, auto&) {
          return fs.alloc_file(dir_id, "sim-compo.irt",
                               irt::file_type::component_file);
      });

    const auto sim_compo = mod.write([&](auto& fs, auto& ids) {
        auto  compo_id = ids.alloc_sim_component();
        auto& compo    = ids.components[compo_id];
        auto& sim      = ids.sim_components.get(compo.id.sim_id);

        // Twice, as the editor does when the project file is selected
        // again: the cleared selections get new keys.
        for (auto i = 0; i < 2; ++i) {
            {
                auto exp_pj = irt::project::load(fs, ids, project_file_id);
                expect(fatal(exp_pj.has_value()));
                expect(fatal(sim.assign(std::move(*exp_pj)).has_value()));
            }
        }

        expect(fatal(eq(sim.factors.size(), 2u)));
        expect(fatal(ge(sim.selections.size(), 1u)));

        auto a = irt::factor_id{ 0 };
        auto b = irt::factor_id{ 0 };

        const auto& names = sim.factors.template get<irt::name_str>();
        for (const auto factor_id : sim.factors) {
            if (names[factor_id] == "a") {
                a = factor_id;
            }

            if (names[factor_id] == "b") {
                b = factor_id;
            }
        }

        sim.factors.template get<irt::factor_type>(a) = irt::factor_type::fixed;
        sim.factors.template get<irt::fixed_factor>(a).values.assign(c1.begin(),
                                                                     c1.end());

        sim.factors.template get<irt::factor_type>(b) = irt::factor_type::fixed;
        sim.factors.template get<irt::fixed_factor>(b).values.assign(c2.begin(),
                                                                     c2.end());

        const auto plus = [&]() {
            for (const auto sel_id : sim.selections)
                if (sim.selections.template get<irt::name_str>(sel_id) ==
                    "default")
                    return sel_id;

            return *sim.selections.begin();
        }();

        sim.selections.template get<irt::name_str>(plus) = "+";
        sim.selections.template get<irt::criteria_type>(
          plus) = irt::criteria_type::max;

        sim.objective.method                = irt::optimization_method::simple;
        sim.objective.type                  = irt::optimization_type::maximize;
        sim.objective.simple_params.primary = plus;

        {
            irt::embedded_simulation embed;
            expect(fatal(sim.copy_to(embed).has_value()));
            expect(fatal(
              embed.selections.exists(embed.objective.simple_params.primary)));
            expect(embed.selections.exists(
              embed.objective.epsilon_constrained_params.primary));
            expect(
              eq(embed.selections
                   .get<irt::name_str>(embed.objective.simple_params.primary)
                   .sv(),
                 "+"sv));
        }

        sim.file_id = project_file_id;

        ids.component_file_paths[compo_id].file = simulation_component_file_id;

        {
            expect(fatal(mod.save(ids, fs, compo_id).has_value()));
        }

        return compo_id;
    });

    expect(fatal(mod.fill_components().has_value()));

    {
        using irt::operation_type;

        mod.write([&](auto&, auto& ids) {
            auto& sim = ids.sim_components.get(
              ids.components[sim_compo].id.sim_id);
            auto& eps = sim.objective.epsilon_constrained_params;

            sim.objective
              .method = irt::optimization_method::epsilon_constrained;
            eps.epsilons.clear();
            eps.operations.clear();
            for (auto i = 0; i < sim.selections.ssize(); ++i) {
                eps.epsilons.emplace_back(0.5);
                eps.operations.emplace_back(operation_type::greater_equal);
            }
            eps.primary = *sim.selections.begin();
        });

        const auto first = json_save_component(mod, sim_compo);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()),
          simulation_component_file_id);
        expect(fatal(read.has_value()));

        mod.write([&](auto&, auto& ids) {
            const auto& eps = ids.sim_components
                                .get(ids.components[*read].id.sim_id)
                                .objective.epsilon_constrained_params;
            expect(fatal(not eps.operations.empty()));
            expect(eps.operations.front() == operation_type::greater_equal);
            expect(irt::is_defined(eps.primary));

            ids.sim_components.get(ids.components[sim_compo].id.sim_id)
              .objective.method = irt::optimization_method::simple;
        });

        expect(same_buffers(first, json_save_component(mod, *read)));
    }

    // The link of the factors survives a round trip.
    {
        mod.write([&](auto&, auto& ids) {
            auto& sim = ids.sim_components.get(
              ids.components[sim_compo].id.sim_id);
            for (const auto fid : sim.factors)
                sim.factors.template get<irt::factor_link>(fid).group = 3u;
        });

        const auto first = json_save_component(mod, sim_compo);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()),
          simulation_component_file_id);
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& sim = ids.sim_components.get(
              ids.components[*read].id.sim_id);
            expect(fatal(eq(sim.factors.size(), 2u)));
            for (const auto fid : sim.factors)
                expect(eq(sim.factors.template get<irt::factor_link>(fid).group,
                          3u));
        });

        expect(same_buffers(first, json_save_component(mod, *read)));

        // The replications and the seed survive a round trip and reach the
        // embedded simulation.
        mod.write([&](auto&, auto& ids) {
            auto& sim = ids.sim_components.get(
              ids.components[sim_compo].id.sim_id);
            sim.replications = 4u;
            sim.seed         = 42u;
        });

        const auto with_r = json_save_component(mod, sim_compo);
        const auto read_r = json_load_component(
          mod, std::string_view(with_r.data(), with_r.size()),
          simulation_component_file_id);
        expect(fatal(read_r.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& sim = ids.sim_components.get(
              ids.components[*read_r].id.sim_id);
            expect(eq(sim.replications, 4u));
            expect(eq(sim.seed, irt::u64{ 42u }));

            irt::embedded_simulation embed;
            expect(fatal(sim.copy_to(embed).has_value()));
            expect(eq(embed.replications, 4u));
            expect(eq(embed.seed[0], irt::u64{ 42u }));
        });

        expect(same_buffers(with_r, json_save_component(mod, *read_r)));

        mod.write([&](auto&, auto& ids) {
            auto& sim = ids.sim_components.get(
              ids.components[sim_compo].id.sim_id);
            sim.replications = 1u;
            sim.seed         = irt::simulation_component::default_seed;
        });

        // The next runs need the cartesian product.
        mod.write([&](auto&, auto& ids) {
            auto& sim = ids.sim_components.get(
              ids.components[sim_compo].id.sim_id);
            for (const auto fid : sim.factors)
                sim.factors.template get<irt::factor_link>(fid).group = 0u;
        });
    }

    irt::file_path_id simulation_wrapper_file_id = mod.write(
      [&](auto& fs, auto&) {
          return fs.alloc_file(dir_id, "sim-wrapper.irt",
                               irt::file_type::component_file);
      });

    const auto sim_wrapper_compo = mod.write([&](auto& fs, auto& ids) {
        auto  compo_id = ids.alloc_generic_component();
        auto& compo    = ids.components[compo_id];
        auto& gen      = ids.generic_components.get(compo.id.generic_id);

        auto& cst_init = gen.alloc(irt::dynamics_type::constant);
        auto& cst_run  = gen.alloc(irt::dynamics_type::constant);
        auto& sim_w    = gen.alloc(irt::dynamics_type::simulation_wrapper);

        auto& cpt_1 = gen.alloc(irt::dynamics_type::counter);
        auto& cpt_2 = gen.alloc(irt::dynamics_type::counter);
        auto& cpt_3 = gen.alloc(irt::dynamics_type::counter);

        cst_init.flags = irt::child_flags::configurable;
        cst_run.flags  = irt::child_flags::configurable;

        cpt_1.flags = irt::child_flags::observable;
        cpt_2.flags = irt::child_flags::observable;
        cpt_3.flags = irt::child_flags::observable;

        const auto cst_init_id = gen.children.get_id(cst_init);
        const auto cst_run_id  = gen.children.get_id(cst_run);
        const auto sim_w_id    = gen.children.get_id(sim_w);

        gen.children_names[cst_init_id] = "init";
        gen.children_names[cst_run_id]  = "run";
        gen.children_names[sim_w_id]    = "sim-w";

        gen.children_parameters[cst_init_id].set_constant(0.0, 0.0);
        gen.children_parameters[cst_run_id].set_constant(0.0, 1.0);

        gen.children_parameters[sim_w_id]
          .integers[irt::simulation_wrapper_tag::run] = ordinal(
          irt::simulation_wrapper::run_type::complete);
        gen.children_parameters[sim_w_id]
          .integers[irt::simulation_wrapper_tag::id] = ordinal(sim_compo);

        (void)gen.connect(cst_init, irt::connection::port{ .model = 0 }, sim_w,
                          irt::connection::port{ .model = 0 });

        (void)gen.connect(cst_run, irt::connection::port{ .model = 0 }, sim_w,
                          irt::connection::port{ .model = 1 });

        (void)gen.connect(sim_w, irt::connection::port{ .model = 0 }, cpt_1,
                          irt::connection::port{ .model = 0 });

        (void)gen.connect(sim_w, irt::connection::port{ .model = 1 }, cpt_2,
                          irt::connection::port{ .model = 0 });

        (void)gen.connect(sim_w, irt::connection::port{ .model = 2 }, cpt_3,
                          irt::connection::port{ .model = 0 });

        ids.component_file_paths[compo_id].file = simulation_wrapper_file_id;

        {
            expect(fatal(mod.save(ids, fs, compo_id).has_value()));
        }

        return compo_id;
    });

    // Will do an infiny loop?
    //
    // expect(fatal(mod.fill_components().has_value()));

    irt::project pj;

    mod.read([&](const auto& fs, const auto& ids) {
        expect(fatal(pj.set(ids, fs, sim_wrapper_compo).has_value()));
    });

    pj.sim.limits.set_bound(0_t, 3_t);

    expect(pj.simulation_init(mod).has_value());

    auto sim_wrapper_id = irt::undefined<irt::model_id>();
    auto cpts           = irt::small_vector<irt::model_id, 3>{};

    for (const auto& mdl : pj.sim.models) {
        const auto mdl_id = pj.sim.models.get_id(mdl);

        if (mdl.type == irt::dynamics_type::simulation_wrapper) {
            sim_wrapper_id = mdl_id;

            const auto& sim_w = irt::get_dyn<irt::simulation_wrapper>(mdl);

            expect(eq(length(sim_w.x), 4));
            expect(eq(length(sim_w.y), 3));
        } else if (mdl.type == irt::dynamics_type::counter) {
            cpts.push_back(mdl_id);
        }
    }

    expect(irt::is_defined(sim_wrapper_id));

    do {
        expect(pj.sim.run().has_value());
    } while (not pj.sim.current_time_expired());

    expect(pj.sim.finalize().has_value());

    int i = 0;
    for (const auto mdl_id : cpts) {
        const auto& mdl = pj.sim.models.get(mdl_id);
        const auto& cpt = irt::get_dyn<irt::counter>(mdl);

        fmt::print("{:6} {:6} {:6} {:6}\n", irt::get_index(mdl_id),
                   cpt.event_number, cpt.last_value, cpt.sum_values);

        // @TODO use approx until observer interpolate-type for the qss1_sum_2
        // used in the generic component use the linear interpolate.

        expect(approx(cpt.event_number, result[i * 3], 1e-5));
        expect(approx(cpt.last_value, result[i * 3 + 1], 1e-5));
        expect(approx(cpt.last_value, result[i * 3 + 2], 1e-5));

        ++i;
    }
}

struct irtb_content {
    irt::u64 chunks = 0;
    irt::u64 rows   = 0;
    bool     ok     = false;
};

/// The layout of the file header of @c project-simulation.cpp.
struct irb_file_header {
    irt::u32 magic   = irt::binary_magic('I', 'R', 'T', 'B');
    irt::u32 version = 3;
};

/// The layout of the chunk header of @c project-simulation.cpp.
struct irtb_header {
    irt::u64  n_rows;
    irt::real t_min;
    irt::real t_max;
    irt::u64  mdl_id;
};

static irt::vector<char> read_file(const irt::path& p) noexcept
{
    auto f = irt::file::open(p, irt::file_mode(irt::file_open_options::read));

    return f.has_value() ? f->read_entire_file() : irt::vector<char>{};
}

static irtb_content read_irtb(const irt::path& p) noexcept
{
    const auto  content = read_file(p);
    const auto  size    = static_cast<std::size_t>(content.size());
    std::size_t offset  = sizeof(irb_file_header);

    irtb_content ret;
    if (size < offset)
        return ret;

    irb_file_header file, expected;
    std::memcpy(&file, content.data(), sizeof(file));
    if (file.magic != expected.magic or file.version != expected.version)
        return ret;

    while (offset + sizeof(irtb_header) <= size) {
        irtb_header h;
        std::memcpy(&h, content.data() + offset, sizeof(h));

        ++ret.chunks;
        ret.rows += h.n_rows;
        // A sample in the file is four f64: the date, the value and its
        // derivatives.
        offset += sizeof(h) + h.n_rows * 4 * sizeof(irt::f64);
    }

    ret.ok = offset == size;
    return ret;
}

static bool file_contains(const irt::path&       p,
                          const std::string_view str) noexcept
{
    const auto content = read_file(p);
    return std::string_view(content.data(), content.size()).find(str) !=
           std::string_view::npos;
}

static bool write_file(const irt::path&            p,
                       const std::span<const char> bytes) noexcept
{
    auto f = irt::file::open(p, irt::file_mode(irt::file_open_options::write));

    return f.has_value() and
           std::fwrite(bytes.data(), 1, bytes.size(), f->to_file()) ==
             bytes.size() and
           f->close();
}

static irt::path path_in(const irt::path&       dir,
                         const std::string_view name) noexcept
{
    auto ret = dir;
    ret /= name;
    return ret;
}

/// Gives the outputs to the observation files and keeps the curves (no
/// rewind).
struct tee_sink final : irt::observation_sink {
    explicit tee_sink(irt::observation_sink& next_) noexcept
      : next(next_)
    {}

    irt::observation_sink&             next;
    irt::vector<irt::resampled_sample> points;

    irt::status consume(const irt::observation_batch& b) noexcept override
    {
        points.insert(points.end(), b.points.begin(), b.points.end());
        return next.consume(b);
    }

    void rewind(const irt::simulation& sim) noexcept override
    {
        next.rewind(sim);
    }
};

/// The setup of a simulation wrapper above a component where a gain @c g
/// observes the constant @c a: the selection @c g equals the factor @c a.
struct wrapper_setup {
    std::string_view run_type      = "complete";
    std::string_view factors       = R"({"name": "a", "type": "fixed",
        "access": ["a"], "values": [1.0, 3.0, 2.0]})";
    int              nb_factors    = 1;
    std::string_view selections    = R"({"name": "g", "access": ["g"],
        "criteria": "max"})";
    int              nb_selections = 1;
    std::string_view objective     = R"({"method": "simple",
        "type": "maximize", "simple-parameters": {"primary": "g"}})";
    double           run_value     = 0.0; //!< sent at t = 1 on the run port
};

/// What the counter connected to the first selection port received.
struct wrapper_result {
    bool   initialized = false;
    bool   ended       = false; //!< the parent simulation reached its end
    bool   failed      = false; //!< a step of the parent simulation failed
    long   events      = 0;
    double last_value  = 0.0;
};

static wrapper_result run_wrapper(const wrapper_setup& s) noexcept
{
    // The failures are part of the result, not a reason to break.
    const auto callback = std::exchange(irt::on_error_callback, nullptr);
    const auto restore  = irt::scope_exit(
      [&]() noexcept { irt::on_error_callback = callback; });

    const auto temp_path = irt::temp_directory{ "wrapper-setup"sv };
    const auto dir       = std::filesystem::path(temp_path.sv()) / "lib";
    std::filesystem::create_directories(dir);

    const auto write = [&](const char* name, const std::string& json) {
        std::ofstream(dir / name) << json;
    };

    write("model.irt", R"({"name": "model", "type": "simple",
        "children": [
          {"id": 0, "name": "a", "configurable": true, "type": "constant",
           "dynamics": {"value": 0.0, "offset": 0.0, "type": "constant"}},
          {"id": 1, "name": "g", "observable": true, "type": "qss1_gain",
           "dynamics": {"k": 1.0}}],
        "connections": [{"type": "internal", "source": 0,
          "port-source": 0, "destination": 1, "port-destination": 0}]})");

    write("project.pirt", R"({"begin": 0.0, "end": 5.0,
        "component-type": "simple", "component-path": "temp",
        "component-directory": "lib", "component-file": "model.irt"})");

    write("sim.irt", std::string(R"({"name": "sim", "type": "simulation",
        "path": "temp", "directory": "lib", "file": "project.pirt",
        "factors": [)") +
                       std::string(s.factors) + R"(], "selections": [)" +
                       std::string(s.selections) + R"(], "objective": )" +
                       std::string(s.objective) + "}");

    write("top.irt", std::string(R"({"name": "top", "type": "simple",
        "children": [
          {"id": 0, "type": "simulation_wrapper",
           "dynamics": {"sim": {"path": "temp", "directory": "lib",
             "file": "sim.irt"}, "run-type": ")") +
                       std::string(s.run_type) + R"(", "factors": )" +
                       std::to_string(s.nb_factors) + R"(, "selections": )" +
                       std::to_string(s.nb_selections) + R"(}},
          {"id": 1, "type": "constant",
           "dynamics": {"value": )" +
                       std::to_string(s.run_value) + R"(, "offset": 1.0,
             "type": "constant"}},
          {"id": 2, "name": "best", "observable": true, "type": "counter",
           "dynamics": {}}],
        "connections": [
          {"type": "internal", "source": 1, "port-source": 0,
           "destination": 0, "port-destination": 1},
          {"type": "internal", "source": 0, "port-source": )" +
                       std::to_string(s.nb_factors) + R"(,
           "destination": 2, "port-destination": 0}]})");

    wrapper_result ret;

    irt::modeling mod;
    mod.write([&](auto& fs, auto&) {
        const auto reg_id                   = fs.alloc_registred("temp", 0);
        fs.registred_paths.get(reg_id).path = temp_path.sv();
    });

    if (mod.fill_components().has_error())
        return ret;

    irt::project pj;
    auto         set = false;
    mod.read([&](const auto& fs, const auto& ids) {
        for (const auto id : ids)
            if (ids.components[id].name.sv() == "top")
                set = pj.set(ids, fs, id).has_value();
    });

    if (not set)
        return ret;

    pj.sim.limits.set_bound(0_t, 5_t);
    ret.initialized = pj.simulation_init(mod).has_value();
    if (not ret.initialized)
        return ret;

    // A wrapper that never stops rescheduling itself at the same date hangs
    // the parent simulation: the bound turns it into a failed expectation.
    for (int step = 0; step < 10'000; ++step) {
        if (pj.sim.run().has_error()) {
            ret.failed = true;
            break;
        }

        if (pj.sim.current_time_expired()) {
            ret.ended = true;
            break;
        }
    }

    for (const auto& mdl : pj.sim.models) {
        if (mdl.type == irt::dynamics_type::counter) {
            const auto& cpt = irt::get_dyn<irt::counter>(mdl);
            ret.events      = static_cast<long>(cpt.event_number);
            ret.last_value  = cpt.last_value;
        }
    }

    return ret;
}

int main()
{
#if defined(IRRITATOR_ENABLE_DEBUG)
    irt::on_error_callback = irt::debug::breakpoint;
#endif

    using namespace boost::ut;

    irt::log_history   jn;
    irt::journal_scope scope;

    "modeling-helpers-write-files"_test = [] {
        const irt::temp_directory temp{ "helpers" };
        expect(fatal(temp.success()));

        irt::modeling mod;
        const auto    reg = irt::make_registred_dir(mod, "temp", temp.sv());
        expect(fatal(reg.has_value()));
        const auto dir = irt::make_dir(mod, *reg, "out");
        expect(fatal(dir.has_value()));

        const auto compo = mod.write([&](auto&, auto& ids) {
            const auto id  = ids.alloc_generic_component();
            auto&      gen = ids.generic_components.get(
              ids.components[id].id.generic_id);
            auto& cst = gen.alloc(irt::dynamics_type::constant);
            gen.children_names[gen.children.get_id(cst)] = "c";
            ids.components[id].name                      = "compo";
            return id;
        });

        constexpr irt::color red     = { 1.f, 0.f, 0.f, 1.f };
        const auto           colored = mod.write([&](auto&, auto& ids) {
            const auto id            = ids.alloc_generic_component();
            ids.components[id].name  = "colored";
            ids.component_colors[id] = red;
            return id;
        });

        expect(fatal(
          irt::save_component(mod, *dir, compo, "compo.irt").has_value()));
        expect(fatal(
          irt::save_component(mod, *dir, colored, "colored.irt").has_value()));

        mod.read([&](const auto&, const auto& ids) {
            expect(ids.component_colors[compo] ==
                   irt::component_color("compo"));
            expect(ids.component_colors[colored] == red);
        });

        expect(irt::component_color("compo") == irt::component_color("compo"));
        expect(irt::component_color("compo") !=
               irt::component_color("colored"));
        for (const auto v : irt::component_color("compo"))
            expect(v >= 0.f and v <= 1.f);

        const irt::u8 bytes[] = { 1u, 2u, 3u, 255u };
        const auto    bin     = mod.write([&](auto& fs, auto&) {
            return fs.alloc_file(*dir, "data.bin", irt::file_type::binary_file);
        });
        expect(fatal(irt::write_file(mod, bin, bytes).has_value()));

        int observed = 0;
        expect(fatal(irt::save_project(mod, *dir, "project.pirt", compo, 10_t,
                                       [&](irt::project&) -> irt::status {
                                           ++observed;
                                           return irt::success();
                                       })
                       .has_value()));
        expect(eq(observed, 1));

        auto out = temp.get();
        out /= "out";
        const auto root = out.to_std_path();
        expect(std::filesystem::exists(root / "compo.irt"));
        expect(std::filesystem::exists(root / "project.pirt"));

        auto data = out;
        data /= "data.bin";
        auto f = irt::file::open(data,
                                 irt::file_mode(irt::file_open_options::read));
        expect(fatal(f.has_value()));
        const auto content = f->read_entire_file();
        expect(fatal(eq(content.ssize(), 4)));
        expect(static_cast<irt::u8>(content[3]) == 255u);

        irt::modeling other;
        expect(
          fatal(irt::make_registred_dir(other, "temp", temp.sv()).has_value()));
        expect(fatal(other.fill_components().has_value()));
        other.read([&](const auto&, const auto& ids) {
            expect(eq(ids.generic_components.ssize(), 2));

            for (const auto id : ids)
                expect(ids.component_colors[id] ==
                       (ids.components[id].name.sv() == "colored"
                          ? red
                          : irt::component_color("compo")));
        });
    };

    "fill-components-again-reads-only-the-new-files"_test = [] {
        const irt::temp_directory temp{ "fill-again" };
        expect(fatal(temp.success()));

        {
            irt::modeling mod;
            const auto    reg = irt::make_registred_dir(mod, "temp", temp.sv());
            expect(fatal(reg.has_value()));
            const auto dir = irt::make_dir(mod, *reg, "out");
            expect(fatal(dir.has_value()));

            const auto child = mod.write([&](auto&, auto& ids) {
                const auto id = ids.alloc_generic_component();
                (void)ids.generic_components.get(ids.components[id].id.generic_id)
                  .alloc(irt::dynamics_type::constant);
                return id;
            });
            expect(fatal(
              irt::save_component(mod, *dir, child, "child.irt").has_value()));

            const auto parent = mod.write([&](auto&, auto& ids) {
                const auto id = ids.alloc_generic_component();
                (void)ids.generic_components.get(ids.components[id].id.generic_id)
                  .alloc(child);
                return id;
            });
            expect(
              fatal(irt::save_component(mod, *dir, parent, "parent.irt")
                      .has_value()));
        }

        auto out = temp.get();
        out /= "out";
        const auto      root = out.to_std_path();
        std::error_code ec;
        std::filesystem::rename(root / "child.irt", root / "child.hidden", ec);
        expect(fatal(not ec));

        irt::modeling mod;
        expect(
          fatal(irt::make_registred_dir(mod, "temp", temp.sv()).has_value()));

        const auto count = [&](const irt::component_file_status s) {
            return mod.read([&](const auto&, const auto& ids) {
                return std::ranges::count_if(ids, [&](const auto id) {
                    return ids.components[id].file_status == s;
                });
            });
        };

        // The parent waits for a file that does not exist.
        auto old_cb = std::exchange(irt::on_error_callback, nullptr);
        expect(fatal(mod.fill_components().has_value()));
        std::exchange(irt::on_error_callback, old_cb);
        expect(eq(count(irt::component_file_status::unreadable), 1));
        expect(eq(count(irt::component_file_status::saved), 0));

        std::filesystem::rename(root / "child.hidden", root / "child.irt", ec);
        expect(fatal(not ec));

        for (int i = 0; i < 2; ++i) {
            expect(fatal(mod.fill_components().has_value()));
            expect(eq(count(irt::component_file_status::unreadable), 0));
            expect(eq(count(irt::component_file_status::saved), 2));
            mod.read([&](const auto& fs, const auto& ids) {
                expect(eq(ids.ssize(), 2));
                expect(eq(fs.dir_paths.ssize(), 1));
            });
        }
    };

    "internal-component"_test = [] {
        {
            irt::modeling mod;
            irt::project  pj;
            irt::small_vector<irt::component_id, irt::internal_component_count>
              components;

            mod.write([&](auto& fs, auto& ids) {
                for (auto i = 0; i < irt::internal_component_count; ++i) {
                    auto c_id = ids.alloc_generic_component();

                    expect(
                      ids.copy(irt::enum_cast<irt::internal_component>(i), c_id)
                        .has_value());

                    components.push_back(c_id);
                }

                for (auto i = 0; i < irt::internal_component_count; ++i) {
                    pj.clear();

                    {
                        expect(pj.set(ids, fs, components[i]).has_value());
                    }

                    pj.sim.limits.set_bound(0_t, 20_t);

                    expect(pj.sim.initialize().has_value());

                    do {
                        expect(pj.sim.run().has_value());
                    } while (not pj.sim.current_time_expired());
                }
            });
        }
    };

    "internal-component-uses-the-qss-level-of-its-name"_test = [] {
        irt::modeling mod;

        mod.write([&](auto& fs, auto& ids) {
            for (auto i = 0; i < irt::internal_component_count; ++i) {
                const auto name = std::string_view(
                  irt::internal_component_names[i]);
                const auto   id = ids.alloc_generic_component();
                irt::project pj;

                expect(ids.copy(irt::enum_cast<irt::internal_component>(i), id)
                         .has_value());
                expect(fatal(pj.set(ids, fs, id).has_value()));

                for (const auto& mdl : pj.sim.models) {
                    const auto type = std::string_view(
                      irt::dynamics_type_names[irt::ordinal(mdl.type)]);

                    if (type.starts_with("qss"))
                        expect(type.substr(0, 4) == name.substr(0, 4)) << name;
                }
            }
        });
    };

    "lif-spikes-at-the-exact-dates"_test = [] {
        struct spikes {
            int    number = 0;
            double first  = 0.0;
            double last   = 0.0;
        };

        // u only grows (or only decreases) between two spikes, the reset is
        // the only move in the other direction.
        const auto simulate = []<typename Integrator>(
                                irt::internal_component example,
                                const Integrator&, double direction) -> spikes {
            irt::modeling mod;
            irt::project  pj;
            spikes        ret;

            mod.write([&](auto& fs, auto& ids) {
                const auto id = ids.alloc_generic_component();
                expect(ids.copy(example, id).has_value());
                expect(fatal(pj.set(ids, fs, id).has_value()));
            });

            pj.sim.limits.set_bound(0_t, 20_t);
            expect(fatal(pj.sim.initialize().has_value()));

            const Integrator* u = nullptr;
            for (auto& mdl : pj.sim.models)
                if (mdl.type == irt::dynamics_typeof<Integrator>())
                    u = &irt::get_dyn<Integrator>(mdl);
            expect(fatal(u != nullptr));

            auto old = u->X;
            do {
                const auto t = irt::time_domain::to_real(pj.sim.current_time());
                expect(fatal(pj.sim.run().has_value()));

                if ((u->X - old) * direction < -0.05) {
                    if (ret.number++ == 0)
                        ret.first = t;
                    ret.last = t;
                }
                old = u->X;
            } while (not pj.sim.current_time_expired());

            return ret;
        };

        // u' = 1 - u / 10 reaches 1 and restarts from -10.
        const auto check_lif = [](const spikes& s) {
            const auto first  = 10.0 * std::log(10.0 / 9.0);
            const auto period = 10.0 * std::log(20.0 / 9.0);

            expect(eq(s.number, 3));
            expect(approx(s.first, first, 0.02));
            expect(approx(s.last, first + 2.0 * period, 0.05));
        };

        // u' = -1 - u / 10 reaches -1 and restarts from 0.
        const auto check_negative_lif = [](const spikes& s) {
            const auto period = 10.0 * std::log(10.0 / 9.0);

            expect(eq(s.number, 18));
            expect(approx(s.first, period, 0.02));
            expect(approx(s.last, 18.0 * period, 0.2));
        };

        using enum irt::internal_component;
        check_lif(simulate(qss1_lif, irt::qss1_integrator{}, 1.0));
        check_lif(simulate(qss2_lif, irt::qss2_integrator{}, 1.0));
        check_lif(simulate(qss3_lif, irt::qss3_integrator{}, 1.0));
        check_negative_lif(
          simulate(qss1_negative_lif, irt::qss1_integrator{}, -1.0));
        check_negative_lif(
          simulate(qss2_negative_lif, irt::qss2_integrator{}, -1.0));
        check_negative_lif(
          simulate(qss3_negative_lif, irt::qss3_integrator{}, -1.0));
    };

    "constant-source-larger-than-a-chunk"_test = [] {
        irt::modeling mod;
        irt::project  pj;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id    = ids.alloc_generic_component();
            auto&      compo = ids.components[id];
            auto&      gen   = ids.generic_components.get(compo.id.generic_id);
            (void)gen.alloc(irt::dynamics_type::counter);

            compo.srcs.data.reserve(1);
            auto& cst = compo.srcs.alloc_constant_source("cst");
            for (int i = 0; i < irt::external_source_chunk_size + 88; ++i)
                cst.data.emplace_back(static_cast<irt::real>(i));

            return id;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, id));
        });

        expect(eq(pj.sim.srcs.constant_sources.ssize(), 1));

        irt::constant_source* src = nullptr;
        expect(fatal(pj.sim.srcs.constant_sources.next(src)));
        expect(eq(src->length,
                  static_cast<irt::u32>(irt::external_source_chunk_size)));
    };

    "pack-by-port-name"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id top_id{ 0 }, cells_id{ 0 }, a_id{ 0 };

        mod.write([&](auto&, auto& ids) {
            // Three kinds of children: "in" and "out", "out" only, neither.
            const auto make_cell = [&](const bool in, const char* out) {
                const auto id  = ids.alloc_generic_component();
                auto&      c   = ids.components[id];
                auto&      g   = ids.generic_components.get(c.id.generic_id);
                auto&      cst = g.alloc(irt::dynamics_type::constant);
                expect(!!g.connect_output(c.get_or_add_y(out), cst,
                                          irt::connection::port{ .model = 0 }));
                if (in) {
                    auto& cnt = g.alloc(irt::dynamics_type::counter);
                    expect(
                      !!g.connect_input(c.get_or_add_x("in"), cnt,
                                        irt::connection::port{ .model = 0 }));
                }
                return id;
            };
            const auto a = make_cell(true, "out");
            a_id         = a;
            const auto b = make_cell(false, "out");
            const auto c = make_cell(false, "other");

            cells_id    = ids.alloc_generic_component();
            auto& cells = ids.components[cells_id];
            auto& gc    = ids.generic_components.get(cells.id.generic_id);
            gc.alloc(a);
            gc.alloc(a);
            gc.alloc(b);
            gc.alloc(c);

            const auto dead = cells.get_or_add_y("dead");
            const auto go   = cells.get_or_add_x("go");
            cells.output_connection_pack.push_back(irt::connection_pack{
              .parent_port     = dead,
              .child_port_name = "out",
              .child_component = irt::undefined<irt::component_id>() });
            cells.input_connection_pack.push_back(irt::connection_pack{
              .parent_port     = go,
              .child_port_name = "in",
              .child_component = irt::undefined<irt::component_id>() });

            top_id   = ids.alloc_generic_component();
            auto& t  = ids.components[top_id];
            auto& gt = ids.generic_components.get(t.id.generic_id);
            auto& h  = gt.alloc(cells_id);
            auto& k  = gt.alloc(irt::dynamics_type::counter);
            auto& q  = gt.alloc(irt::dynamics_type::constant);
            expect(!!gt.connect(h, irt::connection::port{ .compo = dead }, k,
                                irt::connection::port{ .model = 0 }));
            expect(!!gt.connect(q, irt::connection::port{ .model = 0 }, h,
                                irt::connection::port{ .compo = go }));
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, top_id));
        });

        pj.sim.limits.set_bound(irt::time_domain::zero,
                                irt::time_domain::from_real(1.0));
        expect(fatal(pj.sim.initialize().has_value()));
        auto st = irt::status{ irt::success() };
        do {
            st = pj.sim.run();
        } while (st and not pj.sim.current_time_expired());
        expect(fatal(st.has_value()));

        // The counter of the top receives the 3 "out" ports, each of the 2
        // children with an "in" port receives the constant of the top.
        std::vector<irt::i64> events;
        for (const auto& mdl : pj.sim.models)
            if (mdl.type == irt::dynamics_type::counter)
                events.push_back(irt::get_dyn<irt::counter>(mdl).event_number);
        std::ranges::sort(events);
        expect(events == std::vector<irt::i64>{ 1, 1, 3 });

        // The same pack in a graph and a grid: the counter receives every
        // child.
        for (const auto type :
             { irt::component_type::graph, irt::component_type::grid }) {
            irt::project      pj2;
            irt::component_id top2_id{ 0 };

            mod.write([&](auto&, auto& ids) {
                const auto cell     = a_id;
                auto       compo_id = irt::undefined<irt::component_id>();
                if (type == irt::component_type::graph) {
                    compo_id = ids.alloc_graph_component();
                    auto& g  = ids.graph_components.get(
                      ids.components[compo_id].id.graph_id);
                    make_test_graph(graph_of(ids, g), cell, 25);
                } else {
                    compo_id = ids.alloc_grid_component();
                    ids.grid_components.get(ids.components[compo_id].id.grid_id)
                      .resize(3, 4, cell);
                }

                auto&      compo = ids.components[compo_id];
                const auto sum   = compo.get_or_add_y("sum");
                compo.output_connection_pack.push_back(irt::connection_pack{
                  .parent_port     = sum,
                  .child_port_name = "out",
                  .child_component = irt::undefined<irt::component_id>() });

                top2_id  = ids.alloc_generic_component();
                auto& t  = ids.components[top2_id];
                auto& gt = ids.generic_components.get(t.id.generic_id);
                auto& h  = gt.alloc(compo_id);
                auto& k  = gt.alloc(irt::dynamics_type::counter);
                expect(!!gt.connect(h, irt::connection::port{ .compo = sum }, k,
                                    irt::connection::port{ .model = 0 }));
            });

            mod.read([&](const auto& fs, const auto& ids) {
                expect(!!pj2.set(ids, fs, top2_id));
            });

            pj2.sim.limits.set_bound(irt::time_domain::zero,
                                     irt::time_domain::from_real(1.0));
            expect(fatal(pj2.sim.initialize().has_value()));
            do {
                st = pj2.sim.run();
            } while (st and not pj2.sim.current_time_expired());
            expect(fatal(st.has_value()));

            irt::i64 constants = 0, received = -1;
            for (const auto& mdl : pj2.sim.models) {
                constants += mdl.type == irt::dynamics_type::constant;
                if (mdl.type == irt::dynamics_type::counter and
                    irt::get_dyn<irt::counter>(mdl).event_number > 0)
                    received = irt::get_dyn<irt::counter>(mdl).event_number;
            }
            expect(eq(constants, type == irt::component_type::grid ? 12 : 25));
            expect(eq(received, constants));
        }

        // A pack by name survives a round trip.
        irt::component_id alone_id{ 0 };
        mod.write([&](auto&, auto& ids) {
            alone_id = ids.alloc_generic_component();
            auto& c  = ids.components[alone_id];
            c.output_connection_pack.push_back(irt::connection_pack{
              .parent_port     = c.get_or_add_y("dead"),
              .child_port_name = "out",
              .child_component = irt::undefined<irt::component_id>() });
        });
        const auto first = json_save_component(mod, alone_id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));
        mod.read([&](const auto&, const auto& ids) {
            const auto& packs = ids.components[*read].output_connection_pack;
            expect(fatal(eq(packs.size(), 1u)));
            expect(packs.front().child_port_name == "out");
            expect(irt::is_undefined(packs.front().child_component));
        });
        expect(same_buffers(first, json_save_component(mod, *read)));
    };

    "easy"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id c3_id{ 0 };

        mod.write([&](auto&, auto& ids) {
            auto  c1_id = ids.alloc_generic_component();
            auto& c1    = ids.components[c1_id];
            auto& s1    = ids.generic_components.get(c1.id.generic_id);
            auto& ch1   = s1.alloc(irt::dynamics_type::counter);
            auto  p1_id = c1.get_or_add_x("in");
            expect(!!s1.connect_input(p1_id, ch1,
                                      irt::connection::port{ .model = 0 }));

            auto  c2_id = ids.alloc_generic_component();
            auto& c2    = ids.components[c2_id];
            auto& s2    = ids.generic_components.get(c2.id.generic_id);
            auto& ch2   = s2.alloc(irt::dynamics_type::time_func);
            auto  p2_id = c2.get_or_add_y("out");
            expect(!!s2.connect_output(p2_id, ch2,
                                       irt::connection::port{ .model = 0 }));

            c3_id      = ids.alloc_generic_component();
            auto& c3   = ids.components[c3_id];
            auto& s3   = ids.generic_components.get(c3.id.generic_id);
            auto& ch31 = s3.alloc(c2_id);
            auto& ch32 = s3.alloc(c1_id);
            expect(!!s3.connect(ch31, irt::connection::port{ .compo = p2_id },
                                ch32, irt::connection::port{ .compo = p1_id }));

            expect(eq(s1.children.ssize(), 1));
            expect(eq(s2.children.ssize(), 1));
            expect(eq(s3.children.ssize(), 2));
            expect(eq(s1.connections.ssize(), 0));
            expect(eq(s2.connections.ssize(), 0));
            expect(eq(s3.connections.ssize(), 1));
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, c3_id));
        });

        expect(eq(pj.tree_nodes_size().first, 3));

        expect(eq(pj.sim.models.ssize(), 2));
        auto* m1 = pj.sim.models.try_to_get_from_pos(0);
        expect(neq(m1, nullptr));
        auto* m2 = pj.sim.models.try_to_get_from_pos(1);
        expect(neq(m2, nullptr));
        expect(pj.sim.can_connect(1));

        if (m1->type == irt::dynamics_type::counter) {
            expect(!pj.sim.can_connect(*m2, 0, *m1, 0));
        } else {
            expect(!pj.sim.can_connect(*m1, 0, *m2, 0));
        }
    };

    "no-connection"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id c3_id{ 0 };

        mod.write([&](auto&, auto& ids) {
            auto  c1_id = ids.alloc_generic_component();
            auto& c1    = ids.components[c1_id];
            auto& s1    = ids.generic_components.get(c1.id.generic_id);
            s1.alloc(irt::dynamics_type::counter);

            auto  c2_id = ids.alloc_generic_component();
            auto& c2    = ids.components[c2_id];
            auto& s2    = ids.generic_components.get(c2.id.generic_id);
            s2.alloc(irt::dynamics_type::time_func);

            c3_id    = ids.alloc_generic_component();
            auto& c3 = ids.components[c3_id];
            auto& s3 = ids.generic_components.get(c3.id.generic_id);
            s3.alloc(c2_id);
            s3.alloc(c1_id);
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, c3_id));
        });
        expect(eq(pj.tree_nodes_size().first, 3));

        expect(eq(pj.sim.models.ssize(), 2));

        auto* m1 = pj.sim.models.try_to_get_from_pos(0);
        expect(neq(m1, nullptr));
        auto* m2 = pj.sim.models.try_to_get_from_pos(1);
        expect(neq(m2, nullptr));
    };

    "empty-component"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id c3_id{ 0 };

        mod.write([&](auto&, auto& ids) {
            auto  c1_id = ids.alloc_generic_component();
            auto& c1    = ids.components[c1_id];
            auto& s1    = ids.generic_components.get(c1.id.generic_id);
            s1.alloc(irt::dynamics_type::counter);
            auto p1_id = c1.get_or_add_x("in");

            auto  c11_id = ids.alloc_generic_component();
            auto& c11    = ids.components[c11_id];
            auto& s11    = ids.generic_components.get(c11.id.generic_id);
            auto& ch11   = s11.alloc(c1_id);
            auto  p11_id = c11.get_or_add_x("in");

            expect(!!s11.connect_input(
              p11_id, ch11, irt::connection::port{ .compo = p1_id }));

            auto  c2_id = ids.alloc_generic_component();
            auto& c2    = ids.components[c2_id];
            auto& s2    = ids.generic_components.get(c2.id.generic_id);
            s2.alloc(irt::dynamics_type::time_func);
            auto p2_id = c2.get_or_add_y("out");

            auto  c22_id = ids.alloc_generic_component();
            auto& c22    = ids.components[c22_id];
            auto& s22    = ids.generic_components.get(c22.id.generic_id);
            auto& ch22   = s22.alloc(c2_id);
            auto  p22_id = c22.get_or_add_y("out");

            expect(!!s22.connect_output(
              p22_id, ch22, irt::connection::port{ .compo = p2_id }));

            c3_id      = ids.alloc_generic_component();
            auto& c3   = ids.components[c3_id];
            auto& s3   = ids.generic_components.get(c3.id.generic_id);
            auto& ch31 = s3.alloc(c22_id);
            auto& ch32 = s3.alloc(c11_id);

            expect(!!s3.connect(ch31, irt::connection::port{ .compo = p22_id },
                                ch32,
                                irt::connection::port{ .compo = p11_id }));
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, c3_id));
        });

        expect(eq(pj.tree_nodes_size().first, 5));

        expect(eq(pj.sim.models.ssize(), 2));

        auto* m1 = pj.sim.models.try_to_get_from_pos(0);
        expect(neq(m1, nullptr));
        auto* m2 = pj.sim.models.try_to_get_from_pos(1);
        expect(neq(m2, nullptr));

        if (m1->type == irt::dynamics_type::counter) {
            expect(pj.sim.can_connect(*m2, 0, *m1, 0));
        } else {
            expect(pj.sim.can_connect(*m1, 0, *m2, 0));
        }
    };

    "graph-ring"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id cg_id{ 0 };

        int node_size = 0;

        mod.write([&](auto&, auto& ids) {
            auto  c_id = ids.alloc_generic_component();
            auto& c    = ids.components[c_id];
            auto& s    = ids.generic_components.get(c.id.generic_id);
            s.alloc(irt::dynamics_type::counter);

            cg_id         = ids.alloc_graph_component();
            auto& cg      = ids.components[cg_id];
            auto& g       = ids.graph_components.get(cg.id.graph_id);
            g.type        = irt::graph_component::connection_type::in_out;
            make_test_graph(graph_of(ids, g), c_id, 25);

            node_size = graph_of(ids, g).nodes.ssize();
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.tree_nodes_size().first, node_size + 1));
        expect(eq(pj.sim.models.ssize(), node_size));
    };

    "graph-sum-in-out"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id cg_id{ 0 };

        int      node_size = 0;
        unsigned edge_size = 0;

        mod.write([&](auto&, auto& ids) {
            auto  c_id  = ids.alloc_generic_component();
            auto& c     = ids.components[c_id];
            auto& s     = ids.generic_components.get(c.id.generic_id);
            auto& child = s.alloc(irt::dynamics_type::qss1_sum_2);

            const auto port_in  = c.get_or_add_x("in");
            const auto port_out = c.get_or_add_y("out");

            expect(!!s.connect_input(port_in, child,
                                     irt::connection::port{ .model = 0 }));
            expect(!!s.connect_output(port_out, child,
                                      irt::connection::port{ .model = 0 }));

            cg_id         = ids.alloc_graph_component();
            auto& cg      = ids.components[cg_id];
            auto& g       = ids.graph_components.get(cg.id.graph_id);
            g.type        = irt::graph_component::connection_type::in_out;
            make_test_graph(graph_of(ids, g), c_id, 64);
            node_size = graph_of(ids, g).nodes.ssize();
            edge_size = graph_of(ids, g).edges.ssize();
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.tree_nodes_size().first, node_size + 1));
        expect(eq(pj.sim.models.ssize(), node_size));
        expect(eq(get_connection_number(pj.sim), edge_size));
    };

    "graph-sum-m-n"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id cg_id{ 0 };

        int      node_size = 0;
        unsigned edge_size = 0;

        mod.write([&](auto&, auto& ids) {
            auto  c_id  = ids.alloc_generic_component();
            auto& c     = ids.components[c_id];
            auto& s     = ids.generic_components.get(c.id.generic_id);
            auto& child = s.alloc(irt::dynamics_type::qss1_sum_2);

            const auto port_in_m  = c.get_or_add_x("m");
            const auto port_in_n  = c.get_or_add_x("n");
            const auto port_out_m = c.get_or_add_y("m");
            const auto port_out_n = c.get_or_add_y("n");

            expect(!!s.connect_input(port_in_m, child,
                                     irt::connection::port{ .model = 0 }));
            expect(!!s.connect_input(port_in_n, child,
                                     irt::connection::port{ .model = 1 }));
            expect(!!s.connect_output(port_out_m, child,
                                      irt::connection::port{ .model = 0 }));
            expect(!!s.connect_output(port_out_n, child,
                                      irt::connection::port{ .model = 0 }));

            cg_id         = ids.alloc_graph_component();
            auto& cg      = ids.components[cg_id];
            auto& g       = ids.graph_components.get(cg.id.graph_id);
            g.type        = irt::graph_component::connection_type::name;
            make_test_graph(graph_of(ids, g), c_id, 64);

            node_size = graph_of(ids, g).nodes.ssize();
            edge_size = graph_of(ids, g).edges.ssize();
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.tree_nodes_size().first, node_size + 1));
        expect(eq(pj.sim.models.ssize(), node_size));
        // The graph is undirected: the ports m and n connect both ends.
        expect(eq(get_connection_number(pj.sim), 4u * edge_size));
    };

    "graph-sum-m_3-n_3"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id cg_id{ 0 };

        int      node_size = 0;
        unsigned edge_size = 0;

        mod.write([&](auto&, auto& ids) {
            auto  c_id  = ids.alloc_generic_component();
            auto& c     = ids.components[c_id];
            auto& s     = ids.generic_components.get(c.id.generic_id);
            auto& sum_m = s.alloc(irt::dynamics_type::qss1_sum_4);
            auto& sum_n = s.alloc(irt::dynamics_type::qss1_sum_4);

            // Each suffixed port has its own input: the output m of a
            // neighbour reaches the 4 inputs m_0 to m_3.
            for (int i = 0; i < 4; ++i) {
                const auto m = c.get_or_add_x(irt::format_n<8>("m_{}", i).sv());
                const auto n = c.get_or_add_x(irt::format_n<8>("n_{}", i).sv());
                expect(!!s.connect_input(m, sum_m,
                                         irt::connection::port{ .model = i }));
                expect(!!s.connect_input(n, sum_n,
                                         irt::connection::port{ .model = i }));
            }

            expect(!!s.connect_output(c.get_or_add_y("m"), sum_m,
                                      irt::connection::port{ .model = 0 }));
            expect(!!s.connect_output(c.get_or_add_y("n"), sum_n,
                                      irt::connection::port{ .model = 0 }));

            cg_id         = ids.alloc_graph_component();
            auto& cg      = ids.components[cg_id];
            auto& g       = ids.graph_components.get(cg.id.graph_id);
            g.type        = irt::graph_component::connection_type::name_suffix;
            make_test_graph(graph_of(ids, g), c_id, 16);

            node_size = graph_of(ids, g).nodes.ssize();
            edge_size = graph_of(ids, g).edges.ssize();
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.tree_nodes_size().first, node_size + 1));
        expect(eq(pj.sim.models.ssize(), 2 * node_size));
        expect(eq(get_connection_number(pj.sim), 8u * edge_size));
    };

    "graph-gets-a-dot-file-next-to-its-component"_test = [] {
        irt::modeling     mod;
        irt::component_id graph_id{ 0 }, generic_id{ 0 };
        irt::dir_path_id  dir{ 0 };

        mod.write([&](auto& fs, auto& ids) {
            const auto reg = fs.alloc_registred("r", 0);
            dir            = fs.alloc_dir(reg, "d");

            generic_id = ids.alloc_generic_component();
            graph_id   = ids.alloc_graph_component();
            auto& g    = ids.graph_components.get(
              ids.components[graph_id].id.graph_id);
            make_test_graph(graph_of(ids, g), generic_id, 8);

            // Without component file, the graph has no directory.
            expect(irt::is_undefined(irt::assign_dot_file(fs, ids, graph_id)));
            expect(
              irt::is_undefined(irt::assign_dot_file(fs, ids, generic_id)));

            ids.component_file_paths[graph_id].file = fs.alloc_file(
              dir, "net.irt", irt::file_type::component_file);

            const auto file = irt::assign_dot_file(fs, ids, graph_id);
            expect(fatal(irt::is_defined(file)));
            expect(graph_of(ids, g).file == file);
            expect(fs.file_paths.get(file).path.sv() == "net.dot"sv);
            expect(fs.file_paths.get(file).parent == dir);
            expect(fs.file_paths.get(file).type == irt::file_type::dot_file);

            // The project reads the graph from the cache of the dot files.
            expect(fatal(eq(ids.graphs.ssize(), 1)));
            expect(ids.graphs.begin()->file == file);
            expect(eq(ids.graphs.begin()->nodes.ssize(), 8));

            // A graph that has its file keeps it.
            expect(irt::assign_dot_file(fs, ids, graph_id) == file);
            expect(eq(ids.graphs.ssize(), 1));
        });
    };

    "graph-reuses-the-dot-file-of-the-directory"_test = [] {
        irt::modeling mod;

        mod.write([&](auto& fs, auto& ids) {
            const auto reg      = fs.alloc_registred("r", 0);
            const auto dir      = fs.alloc_dir(reg, "d");
            const auto existing = fs.alloc_file(dir, "net.dot",
                                                irt::file_type::dot_file);

            const auto graph_id = ids.alloc_graph_component();
            ids.component_file_paths[graph_id].file = fs.alloc_file(
              dir, "net.irt", irt::file_type::component_file);

            expect(irt::assign_dot_file(fs, ids, graph_id) == existing);
            expect(eq(fs.file_paths.ssize(), 2));
        });
    };

    "graph-components-share-the-graph-of-a-dot-file"_test = [] {
        const irt::temp_directory temp{ "graph-share" };
        expect(fatal(temp.success()));

        irt::modeling mod;
        const auto    reg = irt::make_registred_dir(mod, "temp", temp.sv());
        expect(fatal(reg.has_value()));
        const auto dir = irt::make_dir(mod, *reg, "net");
        expect(fatal(dir.has_value()));

        irt::component_id a{ 0 };
        mod.write([&](auto&, auto& ids) {
            const auto cell = ids.alloc_generic_component();
            a               = ids.alloc_graph_component();
            make_test_graph(graph_of(ids, ids.graph_components.get(
                                            ids.components[a].id.graph_id)),
                            cell, 6);
        });

        // The save gives the graph its dot file, next to the component.
        expect(fatal(irt::save_component(mod, *dir, a, "net.irt").has_value()));
        expect(fatal(std::filesystem::exists(std::filesystem::path(temp.sv()) /
                                             "net" / "net.dot")));

        const auto text = json_save_component(mod, a);
        const auto json = std::string_view(text.data(), text.size());
        const auto b    = json_load_component(mod, json);
        const auto c    = json_load_component(mod, json);
        expect(fatal(b.has_value() and c.has_value()));

        mod.write([&](auto&, auto& ids) {
            const auto g_id = [&](const irt::component_id id) {
                return ids.graph_components.get(ids.components[id].id.graph_id)
                  .g_id;
            };

            expect(g_id(*b) == g_id(a));
            expect(g_id(*c) == g_id(a));

            // A copy shares the graph of the file, a free keeps it.
            const auto copy = ids.copy(*b);
            expect(fatal(copy.has_value()));
            expect(g_id(*copy) == g_id(a));

            const auto graphs = ids.graphs.ssize();
            ids.free(*copy);
            ids.free(*c);
            expect(eq(ids.graphs.ssize(), graphs));
            expect(ids.graphs.try_to_get(g_id(a)) != nullptr);
        });
    };

    "graph-without-file-is-owned-by-its-component"_test = [] {
        irt::modeling mod;

        mod.write([&](auto&, auto& ids) {
            const auto cell = ids.alloc_generic_component();
            const auto a    = ids.alloc_graph_component();
            auto& ga = ids.graph_components.get(ids.components[a].id.graph_id);
            make_test_graph(graph_of(ids, ga), cell, 5);

            const auto copy = ids.copy(a);
            expect(fatal(copy.has_value()));
            const auto& gc = ids.graph_components.get(
              ids.components[*copy].id.graph_id);

            expect(gc.g_id != ga.g_id);
            expect(eq(graph_of(ids, gc).nodes.ssize(), 5));
            expect(eq(ids.graphs.ssize(), 2));

            ids.free(*copy);
            expect(eq(ids.graphs.ssize(), 1));
        });
    };

    "graph-saved-in-a-read-dot-file-replaces-its-graph"_test = [] {
        irt::modeling mod;

        mod.write([&](auto& fs, auto& ids) {
            const auto r    = fs.alloc_registred("r", 0);
            const auto dir  = fs.alloc_dir(r, "d");
            const auto dot  = fs.alloc_file(dir, "net.dot",
                                            irt::file_type::dot_file);
            const auto cell = ids.alloc_generic_component();

            // The graph read from net.dot, shared by the component a.
            const auto a = ids.alloc_graph_component();
            auto& ga = ids.graph_components.get(ids.components[a].id.graph_id);
            make_test_graph(graph_of(ids, ga), cell, 8);
            graph_of(ids, ga).file = dot;

            const auto b = ids.alloc_graph_component();
            auto& gb = ids.graph_components.get(ids.components[b].id.graph_id);
            make_test_graph(graph_of(ids, gb), cell, 3);
            ids.component_file_paths[b].file = fs.alloc_file(
              dir, "net.irt", irt::file_type::component_file);

            expect(irt::assign_dot_file(fs, ids, b) == dot);
            expect(gb.g_id == ga.g_id);
            expect(eq(graph_of(ids, ga).nodes.ssize(), 3));
            expect(graph_of(ids, ga).file == dot);
            expect(eq(ids.graphs.ssize(), 1));
        });
    };

    "graph-random-type-is-refused"_test = [] {
        // The graph without dot file and the refused types are errors.
        const auto callback = std::exchange(irt::on_error_callback, nullptr);

        irt::modeling     mod;
        irt::component_id graph_id{ 0 };

        mod.write(
          [&](auto&, auto& ids) { graph_id = ids.alloc_graph_component(); });

        const auto saved = json_save_component(mod, graph_id);
        auto       text  = std::string(saved.data(), saved.size());
        const auto pos   = text.find("dot-file");
        expect(fatal(pos != std::string::npos));

        for (const auto random : { "scale-free"sv, "small-world"sv }) {
            auto old = text;
            old.replace(pos, "dot-file"sv.size(), random);
            expect(not json_load_component(mod, old).has_value()) << random;
        }

        irt::on_error_callback = callback;
    };

    "generic: a duplicated child keeps its parameters"_test = [] {
        irt::generic_component gen;
        expect(fatal(gen.grow_children(1)));

        auto&      src    = gen.alloc(irt::dynamics_type::constant);
        const auto src_id = gen.children.get_id(src);
        gen.children_parameters[get_index(src_id)].reals[0] = 42.0;
        gen.children_positions[get_index(src_id)].x         = 10.f;
        gen.children_positions[get_index(src_id)].y         = 20.f;

        // The children are full: the copy grows them.
        while (gen.children.can_alloc(1))
            gen.alloc(irt::dynamics_type::counter);

        auto* copy = gen.duplicate(src_id, 5.f, 6.f);
        expect(fatal(copy != nullptr));

        const auto copy_id = gen.children.get_id(*copy);
        const auto i       = get_index(copy_id);
        expect(copy_id != src_id);
        expect(copy->type == irt::child_type::model);
        expect(copy->id.mdl_type == irt::dynamics_type::constant);
        expect(eq(gen.children_parameters[i].reals[0], 42.0));
        expect(eq(gen.children_positions[i].x, 15.f));
        expect(eq(gen.children_positions[i].y, 26.f));
        expect(gen.children_names[i].sv() !=
               gen.children_names[get_index(src_id)].sv());

        expect(gen.duplicate(irt::child_id{ 12345 }, 0.f, 0.f) == nullptr);
    };

    "grid: four cardinal neighbors"_test = [] {
        using grid   = irt::grid_component;
        const auto r = make_grid_links(
          3, 3, grid::wrap::none, grid::port_names::cardinal,
          grid::port_names::cardinal, grid::neighborhood::four);

        expect(fatal(r.status.has_value()));
        expect(eq(r.links.size(), 24u));
        expect(r.has("1,1:N->0,1:S"));
        expect(r.has("1,1:S->2,1:N"));
        expect(r.has("1,1:W->1,0:E"));
        expect(r.has("1,1:E->1,2:W"));
        expect(r.has("0,0:E->0,1:W"));
        expect(not r.has("0,0:N->2,0:S"));
    };

    "grid: eight offset neighbors"_test = [] {
        using grid   = irt::grid_component;
        const auto r = make_grid_links(
          3, 3, grid::wrap::none, grid::port_names::offset,
          grid::port_names::offset, grid::neighborhood::eight);

        expect(fatal(r.status.has_value()));
        expect(eq(r.links.size(), 40u));
        for (const auto link :
             { "1,1:45->0,1:65", "1,1:65->2,1:45", "1,1:54->1,0:56",
               "1,1:56->1,2:54", "1,1:44->0,0:66", "1,1:46->0,2:64",
               "1,1:64->2,0:46", "1,1:66->2,2:44" })
            expect(r.has(link)) << link;
    };

    "grid: the output and input port names may differ"_test = [] {
        using grid   = irt::grid_component;
        const auto r = make_grid_links(
          3, 3, grid::wrap::none, grid::port_names::offset,
          grid::port_names::cardinal, grid::neighborhood::eight);

        expect(fatal(r.status.has_value()));
        expect(r.has("1,1:45->0,1:S"));
        expect(r.has("1,1:56->1,2:W"));
        expect(r.has("1,1:64->2,0:NE"));

        const auto single = make_grid_links(
          3, 3, grid::wrap::none, grid::port_names::single,
          grid::port_names::cardinal, grid::neighborhood::four);
        expect(single.has("1,1:out->0,1:S"));
        expect(single.has("1,1:out->1,2:W"));
    };

    "grid: a torus connects every cell to distinct neighbors"_test = [] {
        using grid       = irt::grid_component;
        const auto torus = make_grid_links(
          3, 3, grid::wrap::torus, grid::port_names::single,
          grid::port_names::single, grid::neighborhood::eight);
        expect(fatal(torus.status.has_value()));
        expect(eq(torus.links.size(), 72u));
        expect(torus.has("0,0:out->2,2:in"));

        const auto vertical = make_grid_links(
          3, 3, grid::wrap::vertical, grid::port_names::cardinal,
          grid::port_names::cardinal, grid::neighborhood::four);
        expect(vertical.has("0,0:N->2,0:S"));
        expect(not vertical.has("0,0:W->0,2:E"));

        const auto horizontal = make_grid_links(
          3, 3, grid::wrap::horizontal, grid::port_names::cardinal,
          grid::port_names::cardinal, grid::neighborhood::four);
        expect(horizontal.has("0,0:W->0,2:E"));
        expect(not horizontal.has("0,0:N->2,0:S"));
    };

    "grid: a small wrapped grid connects no cell twice"_test = [] {
        using grid     = irt::grid_component;
        const auto one = make_grid_links(
          1, 1, grid::wrap::torus, grid::port_names::single,
          grid::port_names::single, grid::neighborhood::eight);
        expect(fatal(one.status.has_value()));
        expect(one.links.empty());

        // The north and south neighbors are the same cell: a single port
        // would receive each message twice.
        const auto single = make_grid_links(
          2, 2, grid::wrap::torus, grid::port_names::single,
          grid::port_names::single, grid::neighborhood::four);
        expect(eq(single.links.size(), 8u));
        expect(std::ranges::adjacent_find(single.links) == single.links.end());

        const auto cardinal = make_grid_links(
          2, 2, grid::wrap::torus, grid::port_names::cardinal,
          grid::port_names::cardinal, grid::neighborhood::four);
        expect(eq(cardinal.links.size(), 16u));
        expect(cardinal.has("0,0:N->1,0:S"));
        expect(cardinal.has("0,0:S->1,0:N"));
    };

    "grid: hexagonal neighbors"_test = [] {
        using grid   = irt::grid_component;
        const auto r = make_grid_links(
          4, 4, grid::wrap::none, grid::port_names::cardinal,
          grid::port_names::cardinal, grid::neighborhood::six);
        expect(fatal(r.status.has_value()));

        // The odd rows are shifted half a cell to the east.
        for (const auto link :
             { "1,1:W->1,0:E", "1,1:E->1,2:W", "1,1:NW->0,1:SE",
               "1,1:NE->0,2:SW", "1,1:SW->2,1:NE", "1,1:SE->2,2:NW",
               "2,1:NW->1,0:SE", "2,1:NE->1,1:SW", "2,1:SW->3,0:NE",
               "2,1:SE->3,1:NW" })
            expect(r.has(link)) << link;
        expect(not r.has("1,1:N->0,1:S"));

        const auto torus = make_grid_links(
          4, 4, grid::wrap::torus, grid::port_names::single,
          grid::port_names::single, grid::neighborhood::six);
        expect(fatal(torus.status.has_value()));
        expect(eq(torus.links.size(), 4u * 4u * 6u));
    };

    "grid: a hexagonal grid refuses offsets and odd wrapped rows"_test = [] {
        using grid             = irt::grid_component;
        auto callback          = irt::on_error_callback;
        irt::on_error_callback = nullptr;

        const auto offsets = make_grid_links(
          4, 4, grid::wrap::none, grid::port_names::offset,
          grid::port_names::cardinal, grid::neighborhood::six);
        expect(offsets.status.has_error());

        const auto odd = make_grid_links(
          3, 4, grid::wrap::vertical, grid::port_names::single,
          grid::port_names::single, grid::neighborhood::six);
        expect(odd.status.has_error());

        const auto odd_unwrapped = make_grid_links(
          3, 4, grid::wrap::horizontal, grid::port_names::single,
          grid::port_names::single, grid::neighborhood::six);
        expect(odd_unwrapped.status.has_value());

        irt::on_error_callback = callback;
    };

    "grid: the neighbor ports a cell needs"_test = [] {
        using grid       = irt::grid_component;
        const auto names = [](const auto& v) {
            return std::vector<std::string_view>(v.begin(), v.end());
        };

        grid g;
        g.neighbors = grid::neighborhood::four;
        g.out_ports = grid::port_names::single;
        g.in_ports  = grid::port_names::cardinal;
        expect(names(g.neighbor_output_ports()) ==
               std::vector<std::string_view>{ "out" });
        expect(names(g.neighbor_input_ports()) ==
               std::vector<std::string_view>{ "S", "N", "E", "W" });

        g.neighbors = grid::neighborhood::eight;
        g.out_ports = grid::port_names::offset;
        expect(eq(g.neighbor_output_ports().size(), 8));
        expect(names(g.neighbor_output_ports()).front() == "45");

        g.neighbors = grid::neighborhood::six;
        g.in_ports  = grid::port_names::single;
        expect(names(g.neighbor_input_ports()) ==
               std::vector<std::string_view>{ "in" });
    };

    "grid: the hexagonal layout is checked"_test = [] {
        using grid = irt::grid_component;
        grid g;
        g.resize(3, 4, irt::undefined<irt::component_id>());
        expect(g.is_layout_valid());

        g.neighbors = grid::neighborhood::six;
        g.in_ports  = grid::port_names::cardinal;
        g.out_ports = grid::port_names::single;
        expect(g.is_layout_valid());

        g.wrapping = grid::wrap::torus;
        expect(not g.is_layout_valid());
        g.resize(4, 4, irt::undefined<irt::component_id>());
        expect(g.is_layout_valid());

        g.out_ports = grid::port_names::offset;
        expect(not g.is_layout_valid());
    };

    "grid: a reshape keeps the cells and the connections inside"_test = [] {
        irt::grid_component g;
        g.resize(3, 3, irt::undefined<irt::component_id>());
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 3; ++r)
                g.set_child(g.pos(r, c), irt::enum_cast<irt::component_id>(
                  10 * r + c + 1));

        const auto port = irt::enum_cast<irt::port_id>(0);
        expect(g.connect_input(port, 0, 0, port).has_value());
        expect(g.connect_input(port, 2, 1, port).has_value());
        expect(g.connect_output(port, 1, 2, port).has_value());

        const auto fill = irt::enum_cast<irt::component_id>(99);
        g.reshape(2, 4, fill);

        expect(eq(g.row(), 2) and eq(g.column(), 4));
        expect(eq(g.children().size(), 8u));
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 2; ++r)
                expect(g.children()[g.pos(r, c)] ==
                       irt::enum_cast<irt::component_id>(10 * r + c + 1));
        expect(g.children()[g.pos(0, 3)] == fill);
        expect(g.children()[g.pos(1, 3)] == fill);

        expect(eq(g.input_connections.size(), 1u));
        expect(eq(g.input_connections.begin()->row, 0));
        expect(eq(g.output_connections.size(), 1u));
    };

    "grid: the coordinates are checked against the grid size"_test = [] {
        irt::grid_component g;
        g.resize(2, 3, irt::undefined<irt::component_id>());

        expect(g.is_coord_valid(1, 2));
        expect(not g.is_coord_valid(2, 0));
        expect(not g.is_coord_valid(0, 3));
        expect(not g.is_coord_valid(-1, 0));
    };

    "grid-3x3-empty-con"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id cg_id{ 0 };

        int cell_number = 0;

        mod.write([&](auto&, auto& ids) {
            auto  c_id = ids.alloc_generic_component();
            auto& c    = ids.components[c_id];
            auto& s    = ids.generic_components.get(c.id.generic_id);
            s.alloc(irt::dynamics_type::counter);

            cg_id    = ids.alloc_grid_component();
            auto& cg = ids.components[cg_id];
            auto& g  = ids.grid_components.get(cg.id.grid_id);
            g.resize(5, 5, c_id);

            cell_number = g.cells_number();
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.tree_nodes_size().first, cell_number + 1));
        expect(eq(pj.sim.models.ssize(), cell_number));
    };

    "grid-observer-in-a-sub-component"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id grid_id{ 0 };
        irt::component_id cell_id{ 0 };

        mod.write([&](auto&, auto& ids) {
            const auto sub_id = ids.alloc_generic_component();
            auto&      sub    = ids.generic_components.get(
              ids.components[sub_id].id.generic_id);
            auto& counter = sub.alloc(irt::dynamics_type::counter);
            counter.flags = irt::child_flags::observable;
            sub.children_names[sub.children.get_id(counter)] = "counter";

            cell_id    = ids.alloc_generic_component();
            auto& cell = ids.generic_components.get(
              ids.components[cell_id].id.generic_id);
            auto& child = cell.alloc(sub_id);
            cell.children_names[cell.children.get_id(child)] = "sub";

            grid_id = ids.alloc_grid_component();
            ids.grid_components.get(ids.components[grid_id].id.grid_id)
              .resize(3, 3, cell_id);
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, grid_id));
        });

        auto* head = pj.tree_nodes.try_to_get(pj.tn_head());
        expect(fatal(head != nullptr));

        auto* first_cell = head->tree.get_child();
        expect(fatal(first_cell != nullptr));
        auto* sub = first_cell->tree.get_child();
        expect(fatal(sub != nullptr));
        const auto mdl_id = sub->get_model_id("counter");
        expect(fatal(mdl_id.has_value()));

        const auto path = pj.build_relative_path(*head, *sub, *mdl_id);
        expect(fatal(eq(path.ids.size(), 3u)));
        expect(path.ids[0].sv() == "counter");
        expect(path.ids[1].sv() == "sub");
        expect(path.ids[2].sv() == first_cell->unique_id.sv());

        irt::small_vector<irt::model_id, 9> models;
        for (auto* cell = head->tree.get_child(); cell;
             cell       = cell->tree.get_sibling()) {
            const auto [tn_id, id] = pj.get_model(*cell, path);
            expect(irt::is_defined(id));
            expect(pj.tree_nodes.get_id(*cell->tree.get_child()) == tn_id);
            expect(std::ranges::find(models, id) == models.end());
            models.emplace_back(id);
        }
        expect(eq(models.size(), 9u));

        expect(fatal(pj.grid_observers.can_alloc() or
                     pj.grid_observers.grow<3, 2>()));
        auto& grid     = pj.alloc_grid_observer();
        grid.parent_id = pj.tn_head();
        grid.compo_id  = cell_id;
        grid.tn_id     = pj.tree_nodes.get_id(*sub);
        grid.mdl_id    = *mdl_id;

        expect(mod.read([&](const auto&, const auto& ids) {
            return grid.init(pj, ids).has_value();
        }));
        expect(eq(grid.observers.ssize(), 9));
        for (const auto obs_id : grid.observers)
            expect(pj.sim.observers.exists(obs_id));

        auto value = 0.25;
        for (const auto obs_id : grid.observers) {
            auto* obs = pj.sim.observers.try_to_get(obs_id);
            expect(fatal(obs != nullptr));
            expect(obs->observe(irt::raw_sample(irt::time{}, value)) ==
                   irt::buffer_status::ok);
            value += 0.5;
        }

        grid.update(pj);
        expect(grid.auto_scale);
        const auto [lo, hi] = grid.color_range();
        expect(eq(lo, 0.25) and eq(hi, 4.25)) << lo << hi;

        grid.auto_scale                 = false;
        const auto [fixed_lo, fixed_hi] = grid.color_range();
        expect(eq(fixed_lo, static_cast<irt::real>(grid.scale_min)) and
               eq(fixed_hi, static_cast<irt::real>(grid.scale_max)));

        // A grid reduced after the build of the project: the cells out of
        // the new grid are ignored.
        mod.write([&](auto&, auto& ids) {
            ids.grid_components.get(ids.components[grid_id].id.grid_id)
              .resize(2, 2, cell_id);
        });

        expect(mod.read([&](const auto&, const auto& ids) {
            return grid.init(pj, ids).has_value();
        }));
        expect(eq(grid.observers.ssize(), 4));
        for (const auto obs_id : grid.observers)
            expect(pj.sim.observers.exists(obs_id));
        expect(not grid.hexagon);

        // The observation draws hexagons for a hexagonal grid.
        mod.write([&](auto&, auto& ids) {
            ids.grid_components.get(ids.components[grid_id].id.grid_id)
              .neighbors = irt::grid_component::neighborhood::six;
        });

        expect(mod.read([&](const auto&, const auto& ids) {
            return grid.init(pj, ids).has_value();
        }));
        expect(grid.hexagon);
    };

    "project-unique-id-path"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id grid_id{ 0 };

        mod.write([&](auto&, auto& ids) {
            const auto c_id    = ids.alloc_generic_component();
            auto&      c       = ids.components[c_id];
            auto&      gen     = ids.generic_components.get(c.id.generic_id);
            auto&      counter = gen.alloc(irt::dynamics_type::counter);
            counter.flags      = irt::child_flags::observable;
            gen.children_names[gen.children.get_id(counter)] = "counter";

            grid_id = ids.alloc_grid_component();
            ids.grid_components.get(ids.components[grid_id].id.grid_id)
              .resize(2, 2, c_id);
        });

        const auto set = [&] {
            mod.read([&](const auto& fs, const auto& ids) {
                expect(!!pj.set(ids, fs, grid_id));
            });
        };

        set();
        expect(eq(pj.observables.ssize(), 4));
        set();
        expect(eq(pj.observables.ssize(), 4));

        irt::unique_id_path path;
        pj.build_unique_id_path(pj.tn_head(), path);
        expect(fatal(eq(path.size(), 1u)));
        expect(pj.get_tn_id(path) == pj.tn_head());
        expect(pj.get_tn_id(irt::unique_id_path{}) == pj.tn_head());

        const auto* cell    = pj.tree_nodes.try_to_get(pj.tn_head())
                                ->tree.get_child()
                                ->tree.get_sibling();
        const auto  cell_id = pj.tree_nodes.get_id(*cell);
        pj.build_unique_id_path(cell_id, path);
        expect(eq(path.size(), 2u));
        expect(pj.get_tn_id(path) == cell_id);

        const auto mdl_id = cell->get_model_id("counter");
        expect(fatal(mdl_id.has_value()));
        const auto model_path = pj.build_unique_id_path(cell_id, *mdl_id);
        const auto found      = pj.get_model_path(model_path);
        expect(fatal(found.has_value()));
        expect(found->first == cell_id);
        expect(found->second == *mdl_id);
    };

    "grid-3x3-empty-con-middle"_test = [] {
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id cg_id{ 0 };

        int row = 0;
        int col = 0;

        mod.write([&](auto&, auto& ids) {
            auto  c_id = ids.alloc_generic_component();
            auto& c    = ids.components[c_id];
            auto& s    = ids.generic_components.get(c.id.generic_id);
            s.alloc(irt::dynamics_type::counter);

            cg_id    = ids.alloc_grid_component();
            auto& cg = ids.components[cg_id];
            auto& g  = ids.grid_components.get(cg.id.grid_id);
            g.resize(5, 5, irt::undefined<irt::component_id>());

            for (int i = 1; i < 4; ++i)
                for (int j = 1; j < 4; ++j)
                    g.set_child(g.pos(i, j), c_id);

            row = g.row();
            col = g.column();
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.tree_nodes_size().first, (row - 2) * (col - 2) + 1));
        expect(eq(pj.sim.models.ssize(), (row - 2) * (col - 2)));
    };

    "grid-3x3"_test = [] {
        const auto temp_path = irt::temp_directory{ "grid-33"sv };

        irt::vector<char> buffer;

        irt::modeling mod;
        irt::project  pj;

        irt::component_id c1_id{ 0 };
        irt::component_id c2_id{ 0 };
        irt::component_id c3_id{ 0 };
        irt::component_id cg_id{ 0 };

        int cell_number = 0;

        mod.write([&](auto& fs, auto& ids) {
            c1_id       = ids.alloc_generic_component();
            auto& c1    = ids.components[c1_id];
            auto& s1    = ids.generic_components.get(c1.id.generic_id);
            auto& ch1   = s1.alloc(irt::dynamics_type::counter);
            auto  p1_id = c1.get_or_add_x("in");
            expect(!!s1.connect_input(p1_id, ch1,
                                      irt::connection::port{ .model = 0 }));

            c2_id       = ids.alloc_generic_component();
            auto& c2    = ids.components[c2_id];
            auto& s2    = ids.generic_components.get(c2.id.generic_id);
            auto& ch2   = s2.alloc(irt::dynamics_type::time_func);
            auto  p2_id = c2.get_or_add_y("out");
            expect(!!s2.connect_output(p2_id, ch2,
                                       irt::connection::port{ .model = 0 }));

            c3_id      = ids.alloc_generic_component();
            auto& c3   = ids.components[c3_id];
            auto& s3   = ids.generic_components.get(c3.id.generic_id);
            auto& ch31 = s3.alloc(c2_id);
            auto& ch32 = s3.alloc(c1_id);
            expect(!!s3.connect(ch31, irt::connection::port{ .compo = p2_id },
                                ch32, irt::connection::port{ .compo = p1_id }));

            cg_id    = ids.alloc_grid_component();
            auto& cg = ids.components[cg_id];
            auto& g  = ids.grid_components.get(cg.id.grid_id);
            g.resize(5, 5, c3_id);

            {
                const auto reg_id = fs.alloc_registred("temp", 0);
                auto&      reg    = fs.registred_paths.get(reg_id);
                reg.path          = temp_path.sv();

                const auto dir_id = fs.alloc_dir(reg_id);
                auto&      dir    = fs.dir_paths.get(dir_id);
                dir.path          = "test";
                dir.parent        = fs.registred_paths.get_id(reg);

                fs.create_directories(reg_id);
                fs.create_directories(dir_id);

                const auto c1_id = fs.alloc_file(
                  dir_id, "c1.irt", irt::file_type::component_file);
                const auto c2_id = fs.alloc_file(
                  dir_id, "c2.irt", irt::file_type::component_file);
                const auto c3_id = fs.alloc_file(
                  dir_id, "c3.irt", irt::file_type::component_file);
                const auto cg_id = fs.alloc_file(
                  dir_id, "cg.irt", irt::file_type::component_file);

                ids.component_file_paths[c1_id].file = c1_id;
                ids.component_file_paths[c2_id].file = c2_id;
                ids.component_file_paths[c3_id].file = c3_id;
                ids.component_file_paths[cg_id].file = cg_id;
            }

            cell_number = g.cells_number();
        });

        mod.read([&](const auto& files, const auto& ids) {
            expect(!!mod.save(ids, files, c1_id));
            expect(!!mod.save(ids, files, c2_id));
            expect(!!mod.save(ids, files, c3_id));
            expect(!!mod.save(ids, files, cg_id));
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.tree_nodes_size().first, cell_number * 3 + 1));

        expect(eq(pj.sim.models.ssize(), cell_number * 2));

        mod.read([&](const auto& files, const auto& ids) noexcept {
            auto ret = irt::save_project(
              pj, files, ids, irt::json_pretty_print::indent_2_one_line_array);
            expect(fatal(ret.has_value()));
            buffer = std::move(*ret);
        });

        expect(buffer.size() > 0u);

        {
            irt::modeling mod;
            irt::project  pj;

            mod.write([&](auto& fs, auto&) {
                const auto reg_id = fs.alloc_registred("temp", 0);
                auto&      reg    = fs.registred_paths.get(reg_id);
                reg.path          = temp_path.sv();

                fs.create_directories(reg_id);
            });

            auto old_cb = std::exchange(irt::on_error_callback, nullptr);
            expect(!!mod.fill_components());
            std::exchange(irt::on_error_callback, old_cb);

            mod
              .read(
                [&](const auto& files, const auto& ids) noexcept {
                    expect(irt::load_project(pj, files, ids,
                                             std::span<const char>(
                                               buffer.data(), buffer.size()))
                             .has_value());
                });

            mod.write([&](auto& fs, auto&) noexcept {
                while (not fs.dir_paths.empty())
                    fs.remove_directory(
                      fs.dir_paths.get_id(*fs.dir_paths.begin()));
            });
        }
    };

    "hsm"_test = [] {
        irt::project  pj;
        irt::modeling mod;

        auto compo_id = mod.write([&](auto&, auto& ids) {
            expect(ids.hsm_components.can_alloc(1)) << fatal;
            expect(ids.can_alloc_component(1)) << fatal;

            auto  compo_id = ids.alloc_hsm_component();
            auto& compo    = ids.components[compo_id];
            auto& hsm      = ids.hsm_components.get(compo.id.hsm_id);

            expect(!!hsm.machine.set_state(
              0u, irt::hierarchical_state_machine::invalid_state_id, 1u));

            expect(!!hsm.machine.set_state(1u, 0u));
            hsm.machine.states[1u].condition.set(0b0011u, 0b0011u);
            hsm.machine.states[1u].if_transition = 2u;

            expect(!!hsm.machine.set_state(2u, 0u));
            hsm.machine.states[2u].enter_action.set_output(
              irt::hierarchical_state_machine::variable::port_0, 1.0f);

            return compo_id;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, compo_id));
        });

        pj.sim.limits.set_bound(0_t, 10_t);
        expect(!!pj.sim.srcs.prepare());
        expect(!!pj.sim.initialize());

        irt::status st;

        do {
            st = pj.sim.run();
            expect(!!st);
        } while (not pj.sim.current_time_expired());
    };

    "internal_component_io"_test = [] {
        const auto temp_path = irt::temp_directory{ "internal"sv };

        {
            irt::modeling                                                mod;
            std::array<irt::component_id, irt::internal_component_count> i_ids;

            mod
              .write(
                [&](auto& fs, auto& ids) {
                    fs.registred_paths.reserve(8);
                    fs.dir_paths.reserve(32);
                    fs.file_paths.reserve(256);

                    expect(fs.registred_paths.can_alloc(8));
                    expect(fs.dir_paths.can_alloc(32));
                    expect(fs.file_paths.can_alloc(256));

                    expect(
                      ids.can_alloc_component(irt::internal_component_count));

                    auto  reg_id = fs.alloc_registred("temp", 0);
                    auto& reg    = fs.registred_paths.get(reg_id);

                    reg.path = temp_path.sv();
                    fs.create_directories(reg_id);

                    auto dir_id = fs.alloc_dir(reg_id, "dir-temp");
                    fs.create_directories(dir_id);

                    for (int i = 0, e = irt::internal_component_count; i != e;
                         ++i) {
                        auto c_id = ids.alloc_generic_component();

                        const auto filename = irt::format_n<64>(
                          "{}.irt", irt::internal_component_names[i]);
                        auto f_id = fs.alloc_file(
                          dir_id, filename.sv(),
                          irt::file_type::component_file);

                        ids.component_file_paths[c_id].file = f_id;

                        expect(
                          ids
                            .copy(irt::enum_cast<irt::internal_component>(i),
                                  c_id)
                            .has_value());
                        i_ids[i] = c_id;
                    }
                });

            mod.read([&](const auto& files, const auto& ids) noexcept {
                {
                    for (int i = 0, e = irt::internal_component_count; i != e;
                         ++i) {
                        expect(fatal(ids.exists(i_ids[i])));
                        expect(mod.save(ids, files, i_ids[i]).has_value());
                    }
                }

                expect(eq(ids.ssize(), irt::internal_component_count));
            });
        }

        {
            irt::modeling mod;

            mod.write([&](auto& fs, auto&) {
                fs.registred_paths.reserve(8);
                fs.dir_paths.reserve(32);
                fs.file_paths.reserve(256);

                expect(fs.registred_paths.can_alloc(8));
                expect(fs.dir_paths.can_alloc(32));
                expect(fs.file_paths.can_alloc(256));

                const auto reg_id = fs.alloc_registred("temp", 0);
                auto&      reg    = fs.registred_paths.get(reg_id);
                reg.path          = temp_path.sv();
                fs.create_directories(reg_id);
                fs.browse_registreds();
            });

            auto old_cb = std::exchange(irt::on_error_callback, nullptr);
            expect(!!mod.fill_components());
            std::exchange(irt::on_error_callback, old_cb);

            mod.read([&](const auto&, const auto& ids) noexcept {
                expect(ids.ssize() >= irt::internal_component_count);
            });

            mod.write([&](auto& fs, auto&) noexcept {
                while (not fs.dir_paths.empty())
                    fs.remove_directory(
                      fs.dir_paths.get_id(*fs.dir_paths.begin()));
            });
        }
    };

    "grid-with-an-empty-cell-connects-the-right-cell"_test = [] {
        irt::modeling mod;
        irt::project  pj;
        irt::name_str target_name;

        const auto root_id = mod.write([&](auto&, auto& ids) {
            const auto cell_id = ids.alloc_generic_component();
            auto&      cell    = ids.components[cell_id];
            auto& gen_cell     = ids.generic_components.get(cell.id.generic_id);
            auto& cnt          = gen_cell.alloc(irt::dynamics_type::counter);
            auto  cell_in      = cell.get_or_add_x("in");
            expect(!!gen_cell.connect_input(
              cell_in, cnt, irt::connection::port{ .model = 0 }));

            const auto grid_id = ids.alloc_grid_component();
            auto&      grid    = ids.components[grid_id];
            auto&      g       = ids.grid_components.get(grid.id.grid_id);
            g.resize(3, 3, cell_id);
            g.set_child(g.pos(0, 0), irt::undefined<irt::component_id>());
            g.wrapping                = irt::grid_component::wrap::none;
            auto grid_in              = grid.get_or_add_x("in");
            expect(!!g.connect_input(grid_in, 2, 2, cell_in));
            target_name = g.make_unique_name_id(2, 2);

            const auto root_id = ids.alloc_generic_component();
            auto&      root    = ids.components[root_id];
            auto& gen_root     = ids.generic_components.get(root.id.generic_id);
            auto& cst          = gen_root.alloc(irt::dynamics_type::constant);
            auto& ch_grid      = gen_root.alloc(grid_id);
            expect(!!gen_root.connect(
              cst, irt::connection::port{ .model = 0 }, ch_grid,
              irt::connection::port{ .compo = grid_in }));

            return root_id;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, root_id).has_value()));
        });

        int connected_counters = 0;
        for (const auto& tn : pj.tree_nodes) {
            for (const auto& ch : tn.children) {
                if (not ch.is_model())
                    continue;

                const auto& mdl = pj.sim.models.get(ch.mdl);
                if (mdl.type != irt::dynamics_type::counter)
                    continue;

                const auto nb = get_input_connection_number(pj.sim, ch.mdl, 0);
                if (nb > 0) {
                    ++connected_counters;
                    expect(tn.unique_id == target_name);
                }
            }
        }

        expect(eq(connected_counters, 1));
    };

    "graph-observer-with-removed-nodes"_test = [] {
        irt::modeling mod;
        irt::project  pj;

        std::array<irt::graph_node_id, 4> v{};
        irt::component_id                 node_id{};

        const auto graph_id = mod.write([&](auto&, auto& ids) {
            node_id    = ids.alloc_generic_component();
            auto& node = ids.components[node_id];
            auto& gen  = ids.generic_components.get(node.id.generic_id);
            auto& cnt  = gen.alloc(irt::dynamics_type::counter);
            cnt.flags  = irt::child_flags::observable;
            gen.children_names[gen.children.get_id(cnt)] = "cnt";

            const auto graph_id = ids.alloc_graph_component();
            auto&      graph    = ids.components[graph_id];
            auto&      g        = ids.graph_components.get(graph.id.graph_id);
            expect(fatal(graph_of(ids, g).reserve(4, 0).has_value()));

            for (auto& id : v) {
                const auto ret = graph_of(ids, g).alloc_node();
                expect(fatal(ret.has_value()));
                id                      = *ret;
                graph_of(ids, g).node_components[id] = node_id;
            }

            // The observed nodes are beyond the number of nodes.
            graph_of(ids, g).nodes.free(v[0]);
            graph_of(ids, g).nodes.free(v[1]);

            return graph_id;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, graph_id).has_value()));
        });

        const irt::tree_node* observed = nullptr;
        for (const auto& tn : pj.tree_nodes)
            if (tn.unique_id.sv() == fmt::format("{}", irt::get_index(v[3])))
                observed = &tn;
        expect(fatal(observed != nullptr));

        auto mdl_id = irt::undefined<irt::model_id>();
        for (const auto& ch : observed->children)
            if (ch.is_model())
                mdl_id = ch.mdl;
        expect(fatal(irt::is_defined(mdl_id)));

        expect(fatal(pj.graph_observers.can_alloc(1) or
                     pj.graph_observers.grow<3, 2>(8)));
        auto& graph_obs     = pj.alloc_graph_observer();
        graph_obs.parent_id = pj.tn_head();
        graph_obs.tn_id     = pj.tree_nodes.get_id(*observed);
        graph_obs.mdl_id    = mdl_id;
        graph_obs.compo_id  = node_id;

        const auto generation = graph_obs.generation();
        mod.read([&](const auto&, const auto& ids) {
            expect(fatal(graph_obs.init(pj, ids).has_value()));
        });
        expect(graph_obs.generation() != generation);

        expect(fatal(graph_obs.observers.size() > irt::get_index(v[3])));
        for (const auto id : { v[2], v[3] })
            expect(irt::is_defined(graph_obs.observers[irt::get_index(id)]));
        for (const auto id : { v[0], v[1] })
            expect(irt::is_undefined(graph_obs.observers[irt::get_index(id)]));
    };

    "graph-with-a-removed-node-connects-the-right-node"_test = [] {
        irt::modeling mod;
        irt::project  pj;
        irt::name_str target_name;

        const auto root_id = mod.write([&](auto&, auto& ids) {
            const auto node_id = ids.alloc_generic_component();
            auto&      node    = ids.components[node_id];
            auto& gen_node     = ids.generic_components.get(node.id.generic_id);
            auto& cnt          = gen_node.alloc(irt::dynamics_type::counter);
            auto  node_in      = node.get_or_add_x("in");
            expect(!!gen_node.connect_input(
              node_in, cnt, irt::connection::port{ .model = 0 }));

            const auto graph_id = ids.alloc_graph_component();
            auto&      graph    = ids.components[graph_id];
            auto&      g        = ids.graph_components.get(graph.id.graph_id);
            expect(fatal(graph_of(ids, g).reserve(3, 0).has_value()));

            std::array<irt::graph_node_id, 3> v{};
            for (auto& id : v) {
                const auto ret = graph_of(ids, g).alloc_node();
                expect(fatal(ret.has_value()));
                id                      = *ret;
                graph_of(ids, g).node_components[id] = node_id;
            }
            graph_of(ids, g).nodes.free(v[0]);
            graph_of(ids, g)
              .node_components[v[2]] = irt::undefined<irt::component_id>();

            auto graph_in = graph.get_or_add_x("in");
            expect(fatal(g.connect_input(graph_in, v[1], node_in).has_value()));
            target_name = g.make_unique_name_id(v[1]);

            const auto root_id = ids.alloc_generic_component();
            auto&      root    = ids.components[root_id];
            auto& gen_root     = ids.generic_components.get(root.id.generic_id);
            auto& cst          = gen_root.alloc(irt::dynamics_type::constant);
            auto& ch_graph     = gen_root.alloc(graph_id);
            expect(!!gen_root.connect(
              cst, irt::connection::port{ .model = 0 }, ch_graph,
              irt::connection::port{ .compo = graph_in }));

            return root_id;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, root_id).has_value()));
        });

        int connected_counters = 0;
        for (const auto& tn : pj.tree_nodes) {
            for (const auto& ch : tn.children) {
                if (not ch.is_model())
                    continue;

                const auto& mdl = pj.sim.models.get(ch.mdl);
                if (mdl.type != irt::dynamics_type::counter)
                    continue;

                const auto nb = get_input_connection_number(pj.sim, ch.mdl, 0);
                if (nb > 0) {
                    ++connected_counters;
                    expect(tn.unique_id == target_name);
                }
            }
        }

        expect(eq(connected_counters, 1));
    };

    "native-sum-ports-follow-the-simulation-commands"_test = [] {
        // A: the constants 1 and 2 summed on its output port, read by two
        // counters.
        irt::modeling     mod;
        irt::project      pj;
        irt::component_id root_id{ 0 };

        mod.write([&](auto&, auto& ids) {
            const auto a_id = ids.alloc_generic_component();
            auto&      a    = ids.components[a_id];
            auto&      ga   = ids.generic_components.get(a.id.generic_id);
            const auto a_y  = a.get_or_add_y("out");
            a.y.template get<irt::port_option>(a_y) = irt::port_option::sum;
            for (const double value : { 1.0, 2.0 }) {
                auto& c = ga.alloc(irt::dynamics_type::constant);
                ga.children_parameters[ga.children.get_id(c)].set_constant(
                  value);
                expect(!!ga.connect_output(
                  a_y, c, irt::connection::port{ .model = 0 }));
            }

            root_id  = ids.alloc_generic_component();
            auto& gr = ids.generic_components.get(
              ids.components[root_id].id.generic_id);
            auto& ca = gr.alloc(a_id);
            for (int i = 0; i < 2; ++i) {
                auto& k = gr.alloc(irt::dynamics_type::counter);
                expect(!!gr.connect(ca, irt::connection::port{ .compo = a_y },
                                    k, irt::connection::port{ .model = 0 }));
            }
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, root_id).has_value()));
        });
        expect(fatal(eq(pj.sim.sum_ports.size(), 1u)));
        expect(fatal(eq(pj.sim.sum_destinations.size(), 2u)));

        // The tree node and the models of the constants, the counters.
        auto                       tn_a = irt::undefined<irt::tree_node_id>();
        std::vector<irt::model_id> constants, counters;
        for (const auto& tn : pj.tree_nodes)
            for (const auto& ch : tn.children)
                if (ch.is_model()) {
                    const auto& mdl = pj.sim.models.get(ch.mdl);
                    if (mdl.type == irt::dynamics_type::constant) {
                        tn_a = pj.tree_nodes.get_id(tn);
                        constants.push_back(ch.mdl);
                    } else if (mdl.type == irt::dynamics_type::counter) {
                        counters.push_back(ch.mdl);
                    }
                }
        expect(fatal(eq(constants.size(), 2u)));
        expect(fatal(eq(counters.size(), 2u)));

        const auto value = [&](const irt::model_id id) {
            return irt::get_dyn<irt::counter>(pj.sim.models.get(id)).last_value;
        };

        pj.sim.limits.set_bound(irt::time_domain::zero,
                                irt::time_domain::from_real(1.0));
        expect(fatal(pj.sim.initialize().has_value()));

        // The copy of the constant 1 is a new source of the sum; the constant
        // 2 disconnected from one counter leaves the sum of both counters.
        const auto one = irt::get_dyn<irt::constant>(
                           pj.sim.models.get(constants[0]))
                               .value == 1.0
                           ? constants[0]
                           : constants[1];
        const auto two = one == constants[0] ? constants[1] : constants[0];

        irt::command_queue queue;
        expect(queue.push(irt::command{
          .type = irt::command_type::copy_model,
          .data{ .copy_model{ .tn_id = tn_a, .mdl_id = one } } }));
        expect(queue.push(
          irt::command{ .type = irt::command_type::free_connection,
                        .data{ .free_connection{ .tn_id      = tn_a,
                                                 .mdl_src_id = two,
                                                 .mdl_dst_id = counters[1],
                                                 .port_src   = 0,
                                                 .port_dst   = 0 } } }));
        expect(fatal(pj.apply_commands(queue).has_value()));
        expect(eq(pj.sim.sum_ports[0].count, 3u));

        auto st = irt::status{ irt::success() };
        do {
            st = pj.sim.run();
        } while (st and not pj.sim.current_time_expired());
        expect(fatal(st.has_value()));

        expect(eq(value(counters[0]), 2.0));
        expect(eq(value(counters[1]), 2.0));
    };

    "sum-ports-connect-every-end-once"_test = [] {
        // Returns the number of qss3_sum_4, the number of connections they
        // receive and the number of counters each receiving one connection.
        const auto count = [](const irt::project& pj) {
            int         sums = 0, sum_inputs = 0, fed_counters = 0;
            const auto& sim = pj.sim;

            for (const auto& mdl : sim.models) {
                const auto id = sim.models.get_id(mdl);
                if (mdl.type == irt::dynamics_type::qss3_sum_4) {
                    ++sums;
                    for (int p = 0; p < 4; ++p)
                        sum_inputs += static_cast<int>(
                          get_input_connection_number(sim, id, p));
                } else if (mdl.type == irt::dynamics_type::counter) {
                    if (get_input_connection_number(sim, id, 0) == 1u)
                        ++fed_counters;
                }
            }

            return std::array<int, 3>{ sums, sum_inputs, fed_counters };
        };

        const auto build = [](irt::modeling& mod, irt::project& pj,
                              auto&& make_root) {
            const auto root_id = mod.write([&](auto&, auto& ids) {
                // A: two constants summed on its output port.
                const auto a_id = ids.alloc_generic_component();
                auto&      a    = ids.components[a_id];
                auto&      ga   = ids.generic_components.get(a.id.generic_id);
                auto&      c1   = ga.alloc(irt::dynamics_type::constant);
                auto&      c2   = ga.alloc(irt::dynamics_type::constant);
                const auto a_y  = a.get_or_add_y("out");
                a.y.template get<irt::port_option>(a_y) = irt::port_option::sum;
                expect(!!ga.connect_output(
                  a_y, c1, irt::connection::port{ .model = 0 }));
                expect(!!ga.connect_output(
                  a_y, c2, irt::connection::port{ .model = 0 }));

                // B: a counter on its classic input port.
                const auto b_id = ids.alloc_generic_component();
                auto&      b    = ids.components[b_id];
                auto&      gb   = ids.generic_components.get(b.id.generic_id);
                auto&      cb   = gb.alloc(irt::dynamics_type::counter);
                const auto b_x  = b.get_or_add_x("in");
                expect(!!gb.connect_input(b_x, cb,
                                          irt::connection::port{ .model = 0 }));

                // D: two counters fed by its sum input port.
                const auto d_id = ids.alloc_generic_component();
                auto&      d    = ids.components[d_id];
                auto&      gd   = ids.generic_components.get(d.id.generic_id);
                auto&      cd1  = gd.alloc(irt::dynamics_type::counter);
                auto&      cd2  = gd.alloc(irt::dynamics_type::counter);
                const auto d_x  = d.get_or_add_x("in");
                d.x.template get<irt::port_option>(d_x) = irt::port_option::sum;
                expect(!!gd.connect_input(d_x, cd1,
                                          irt::connection::port{ .model = 0 }));
                expect(!!gd.connect_input(d_x, cd2,
                                          irt::connection::port{ .model = 0 }));

                const auto root_id = ids.alloc_generic_component();
                auto&      root    = ids.components[root_id];
                auto&      gr = ids.generic_components.get(root.id.generic_id);
                make_root(gr, a_id, a_y, b_id, b_x, d_id, d_x);

                return root_id;
            });

            mod.read([&](const auto& fs, const auto& ids) {
                expect(fatal(pj.set(ids, fs, root_id).has_value()));
            });
        };

        for (const bool native : { false, true }) {
            // A.out (sum) -> B.in: one sum of the two constants feeds B.
            irt::modeling mod;
            irt::project  pj;
            pj.native_sum_ports = native;
            build(mod, pj,
                  [](auto& gr, auto a_id, auto a_y, auto b_id, auto b_x, auto,
                     auto) {
                      auto& ca = gr.alloc(a_id);
                      auto& cb = gr.alloc(b_id);
                      expect(!!gr.connect(
                        ca, irt::connection::port{ .compo = a_y }, cb,
                        irt::connection::port{ .compo = b_x }));
                  });

            const auto [sums, sum_inputs, fed] = count(pj);
            if (native) {
                expect(eq(sums, 0));
                expect(eq(pj.sim.sum_ports.size(), 1u));
                expect(eq(pj.sim.sum_inputs.size(), 2u));
                expect(eq(pj.sim.sum_destinations.size(), 1u));
            } else {
                expect(eq(sums, 1));
                expect(eq(sum_inputs, 2));
                expect(eq(fed, 1));
            }
        }

        for (const bool native : { false, true }) {
            // A.out (sum) -> two counters: the constants enter the sum once.
            irt::modeling mod;
            irt::project  pj;
            pj.native_sum_ports = native;
            build(
              mod, pj,
              [](auto& gr, auto a_id, auto a_y, auto, auto, auto, auto) {
                  auto& ca = gr.alloc(a_id);
                  auto& k1 = gr.alloc(irt::dynamics_type::counter);
                  auto& k2 = gr.alloc(irt::dynamics_type::counter);
                  expect(!!gr.connect(ca, irt::connection::port{ .compo = a_y },
                                      k1, irt::connection::port{ .model = 0 }));
                  expect(!!gr.connect(ca, irt::connection::port{ .compo = a_y },
                                      k2, irt::connection::port{ .model = 0 }));
              });

            const auto [sums, sum_inputs, fed] = count(pj);
            if (native) {
                expect(eq(sums, 0));
                expect(eq(pj.sim.sum_ports.size(), 1u));
                expect(eq(pj.sim.sum_inputs.size(), 2u));
                expect(eq(pj.sim.sum_destinations.size(), 2u));
            } else {
                expect(eq(sums, 1));
                expect(eq(sum_inputs, 2));
                expect(eq(fed, 2));
            }
        }

        for (const bool native : { false, true }) {
            // Two constants -> D.in (sum): the sum feeds both counters of D.
            irt::modeling mod;
            irt::project  pj;
            pj.native_sum_ports = native;
            build(mod, pj,
                  [](auto& gr, auto, auto, auto, auto, auto d_id, auto d_x) {
                      auto& k1 = gr.alloc(irt::dynamics_type::constant);
                      auto& k2 = gr.alloc(irt::dynamics_type::constant);
                      auto& cd = gr.alloc(d_id);
                      expect(!!gr.connect(
                        k1, irt::connection::port{ .model = 0 }, cd,
                        irt::connection::port{ .compo = d_x }));
                      expect(!!gr.connect(
                        k2, irt::connection::port{ .model = 0 }, cd,
                        irt::connection::port{ .compo = d_x }));
                  });

            const auto [sums, sum_inputs, fed] = count(pj);
            if (native) {
                // One sum port for both counters, fed by the two constants.
                expect(eq(sums, 0));
                expect(eq(pj.sim.sum_ports.size(), 1u));
                expect(eq(pj.sim.sum_inputs.size(), 2u));
                expect(eq(pj.sim.sum_destinations.size(), 2u));
            } else {
                expect(eq(sums, 1));
                expect(eq(sum_inputs, 2));
                expect(eq(fed, 2));
            }
        }
    };

    "freed-child-component-skips-its-connections"_test = [] {
        irt::modeling mod;
        irt::project  pj;

        const auto root_id = mod.write([&](auto&, auto& ids) {
            // B: a counter behind an input port, freed below.
            const auto b_id = ids.alloc_generic_component();
            auto&      b    = ids.components[b_id];
            auto&      gb   = ids.generic_components.get(b.id.generic_id);
            auto&      cb   = gb.alloc(irt::dynamics_type::counter);
            const auto b_x  = b.get_or_add_x("in");
            expect(
              !!gb.connect_input(b_x, cb, irt::connection::port{ .model = 0 }));

            // C: forwards its input port to a B child.
            const auto c_id = ids.alloc_generic_component();
            auto&      c    = ids.components[c_id];
            auto&      gc   = ids.generic_components.get(c.id.generic_id);
            auto&      cc   = gc.alloc(b_id);
            const auto c_x  = c.get_or_add_x("in");
            expect(!!gc.connect_input(c_x, cc,
                                      irt::connection::port{ .compo = b_x }));

            const auto root_id = ids.alloc_generic_component();
            auto&      root    = ids.components[root_id];
            auto&      gr      = ids.generic_components.get(root.id.generic_id);
            auto&      k       = gr.alloc(irt::dynamics_type::constant);
            auto&      cnt     = gr.alloc(irt::dynamics_type::counter);
            auto&      rb      = gr.alloc(b_id);
            auto&      rc      = gr.alloc(c_id);
            expect(!!gr.connect(k, irt::connection::port{ .model = 0 }, cnt,
                                irt::connection::port{ .model = 0 }));
            expect(!!gr.connect(k, irt::connection::port{ .model = 0 }, rb,
                                irt::connection::port{ .compo = b_x }));
            expect(!!gr.connect(k, irt::connection::port{ .model = 0 }, rc,
                                irt::connection::port{ .compo = c_x }));

            ids.free(b_id);

            return root_id;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, root_id).has_value()));
        });

        int counters = 0;
        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::counter) {
                ++counters;
                expect(eq(get_input_connection_number(
                            pj.sim, pj.sim.models.get_id(mdl), 0),
                          1u));
            }
        }

        expect(eq(counters, 1));
    };

    "grid-3x3-constant-model-init-port-all"_test = [] {
        irt::vector<char> buffer;

        irt::modeling mod;
        irt::project  pj;

        irt::i32 cell_number = 0;

        const auto cg_id = mod.write([&](auto&, auto& ids) noexcept {
            auto  c1_id = ids.alloc_generic_component();
            auto& c1    = ids.components[c1_id];
            auto& s1    = ids.generic_components.get(c1.id.generic_id);
            auto& ch1   = s1.alloc(irt::dynamics_type::counter);

            auto p1_id = c1.get_or_add_x("in");
            expect(!!s1.connect_input(p1_id, ch1,
                                      irt::connection::port{ .model = 0 }));

            auto  c2_id = ids.alloc_generic_component();
            auto& c2    = ids.components[c2_id];
            auto& s2    = ids.generic_components.get(c2.id.generic_id);
            auto& ch2   = s2.alloc(irt::dynamics_type::time_func);
            auto  p2_id = c2.get_or_add_y("out");
            expect(!!s2.connect_output(p2_id, ch2,
                                       irt::connection::port{ .model = 0 }));

            auto  c3_id  = ids.alloc_generic_component();
            auto& c3     = ids.components[c3_id];
            auto& s3     = ids.generic_components.get(c3.id.generic_id);
            auto& ch3    = s3.alloc(c2_id);
            auto& ch4    = s3.alloc(c1_id);
            auto& ch5    = s3.alloc(irt::dynamics_type::constant);
            auto  p31_id = c3.get_or_add_x("in");
            auto  p32_id = c3.get_or_add_y("out");

            const auto ch5_id  = s3.children.get_id(ch5);
            const auto ch5_idx = get_index(ch5_id);
            auto&      p       = s3.children_parameters[ch5_idx];
            p.reals[0]         = 0.0;
            p.reals[1]         = 0.0;
            p.integers[0]      = ordinal(
              irt::constant::init_type::incoming_component_all);
            p.integers[1] = 0;

            expect(!!s3.connect(ch3, irt::connection::port{ .compo = p2_id },
                                ch4, irt::connection::port{ .compo = p1_id }));
            expect(!!s3.connect_input(p31_id, ch4,
                                      irt::connection::port{ .compo = p1_id }));
            expect(!!s3.connect_output(
              p32_id, ch3, irt::connection::port{ .compo = p2_id }));

            auto  cg_id = ids.alloc_grid_component();
            auto& cg    = ids.components[cg_id];
            auto& g     = ids.grid_components.get(cg.id.grid_id);
            g.resize(5, 5, c3_id);
            g.wrapping            = irt::grid_component::wrap::none;
            g.in_ports            = irt::grid_component::port_names::single;
            g.out_ports           = irt::grid_component::port_names::single;
            g.neighbors           = irt::grid_component::neighborhood::four;

            cell_number = g.cells_number();

            return cg_id;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.tree_nodes_size().first, cell_number * 3 + 1));
        expect(eq(pj.sim.models.ssize(), cell_number * 3));

        int         nb_constant_model = 0;
        irt::model* cst_mdl           = nullptr;
        while (pj.sim.models.next(cst_mdl)) {
            if (cst_mdl->type == irt::dynamics_type::constant) {
                ++nb_constant_model;
                auto& dyn = irt::get_dyn<irt::constant>(*cst_mdl);
                expect(eq(
                  ordinal(dyn.type),
                  ordinal(irt::constant::init_type::incoming_component_all)));
                expect(eq(dyn.port, 0u));
                expect(eq(dyn.value, 1.0));
            }
        }

        expect(eq(nb_constant_model, cell_number));
    };

    "grid-3x3-constant-model-init-port-n"_test = [] {
        irt::vector<char> buffer;

        {
            irt::modeling mod;
            irt::project  pj;
            irt::i32      cell_number = 0;

            const auto cg_id = mod.write([&](auto&, auto& ids) {
                auto  compo_counter_id = ids.alloc_generic_component();
                auto& compo_counter    = ids.components[compo_counter_id];
                auto& gen_counter      = ids.generic_components.get(
                  compo_counter.id.generic_id);
                auto& child_counter = gen_counter.alloc(
                  irt::dynamics_type::counter);
                auto compo_counter_in = compo_counter.get_or_add_x("in");
                expect(!!gen_counter.connect_input(
                  compo_counter_in, child_counter,
                  irt::connection::port{ .model = 0 }));

                auto  compo_timef_id = ids.alloc_generic_component();
                auto& compo_timef    = ids.components[compo_timef_id];
                auto& gen_timef      = ids.generic_components.get(
                  compo_timef.id.generic_id);
                auto& child_timef = gen_timef.alloc(
                  irt::dynamics_type::time_func);
                auto compo_timef_out = compo_timef.get_or_add_y("out");
                expect(!!gen_timef.connect_output(
                  compo_timef_out, child_timef,
                  irt::connection::port{ .model = 0 }));

                auto  c3_id  = ids.alloc_generic_component();
                auto& c3     = ids.components[c3_id];
                auto& s3     = ids.generic_components.get(c3.id.generic_id);
                auto& ch3    = s3.alloc(compo_timef_id);
                auto& ch4    = s3.alloc(compo_counter_id);
                auto& ch5    = s3.alloc(irt::dynamics_type::constant);
                auto  p31_id = c3.get_or_add_x("in");
                auto  p32_id = c3.get_or_add_y("out");

                // auto& mdl          = mod.models.get(ch5.id.mdl_id);
                // auto& dyn          = irt::get_dyn<irt::constant>(mdl);
                // dyn.default_offset = 0;
                // dyn.type           =
                // irt::constant::init_type::incoming_component_n; dyn.port =
                // ordinal(p31_id);

                const auto ch5_id = s3.children.get_id(ch5);
                auto&      p_ch5  = s3.children_parameters[ch5_id];
                p_ch5.reals[0]    = 0.0;
                p_ch5.integers[0] = ordinal(
                  irt::constant::init_type::incoming_component_n);
                p_ch5.integers[1] = ordinal(p31_id);

                expect(!!s3.connect(
                  ch3, irt::connection::port{ .compo = compo_timef_out }, ch4,
                  irt::connection::port{ .compo = compo_counter_in }));

                expect(!!s3.connect_input(
                  p31_id, ch4,
                  irt::connection::port{ .compo = compo_counter_in }));
                expect(!!s3.connect_output(
                  p32_id, ch3,
                  irt::connection::port{ .compo = compo_timef_out }));

                auto  cg_id = ids.alloc_grid_component();
                auto& cg    = ids.components[cg_id];
                auto& g     = ids.grid_components.get(cg.id.grid_id);
                g.resize(5, 5, c3_id);
                g.in_ports  = irt::grid_component::port_names::single;
                g.out_ports = irt::grid_component::port_names::single;

                cell_number = g.cells_number();

                return cg_id;
            });

            mod.read([&](const auto& fs, const auto& ids) {
                expect(!!pj.set(ids, fs, cg_id));
            });

            expect(eq(pj.tree_nodes_size().first, cell_number * 3 + 1));
            expect(eq(pj.sim.models.ssize(), cell_number * 3));

            int         nb_constant_model = 0;
            irt::model* cst_mdl           = nullptr;
            while (pj.sim.models.next(cst_mdl)) {
                if (cst_mdl->type == irt::dynamics_type::constant) {
                    ++nb_constant_model;
                    auto& dyn = irt::get_dyn<irt::constant>(*cst_mdl);
                    expect(eq(dyn.value, 1.0));
                    expect(eq(
                      ordinal(dyn.type),
                      ordinal(irt::constant::init_type::incoming_component_n)));
                }
            }

            expect(eq(nb_constant_model, cell_number));
        }
    };

    "grid-3x3-constant-model-init-port-empty"_test = [] {
        auto old_error_callback = std::exchange(irt::on_error_callback,
                                                nullptr);

        irt::modeling mod;
        irt::project  pj;

        const auto cg_id = mod.write([&](auto&, auto& ids) {
            auto  c1_id = ids.alloc_generic_component();
            auto& c1    = ids.components[c1_id];
            auto& s1    = ids.generic_components.get(c1.id.generic_id);
            auto& ch1   = s1.alloc(irt::dynamics_type::counter);
            auto  p1_id = c1.get_or_add_x("in");
            expect(!!s1.connect_input(p1_id, ch1,
                                      irt::connection::port{ .model = 0 }));

            auto  c2_id = ids.alloc_generic_component();
            auto& c2    = ids.components[c2_id];
            auto& s2    = ids.generic_components.get(c2.id.generic_id);
            auto& ch2   = s2.alloc(irt::dynamics_type::time_func);
            auto  p2_id = c2.get_or_add_y("out");
            expect(!!s2.connect_output(p2_id, ch2,
                                       irt::connection::port{ .model = 0 }));

            auto  c3_id = ids.alloc_generic_component();
            auto& c3    = ids.components[c3_id];
            auto& s3    = ids.generic_components.get(c3.id.generic_id);
            auto& ch3   = s3.alloc(c2_id);
            auto& ch4   = s3.alloc(c1_id);
            auto& ch5   = s3.alloc(irt::dynamics_type::constant);

            const auto ch5_id = s3.children.get_id(ch5);
            auto&      p_ch5  = s3.children_parameters[ch5_id];

            p_ch5.reals[0]    = 0.0;
            p_ch5.integers[0] = ordinal(
              irt::constant::init_type::incoming_component_n);
            p_ch5.integers[1] = 17; // Impossible port

            expect(!!s3.connect(ch3, irt::connection::port{ .compo = p2_id },
                                ch4, irt::connection::port{ .compo = p1_id }));

            auto  cg_id = ids.alloc_grid_component();
            auto& cg    = ids.components[cg_id];
            auto& g     = ids.grid_components.get(cg.id.grid_id);
            g.resize(5, 5, c3_id);

            return cg_id;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(pj.set(ids, fs, cg_id).has_error()); /* Fail to build the
                                 project since the constant models can not be
                                 initialized with dyn.port equals to 17. */
        });

        irt::on_error_callback = old_error_callback;
    };

    "grid-5x5-4-neighbors-input-port-type"_test = [] {
        irt::vector<char> buffer;

        /* The component in a 5x5 grid:
         +-----------------------------+
         |component                    |
         |                             |
         |   +---------+ +--------+    |
         +-->| counter | |constant| -->|
         |   +---------+ +--------+    |
         |in                        out|
         |                             |
         +-----------------------------+
          */

        irt::modeling mod;
        irt::project  pj;
        irt::i32      cell_number = 0;

        const auto cg_id = mod.write([&](auto&, auto& ids) {
            auto  compo_id = ids.alloc_generic_component();
            auto& compo    = ids.components[compo_id];
            auto& gen      = ids.generic_components.get(compo.id.generic_id);

            auto& ch_ct  = gen.alloc(irt::dynamics_type::counter);
            auto& ch_cst = gen.alloc(irt::dynamics_type::constant);

            auto p_in  = compo.get_or_add_x("in");
            auto p_out = compo.get_or_add_y("out");

            // Switches the counter component input port from @a classic to
            // @a sums. This change will add @a dynamics_type::qss3_sum4 and
            // connections.

            compo.x.template get<irt::port_option>(
              p_in) = irt::port_option::sum;

            expect(compo.x.template get<irt::port_option>(p_in) ==
                   irt::port_option::sum);

            expect(
              gen
                .connect_input(p_in, ch_ct, irt::connection::port{ .model = 0 })
                .has_value());

            expect(gen
                     .connect_output(p_out, ch_cst,
                                     irt::connection::port{ .model = 0 })
                     .has_value());

            auto  cg_id = ids.alloc_grid_component();
            auto& cg    = ids.components[cg_id];
            auto& g     = ids.grid_components.get(cg.id.grid_id);
            g.resize(5, 5, compo_id);
            g.in_ports            = irt::grid_component::port_names::single;
            g.out_ports           = irt::grid_component::port_names::single;
            g.neighbors           = irt::grid_component::neighborhood::four;
            cell_number           = g.cells_number();

            return cg_id;
        });

        pj.native_sum_ports = false;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        int nb_sum_model      = 0;
        int nb_counter_model  = 0;
        int nb_constant_model = 0;
        int nb_unknown_model  = 0;

        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::constant)
                ++nb_constant_model;
            else if (mdl.type == irt::dynamics_type::counter)
                ++nb_counter_model;
            else if (mdl.type == irt::dynamics_type::qss3_sum_4)
                ++nb_sum_model;
            else
                ++nb_unknown_model;
        }

        // A sum model takes the four neighbors of a cell.
        expect(eq(nb_sum_model, cell_number));
        expect(eq(nb_counter_model, cell_number));
        expect(eq(nb_constant_model, cell_number));
        expect(eq(nb_unknown_model, 0));

        // A sum port of the simulation for the counter of each cell, fed by
        // its neighbours: 4 in the middle, 3 on the borders, 2 in the corners.
        irt::project native;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!native.set(ids, fs, cg_id));
        });

        expect(eq(native.sim.models.ssize(), 2 * cell_number));
        expect(eq(native.sim.sum_ports.ssize(), cell_number));
        expect(eq(native.sim.sum_inputs.size(), 9u * 4u + 12u * 3u + 4u * 2u));
    };

    "sum port: the smallest chain of sum models"_test = [] {
        for (int n = 1; n <= 10; ++n) {
            for (const bool native : { false, true }) {
                irt::modeling mod;
                irt::project  pj;
                pj.native_sum_ports = native;

                const auto root_id = mod.write([&](auto&, auto& ids) {
                    const auto c_id = ids.alloc_generic_component();
                    auto&      c    = ids.components[c_id];
                    auto& c_gen = ids.generic_components.get(c.id.generic_id);
                    auto& cnt   = c_gen.alloc(irt::dynamics_type::counter);
                    const auto p_in = c.get_or_add_x("in");
                    c.x.template get<irt::port_option>(
                      p_in) = irt::port_option::sum;
                    expect(c_gen.connect_input(p_in, cnt, { .model = 0 })
                             .has_value());

                    const auto root_id = ids.alloc_generic_component();
                    auto&      root    = ids.components[root_id];
                    auto& gen = ids.generic_components.get(root.id.generic_id);
                    auto& child = gen.alloc(c_id);

                    for (int i = 0; i < n; ++i) {
                        auto& k = gen.alloc(irt::dynamics_type::constant);
                        gen.children_parameters[gen.children.get_id(k)]
                          .set_constant(static_cast<irt::real>(i + 1), 0.0);
                        expect(gen
                                 .connect(k, { .model = 0 }, child,
                                          { .compo = p_in })
                                 .has_value());
                    }

                    return root_id;
                });

                mod.read([&](const auto& fs, const auto& ids) {
                    expect(fatal(pj.set(ids, fs, root_id).has_value()));
                });

                auto sums = 0;
                for (const auto& mdl : pj.sim.models)
                    if (mdl.type == irt::dynamics_type::qss3_sum_4)
                        ++sums;

                const auto expected_sums = native
                                             ? 0
                                             : (n <= 4 ? 1 : (n - 2) / 3 + 1);
                expect(eq(sums, expected_sums)) << "sources:" << n;

                pj.sim.limits.set_bound(0_t, 1_t);
                expect(fatal(pj.simulation_init(mod).has_value()));
                do {
                    expect(fatal(pj.sim.run().has_value()));
                } while (not pj.sim.current_time_expired());

                auto total = irt::real{ 0 };
                for (const auto& mdl : pj.sim.models)
                    if (mdl.type == irt::dynamics_type::qss3_sum_4)
                        total = std::max(
                          total, irt::get_dyn<irt::qss3_sum_4>(mdl)
                                   .observation(pj.sim.current_time(), 0.0_t)
                                   .value);

                const auto expected = static_cast<irt::real>(n * (n + 1)) / 2;

                if (native) {
                    // The sources send in the same step: the counter receives
                    // their sum once.
                    for (const auto& mdl : pj.sim.models) {
                        if (mdl.type == irt::dynamics_type::counter) {
                            const auto& cnt = irt::get_dyn<irt::counter>(mdl);
                            expect(eq(cnt.event_number, irt::i64{ 1 }))
                              << "sources:" << n;
                            expect(eq(cnt.last_value, expected))
                              << "sources:" << n;
                        }
                    }
                } else {
                    expect(eq(total, expected)) << "sources:" << n;
                }
            }
        }
    };

    "grid-5x5-8-neighbors-input-port-type"_test = [] {
        irt::vector<char> buffer;

        /* The component in a 5x5 grid:
         +-----------------------------+
         |component                    |
         |                             |
         |   +---------+ +--------+    |
         +-->| counter | |constant| -->|
         |   +---------+ +--------+    |
         |in                        out|
         |                             |
         +-----------------------------+
          */

        irt::modeling mod;
        irt::project  pj;
        irt::i32      cell_number = 0;

        const auto cg_id = mod.write([&](auto&, auto& ids) {
            auto  compo_id = ids.alloc_generic_component();
            auto& compo    = ids.components[compo_id];
            auto& gen      = ids.generic_components.get(compo.id.generic_id);

            auto& ch_ct  = gen.alloc(irt::dynamics_type::counter);
            auto& ch_cst = gen.alloc(irt::dynamics_type::constant);

            auto p_in  = compo.get_or_add_x("in");
            auto p_out = compo.get_or_add_y("out");

            // Switches the counter component input port from @a classic to
            // @a sums. This change will add @a dynamics_type::qss3_sum4 and
            // connections.

            compo.x.template get<irt::port_option>(
              p_in) = irt::port_option::sum;

            expect(compo.x.template get<irt::port_option>(p_in) ==
                   irt::port_option::sum);

            expect(
              gen
                .connect_input(p_in, ch_ct, irt::connection::port{ .model = 0 })
                .has_value());

            expect(gen
                     .connect_output(p_out, ch_cst,
                                     irt::connection::port{ .model = 0 })
                     .has_value());

            auto  cg_id = ids.alloc_grid_component();
            auto& cg    = ids.components[cg_id];
            auto& g     = ids.grid_components.get(cg.id.grid_id);
            g.resize(5, 5, compo_id);
            g.in_ports            = irt::grid_component::port_names::single;
            g.out_ports           = irt::grid_component::port_names::single;
            g.neighbors           = irt::grid_component::neighborhood::eight;
            cell_number           = g.cells_number();

            return cg_id;
        });

        pj.native_sum_ports = false;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        int nb_sum_model      = 0;
        int nb_counter_model  = 0;
        int nb_constant_model = 0;
        int nb_unknown_model  = 0;

        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::constant)
                ++nb_constant_model;
            else if (mdl.type == irt::dynamics_type::counter)
                ++nb_counter_model;
            else if (mdl.type == irt::dynamics_type::qss3_sum_4)
                ++nb_sum_model;
            else
                ++nb_unknown_model;
        }

        // The 3x3 in the 5x5 need two sum models.

        expect(eq(nb_sum_model, 1 * 4 + 2 * 12 + 2 * 9 + 9));
        expect(eq(nb_counter_model, cell_number));
        expect(eq(nb_constant_model, cell_number));
        expect(eq(nb_unknown_model, 0));
    };

    "grid-5x5-8-neighbors-input-port-type-connetion-pack"_test = [] {
        irt::vector<char> buffer;

        /* The component in a 5x5 grid:
         +-----------------------------+
         |component                    |
         |                             |
         |   +---------+ +--------+    |
         +-->| counter | |constant| -->|
         |   +---------+ +--------+    |
         |in                        out|
         |                             |
         +-----------------------------+
          */

        {
            irt::modeling     mod;
            irt::project      pj;
            irt::component_id cg_id{ 0 };
            irt::port_id      cg_output_port_id{ 0 };
            irt::port_id      p_out{ 0 };
            irt::component_id compo_id{ 0 };
            irt::child_id     counter_child_id{ 0 };

            const auto root_id = mod.write([&](auto&, auto& ids) {
                compo_id    = ids.alloc_generic_component();
                auto& compo = ids.components[compo_id];
                auto& gen   = ids.generic_components.get(compo.id.generic_id);

                auto& ch_ct  = gen.alloc(irt::dynamics_type::counter);
                auto& ch_cst = gen.alloc(irt::dynamics_type::constant);

                auto p_in = compo.get_or_add_x("in");
                p_out     = compo.get_or_add_y("out");

                expect(gen
                         .connect_input(p_in, ch_ct,
                                        irt::connection::port{ .model = 0 })
                         .has_value());

                expect(gen
                         .connect_output(p_out, ch_cst,
                                         irt::connection::port{ .model = 0 })
                         .has_value());

                cg_id    = ids.alloc_grid_component();
                auto& cg = ids.components[cg_id];
                auto& g  = ids.grid_components.get(cg.id.grid_id);
                g.resize(5, 5, compo_id);
                g.in_ports            = irt::grid_component::port_names::single;
                g.out_ports           = irt::grid_component::port_names::single;
                g.neighbors           = irt::grid_component::neighborhood::four;
                cg_output_port_id     = cg.get_or_add_y("out");

                expect(
                  g.connect_output(cg_output_port_id, 3, 3, p_out).has_value());

                auto  root_id  = ids.alloc_generic_component();
                auto& root     = ids.components[root_id];
                auto& root_gen = ids.generic_components.get(root.id.generic_id);

                auto& grid_child    = root_gen.alloc(cg_id);
                auto& counter_child = root_gen.alloc(
                  irt::dynamics_type::counter);
                counter_child_id = root_gen.children.get_id(counter_child);

                expect(root_gen
                         .connect(
                           grid_child,
                           irt::connection::port{ .compo = cg_output_port_id },
                           counter_child, irt::connection::port{ .model = 0 })
                         .has_value());

                return root_id;
            });

            mod.read([&](const auto& fs, const auto& ids) {
                expect(!!pj.set(ids, fs, root_id));
            });

            int nb_sum_model      = 0;
            int nb_counter_model  = 0;
            int nb_constant_model = 0;
            int nb_unknown_model  = 0;

            for (const auto& mdl : pj.sim.models) {
                if (mdl.type == irt::dynamics_type::constant)
                    ++nb_constant_model;
                else if (mdl.type == irt::dynamics_type::counter)
                    ++nb_counter_model;
                else if (mdl.type == irt::dynamics_type::qss3_sum_4)
                    ++nb_sum_model;
                else
                    ++nb_unknown_model;
            }

            expect(eq(nb_sum_model, 0));
            expect(eq(nb_counter_model, 5 * 5 + 1));
            expect(eq(nb_constant_model, 5 * 5));
            expect(eq(nb_unknown_model, 0));
            expect(eq(get_connection_number(pj.sim),
                      9u * 4u      // The 3x3 center models with 4 connections
                        + 4u * 2u  // The 4 corner models with 2 connections
                        + 12u * 3u // The 12 border models with 3 connections
                        + 1u // The connection from component (3, 3) in grid
                             // to root counter model.
                      ));

            // We replace the output-connection in grid with a
            // connection-pack.

            mod.write([&](auto&, auto& ids) {
                auto& cg = ids.components[cg_id];
                auto& g  = ids.grid_components.get(cg.id.grid_id);

                g.output_connections.clear();

                cg.output_connection_pack.push_back(
                  irt::connection_pack{ .parent_port     = cg_output_port_id,
                                        .child_port      = p_out,
                                        .child_port_name = {},
                                        .child_component = compo_id });
            });

            pj.native_sum_ports = false;
            mod.read([&](const auto& fs, const auto& ids) {
                expect(!!pj.set(ids, fs, root_id));
            });

            nb_sum_model      = 0;
            nb_counter_model  = 0;
            nb_constant_model = 0;
            nb_unknown_model  = 0;

            for (const auto& mdl : pj.sim.models) {
                if (mdl.type == irt::dynamics_type::constant)
                    ++nb_constant_model;
                else if (mdl.type == irt::dynamics_type::counter)
                    ++nb_counter_model;
                else if (mdl.type == irt::dynamics_type::qss3_sum_4)
                    ++nb_sum_model;
                else
                    ++nb_unknown_model;
            }

            expect(eq(nb_sum_model, 0));
            expect(eq(nb_counter_model, 5 * 5 + 1));
            expect(eq(nb_constant_model, 5 * 5));
            expect(eq(nb_unknown_model, 0));
            expect(eq(get_connection_number(pj.sim),
                      9u * 4u      // The 3x3 center models with 4 connections
                        + 4u * 2u  // The 4 corner models with 2 connections
                        + 12u * 3u // The 12 border models with 3 connections
                        + 25u      // The connection-pack.
                      ));

            mod.read([&](const auto&, const auto& ids) noexcept {
                expect(eq(get_input_connection_number(
                            pj.sim,
                            pj.tree_nodes.try_to_get(pj.tn_head())
                              ->children[counter_child_id]
                              .mdl,
                            0),
                          25u));

                auto& cg = ids.components[cg_id];

                // We replace the @c port_option::classic component output port
                // to a @c port_option::sum.
                expect(cg.y.template get<irt::port_option>(cg_output_port_id) ==
                       irt::port_option::classic);
            });

            mod.write([&](auto&, auto& ids) noexcept {
                auto& cg = ids.components[cg_id];

                expect(cg.y.template get<irt::port_option>(cg_output_port_id) ==
                       irt::port_option::classic);

                cg.y.template get<irt::port_option>(
                  cg_output_port_id) = irt::port_option::sum;

                expect(cg.y.template get<irt::port_option>(cg_output_port_id) ==
                       irt::port_option::sum);
            });

            pj.native_sum_ports = false;
            mod.read([&](const auto& fs, const auto& ids) {
                expect(!!pj.set(ids, fs, root_id));
            });

            nb_sum_model      = 0;
            nb_counter_model  = 0;
            nb_constant_model = 0;
            nb_unknown_model  = 0;

            for (const auto& mdl : pj.sim.models) {
                if (mdl.type == irt::dynamics_type::constant)
                    ++nb_constant_model;
                else if (mdl.type == irt::dynamics_type::counter)
                    ++nb_counter_model;
                else if (mdl.type == irt::dynamics_type::qss3_sum_4)
                    ++nb_sum_model;
                else
                    ++nb_unknown_model;
            }

            // A chain of sum models: the last one takes four sources, the
            // others three sources and the next one.
            expect(eq(nb_sum_model, (25 - 2) / 3 + 1));
            expect(eq(nb_counter_model, 5 * 5 + 1));
            expect(eq(nb_constant_model, 5 * 5));
            expect(eq(nb_unknown_model, 0));
            expect(eq(get_connection_number(pj.sim),
                      9u * 4u      // The 3x3 center models with 4 connections
                        + 4u * 2u  // The 4 corner models with 2 connections
                        + 12u * 3u // The 12 border models with 3 connections
                        + 25u      // The connection-pack.
                        + (25u - 2u) / 3u + 1u // The 8 sum models
                      ));

            expect(eq(get_input_connection_number(
                        pj.sim,
                        pj.tree_nodes.try_to_get(pj.tn_head())
                          ->children[counter_child_id]
                          .mdl,
                        0),
                      1u));

            // A sum port of the simulation: the 25 constants and the counter.
            pj.native_sum_ports = true;
            mod.read([&](const auto& fs, const auto& ids) {
                expect(!!pj.set(ids, fs, root_id));
            });

            expect(eq(pj.sim.models.ssize(), 5 * 5 * 2 + 1));
            expect(eq(pj.sim.sum_ports.size(), 1u));
            expect(eq(pj.sim.sum_inputs.size(), 25u));
            expect(eq(pj.sim.sum_destinations.size(), 1u));
            expect(eq(get_connection_number(pj.sim),
                      9u * 4u + 4u * 2u + 12u * 3u + 25u));
        }
    };

    "graph-dot-m-n-ports"_test = [] {
        //         component
        //      +----------------+
        //      | +----+  +----+ |
        //    m | |cnt |  | cst| |m
        //    --+>|    |  |    +-+>
        //      | +----+  +----+ |
        //      |                |
        //    n | +----+  +----+ |n
        //    --+>|cnt |  | cst+-+>
        //      | |    |  |    | |
        //      | +----+  +----+ |
        //      +----------------+

        irt::modeling     mod;
        irt::project      pj;
        irt::component_id cg_id{ 0 };
        irt::component_id compo_id{ 0 };

        mod.write([&](auto&, auto& ids) {
            compo_id    = ids.alloc_generic_component();
            auto& compo = ids.components[compo_id];
            auto& gen   = ids.generic_components.get(compo.id.generic_id);

            auto& ch_m_ct  = gen.alloc(irt::dynamics_type::counter);
            auto& ch_m_cst = gen.alloc(irt::dynamics_type::constant);
            auto& ch_n_ct  = gen.alloc(irt::dynamics_type::counter);
            auto& ch_n_cst = gen.alloc(irt::dynamics_type::constant);

            auto p_m_in  = compo.get_or_add_x("m");
            auto p_m_out = compo.get_or_add_y("m");
            auto p_n_in  = compo.get_or_add_x("n");
            auto p_n_out = compo.get_or_add_y("n");

            expect(gen
                     .connect_input(p_m_in, ch_m_ct,
                                    irt::connection::port{ .model = 0 })
                     .has_value());
            expect(gen
                     .connect_input(p_n_in, ch_n_ct,
                                    irt::connection::port{ .model = 0 })
                     .has_value());

            expect(gen
                     .connect_output(p_m_out, ch_m_cst,
                                     irt::connection::port{ .model = 0 })
                     .has_value());
            expect(gen
                     .connect_output(p_n_out, ch_n_cst,
                                     irt::connection::port{ .model = 0 })
                     .has_value());

            cg_id = ids.alloc_graph_component();
        });

        const std::string_view buf = R"(digraph D {
            A
            B
            C
            A -- B
            B -- C
            C -- A
        })";

        auto ret = irt_parse_dot_buffer(mod, buf);
        expect(ret.has_value() >> fatal);

        expect(eq(ret->nodes.size(), 3u));

        const auto table = ret->make_toc();
        expect(eq(table.ssize(), 3));

        expect(table.get("A"sv) >> fatal);
        expect(table.get("B"sv) >> fatal);
        expect(table.get("C"sv) >> fatal);

        irt::u32 edge_size{ 0 };

        mod.write([&](auto&, auto& ids) {
            auto& cg = ids.components[cg_id];
            auto& g  = ids.graph_components.get(cg.id.graph_id);
            graph_of(ids, g) = *ret;

            for (const auto id : graph_of(ids, g).nodes)
                graph_of(ids, g).node_components[id] = compo_id;

            g.type = irt::graph_component::connection_type::name;
            graph_of(ids, g).flags.reset(irt::graph::option_flags::directed);
            edge_size = graph_of(ids, g).edges.size() * 2u * 2u;
        });

        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        expect(eq(pj.sim.models.ssize(), 3 * 4));
        expect(eq(get_connection_number(pj.sim), edge_size));
    };

    "graph-dot-m-n-ports-sum-port"_test = [] {
        //         component
        //      +----------------+
        //      | +----+  +----+ |
        //    m | |cnt |  | cst| |m
        //    --+>|    |  |    +-+>
        //      | +----+  +----+ |
        //      |                |
        //    n | +----+  +----+ |n
        //    --+>|cnt |  | cst+-+>
        //      | |    |  |    | |
        //      | +----+  +----+ |
        //      +----------------+

        irt::modeling     mod;
        irt::project      pj;
        irt::component_id compo_id{ 0 };
        irt::component_id cg_id{ 0 };

        mod.write([&](auto&, auto& ids) noexcept {
            compo_id    = ids.alloc_generic_component();
            auto& compo = ids.components[compo_id];
            auto& gen   = ids.generic_components.get(compo.id.generic_id);

            auto& ch_m_ct  = gen.alloc(irt::dynamics_type::counter);
            auto& ch_m_cst = gen.alloc(irt::dynamics_type::constant);
            auto& ch_n_ct  = gen.alloc(irt::dynamics_type::counter);
            auto& ch_n_cst = gen.alloc(irt::dynamics_type::constant);

            auto p_m_in  = compo.get_or_add_x("m");
            auto p_m_out = compo.get_or_add_y("m");
            auto p_n_in  = compo.get_or_add_x("n");
            auto p_n_out = compo.get_or_add_y("n");

            compo.x.template get<irt::port_option>(
              p_m_in) = irt::port_option::sum;
            compo.x.template get<irt::port_option>(
              p_n_in) = irt::port_option::sum;

            expect(gen
                     .connect_input(p_m_in, ch_m_ct,
                                    irt::connection::port{ .model = 0 })
                     .has_value());
            expect(gen
                     .connect_input(p_n_in, ch_n_ct,
                                    irt::connection::port{ .model = 0 })
                     .has_value());

            expect(gen
                     .connect_output(p_m_out, ch_m_cst,
                                     irt::connection::port{ .model = 0 })
                     .has_value());
            expect(gen
                     .connect_output(p_n_out, ch_n_cst,
                                     irt::connection::port{ .model = 0 })
                     .has_value());

            cg_id = ids.alloc_graph_component();
        });

        const std::string_view buf = R"(digraph D {
            A
            B
            C
            D
            E
            F
            A -- F
            B -- F
            C -- F
            D -- F
            E -- F
        })";

        auto ret = irt_parse_dot_buffer(mod, buf);
        expect(ret.has_value() >> fatal);

        expect(eq(ret->nodes.size(), 6u));

        const auto table = ret->make_toc();
        expect(eq(table.ssize(), 6));

        expect(table.get("A"sv) >> fatal);
        expect(table.get("B"sv) >> fatal);
        expect(table.get("C"sv) >> fatal);

        irt::u32 edge_size = 0;
        mod.write([&](auto&, auto& ids) {
            auto& cg = ids.components[cg_id];
            auto& g  = ids.graph_components.get(cg.id.graph_id);

            graph_of(ids, g) = *ret;

            for (const auto id : graph_of(ids, g).nodes)
                graph_of(ids, g).node_components[id] = compo_id;

            g.type    = irt::graph_component::connection_type::name;
            edge_size = graph_of(ids, g).edges.size();
        });

        pj.native_sum_ports = false;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, cg_id));
        });

        // Six components plus 2 automatic 4 sum models (5 input models
        // A,
        // .., E for port m and 2 for port n.

        expect(eq(pj.sim.models.ssize(), 6 * 4 + 2 + 2));

        // 5 edges + 2 edge for sum models for port m and n.

        expect(eq(get_connection_number(pj.sim), (edge_size + 2u) * 2u));
    };

    "graph-dot-m-n-ports-sum-port-sum-output"_test = [] {
        //      compo component
        //   +----------------+
        //   | +----+  +----+ |
        // m | |cnt |  | cst| |m
        // --+>|    |  |    +-+>
        //   | +----+  +----+ |
        //   |                |
        // n | +----+  +----+ |n
        // --+>|cnt |  | cst+-+>
        //   | |    |  |    | |
        //   | +----+  +----+ |
        //   +----------------+
        //
        //
        //  +------------------+
        //  | +-+              |
        //  | |A++-------+     |
        //  | +-+|       |     |
        //  |    |       |     |
        //  | +-+|       |     |
        //  | |B+++------+     |
        //  | +-+||      |     |
        //  |    ||      |     |
        //  | +-+||      v+-+  |
        //  | |C++++----->|F|  |
        //  | +-+|||     ^+++  |
        //  |    |||     | |   |
        //  | +-+|||     | |   |
        //  | |D+++++----+ |   |
        //  | +-+||||    | |   |
        //  |    ||||    | |   |
        //  | +-+||||    | |   |
        //  | |E+++++----++|   |
        //  | +-+||||     ||   |
        //  +----++++-----++---+
        //       ||||     ||
        //       vvvv     ||
        //       +---+    ||
        //       |sum|    ||
        //       +--++    ||
        //          +---> vv
        //              +---+    +-------+
        //              |sum+---->counter|
        //              +---+    +-------+

        irt::modeling     mod;
        irt::project      pj;
        irt::component_id compo_id{ 0 };
        irt::component_id cg_id{ 0 };
        irt::component_id head_id{ 0 };
        irt::port_id      p_cg_m_out{ 0 };

        mod.write([&](auto&, auto& ids) noexcept {
            compo_id    = ids.alloc_generic_component();
            auto& compo = ids.components[compo_id];
            auto& gen   = ids.generic_components.get(compo.id.generic_id);

            auto& ch_m_ct  = gen.alloc(irt::dynamics_type::counter);
            auto& ch_m_cst = gen.alloc(irt::dynamics_type::constant);
            auto& ch_n_ct  = gen.alloc(irt::dynamics_type::counter);
            auto& ch_n_cst = gen.alloc(irt::dynamics_type::constant);

            auto p_m_in  = compo.get_or_add_x("m");
            auto p_m_out = compo.get_or_add_y("m");
            auto p_n_in  = compo.get_or_add_x("n");
            auto p_n_out = compo.get_or_add_y("n");

            compo.x.template get<irt::port_option>(
              p_m_in) = irt::port_option::sum;
            compo.x.template get<irt::port_option>(
              p_n_in) = irt::port_option::sum;

            expect(gen
                     .connect_input(p_m_in, ch_m_ct,
                                    irt::connection::port{ .model = 0 })
                     .has_value());
            expect(gen
                     .connect_input(p_n_in, ch_n_ct,
                                    irt::connection::port{ .model = 0 })
                     .has_value());

            expect(gen
                     .connect_output(p_m_out, ch_m_cst,
                                     irt::connection::port{ .model = 0 })
                     .has_value());
            expect(gen
                     .connect_output(p_n_out, ch_n_cst,
                                     irt::connection::port{ .model = 0 })
                     .has_value());

            cg_id    = ids.alloc_graph_component();
            auto& cg = ids.components[cg_id];

            p_cg_m_out = cg.get_or_add_y("m");

            cg.y.template get<irt::port_option>(p_m_in) = irt::port_option::sum;

            cg.output_connection_pack.push_back(
              irt::connection_pack{ .parent_port     = p_cg_m_out,
                                    .child_port      = p_m_out,
                                    .child_port_name = {},
                                    .child_component = compo_id });
        });

        const std::string_view buf = R"(digraph D {
            A
            B
            C
            D
            E
            F
            A -- F
            B -- F
            C -- F
            D -- F
            E -- F
        })";

        auto ret = irt_parse_dot_buffer(mod, buf);
        expect(ret.has_value() >> fatal);

        expect(eq(ret->nodes.size(), 6u));

        const auto table = ret->make_toc();
        expect(eq(table.ssize(), 6));

        expect(table.get("A"sv) >> fatal);
        expect(table.get("B"sv) >> fatal);
        expect(table.get("C"sv) >> fatal);

        irt::u32 edge_size{ 0 };

        mod.write([&](auto&, auto& ids) noexcept {
            auto& cg = ids.components[cg_id];
            auto& g  = ids.graph_components.get(cg.id.graph_id);

            graph_of(ids, g) = *ret;

            for (const auto id : graph_of(ids, g).nodes)
                graph_of(ids, g).node_components[id] = compo_id;

            g.type = irt::graph_component::connection_type::name;

            // Finally we build

            head_id        = ids.alloc_generic_component();
            auto& head     = ids.components[head_id];
            auto& gen_head = ids.generic_components.get(head.id.generic_id);
            auto& ch_head_graph = gen_head.alloc(cg_id);
            auto& ch_head_cnt   = gen_head.alloc(irt::dynamics_type::counter);

            expect(gen_head
                     .connect(ch_head_graph,
                              irt::connection::port{ .compo = p_cg_m_out },
                              ch_head_cnt, irt::connection::port{ .model = 0 })
                     .has_value());

            edge_size = graph_of(ids, g).edges.size();
        });

        pj.native_sum_ports = false;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(!!pj.set(ids, fs, head_id));
        });

        // Six components plus 2 automatic 4 sum models (5 input models
        // A,
        // .., E for port m and 2 for port n + 2 output sum models and 1
        // counter.
        expect(eq(pj.sim.models.ssize(), 6 * 4 + 2 + 2 + 2 + 1));

        // 5 edges + 2 edge for sum models for port m and n + 6 edges to
        // sum models and 1 edge between sum models and finally on 1edge
        // from sum model to counter.
        expect(eq(get_connection_number(pj.sim), (edge_size + 2u) * 2u) + 8u);
    };

    "simulation-component"_test = [] {
        simulation_component_tester(
          std::array{ 0.0, 1.0, 2.0, 1.0 }, std::array{ 1.0, 2.0, 3.0, 4.0 },
          std::array{ 1.0, 2.0, 2.0, 1.0, 4.0, 4.0, 1.0, 6.0, 6.0 });

        simulation_component_tester(
          std::array{ 0.0, 1.0, 2.0, 1.0 }, std::array{ 5.0, 2.0, 3.0, 3.0 },
          std::array{ 1.0, 2.0, 2.0, 1.0, 5.0, 5.0, 1.0, 7.0, 7.0 });
    };

    "project: a plot observation keeps its tree node link"_test = [] {
        const auto temp_path = irt::temp_directory{ "plot-link"sv };
        expect(fatal(temp_path.success()));

        irt::modeling mod;

        const auto dir_id = mod.write([&](auto& fs, auto&) {
            const auto reg_id                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.sv();

            const auto dir_id             = fs.alloc_dir(reg_id);
            fs.dir_paths.get(dir_id).path = "plot";
            fs.create_directories(reg_id);
            fs.create_directories(dir_id);
            return dir_id;
        });

        const auto compo_id = mod.write([&](auto& fs, auto& ids) {
            const auto compo_id = ids.alloc_generic_component();
            auto&      compo    = ids.components[compo_id];
            auto&      gen = ids.generic_components.get(compo.id.generic_id);

            auto& c = gen.alloc(irt::dynamics_type::counter);
            c.flags = irt::child_flags::observable;
            gen.children_names[gen.children.get_id(c)] = "cnt";

            {
                ids.component_file_paths[compo_id].file = fs.alloc_file(
                  dir_id, "plot.irt", irt::file_type::component_file);
            }
            return compo_id;
        });

        irt::project pj;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(mod.save(ids, fs, compo_id).has_value()));
            expect(fatal(pj.set(ids, fs, compo_id).has_value()));
        });

        const auto tn_id  = pj.tn_head();
        auto*      tn_ptr = pj.tree_nodes.try_to_get(tn_id);
        expect(fatal(tn_ptr != nullptr));
        auto& tn = *tn_ptr;
        expect(fatal(eq(tn.model_id_to_unique_id.size(), 1u)));
        const auto mdl_id = tn.model_id_to_unique_id.data.front().id;
        const auto uid    = tn.model_id_to_unique_id.data.front().value;

        expect(fatal(pj.variable_observers.can_alloc(1) or
                     pj.variable_observers.grow<2, 1>()));
        auto& vobs = pj.alloc_variable_observer();
        vobs.push_back(tn_id, mdl_id);
        vobs.timestep = irt::fraction{ 3, 7 };
        tn.variable_observer_ids.set(uid, pj.variable_observers.get_id(vobs));

        irt::vector<char> buffer;
        mod.read([&](const auto& files, const auto& ids) {
            auto ret = irt::save_project(pj, files, ids);
            expect(fatal(ret.has_value()));
            buffer = std::move(*ret);
        });

        irt::project loaded;
        mod
          .read(
            [&](const auto& files, const auto& ids) {
                expect(fatal(irt::load_project(loaded, files, ids,
                                               std::span<const char>(
                                                 buffer.data(), buffer.size()))
                               .has_value()));
            });

        expect(fatal(eq(loaded.variable_observers.size(), 1u)));
        const auto& loaded_vobs = *loaded.variable_observers.begin();
        expect(eq(loaded_vobs.size(), 1u));
        expect(eq(loaded_vobs.timestep.numerator(), 3));
        expect(eq(loaded_vobs.timestep.denominator(), 7));

        // A null step would stop the time of the observers.
        std::string bad(buffer.data(), buffer.size());
        const auto  first = bad.find('3', bad.find("\"time-step\""));
        expect(fatal(first != std::string::npos));
        bad[first] = '0';
        mod.read([&](const auto& files, const auto& ids) {
            irt::project refused;
            expect(not irt::load_project(
                         refused, files, ids,
                         std::span<const char>(bad.data(), bad.size()))
                         .has_value());
        });

        // The files written before the time step get the default one.
        std::string old(buffer.data(), buffer.size());
        const auto  key = old.find("time-step");
        old.replace(key, 9, "unknown-x");
        mod.read([&](const auto& files, const auto& ids) {
            irt::project older;
            expect(fatal(
              irt::load_project(older, files, ids,
                                std::span<const char>(old.data(), old.size()))
                .has_value()));
            expect(eq(older.variable_observers.begin()->timestep.denominator(),
                      100));
        });

        const auto* loaded_tn = loaded.tree_nodes.try_to_get(loaded.tn_head());
        expect(fatal(loaded_tn != nullptr));

        const auto* link = loaded_tn->variable_observer_ids.get(uid);
        expect(fatal(link != nullptr));
        expect(*link == loaded.variable_observers.get_id(loaded_vobs));
    };

    "tables-and-bounded-integrators-survive-the-irt-files"_test = [] {
        constexpr auto inf       = std::numeric_limits<irt::real>::infinity();
        const auto     temp_path = irt::temp_directory{ "tables"sv };

        {
            irt::modeling mod;
            const auto    id = mod.write([&](auto& fs, auto& ids) {
                const auto reg = fs.alloc_registred("temp", 0);
                fs.registred_paths.get(reg).path = temp_path.sv();
                const auto dir                   = fs.alloc_dir(reg, "dir");
                fs.create_directories(dir);

                const auto id    = ids.alloc_generic_component();
                auto&      compo = ids.components[id];
                auto& gen  = ids.generic_components.get(compo.id.generic_id);
                compo.name = "tables";
                ids.component_file_paths[id].file = fs.alloc_file(
                  dir, "tables.irt", irt::file_type::component_file);

                expect(fatal(gen.grow_children(6)));
                expect(fatal(gen.connections.reserve(8)));

                compo.srcs.data.reserve(2);
                (void)compo.srcs.alloc_constant_source("unused");
                auto& cst = compo.srcs.alloc_constant_source("points");
                for (const auto v : { 0.0, 0.0, 10.0, 1.0 })
                    cst.data.emplace_back(v);

                auto
                  src = irt::undefined<irt::external_source_definition::id>();
                for (const auto i : compo.srcs.data)
                    if (compo.srcs.data.template get<irt::name_str>(i).sv() ==
                        "points")
                        src = i;

                const auto add = [&](const irt::dynamics_type type) {
                    const auto ch = gen.children.get_id(gen.alloc(type));
                    gen.children_parameters[ch].init_from(type);
                    return ch;
                };

                const auto in   = add(irt::dynamics_type::constant);
                const auto hold = add(irt::dynamics_type::qss2_table);
                const auto ext  = add(irt::dynamics_type::qss2_table);
                const auto tank = add(
                  irt::dynamics_type::qss2_bounded_integrator);
                const auto stock = add(
                  irt::dynamics_type::qss1_bounded_integrator);

                gen.children_parameters[in].set_constant(20.0);
                gen.children_parameters[hold].set_table(
                  src, 2, irt::table_outside::hold);
                gen.children_parameters[ext].set_table(
                  src, 2, irt::table_outside::extend);
                gen.children_parameters[tank].set_bounded_integrator(1.0, 0.1,
                                                                        -inf, 7.0);
                gen.children_parameters[stock].set_bounded_integrator(3.0, 0.5,
                                                                         0.0, inf);

                for (const auto dst : { hold, ext, tank, stock })
                    gen.connections.alloc(in, 0, dst, 0);

                return id;
            });

            mod.read([&](const auto& fs, const auto& ids) {
                expect(fatal(mod.save(ids, fs, id).has_value()));
            });
        }

        irt::modeling mod;
        mod.write([&](auto& fs, auto&) {
            const auto reg                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg).path = temp_path.sv();
        });
        expect(fatal(mod.fill_components().has_value()));

        mod.write([&](auto& fs, auto& ids) {
            expect(fatal(eq(ids.ssize(), 1)));
            irt::project pj;
            expect(fatal(pj.set(ids, fs, *ids.begin()).has_value()));
            pj.sim.limits.set_bound(0_t, 2_t);
            expect(fatal(pj.sim.srcs.prepare().has_value()));
            expect(fatal(pj.sim.initialize().has_value()));
            expect(eq(pj.sim.tables.ssize(), 1));

            do {
                expect(fatal(pj.sim.run().has_value()));
            } while (not pj.sim.current_time_expired());

            auto tables = 0;
            for (const auto& mdl : pj.sim.models) {
                if (mdl.type == irt::dynamics_type::qss2_table) {
                    const auto& dyn = irt::get_dyn<irt::qss2_table>(mdl);
                    expect(
                      eq(dyn.output,
                         dyn.outside == irt::table_outside::hold ? 1.0 : 2.0));
                    ++tables;
                } else if (mdl.type ==
                           irt::dynamics_type::qss2_bounded_integrator) {
                    const auto&
                      dyn = irt::get_dyn<irt::qss2_bounded_integrator>(mdl);
                    expect(eq(dyn.lower, -inf));
                    expect(eq(dyn.upper, 7.0));
                    expect(eq(dyn.X, 7.0));
                } else if (mdl.type ==
                           irt::dynamics_type::qss1_bounded_integrator) {
                    const auto&
                      dyn = irt::get_dyn<irt::qss1_bounded_integrator>(mdl);
                    expect(eq(dyn.lower, 0.0));
                    expect(eq(dyn.upper, inf));
                }
            }
            expect(eq(tables, 2));
        });
    };

    "project: a global parameter initializes its model"_test = [] {
        const auto temp_path = irt::temp_directory{ "global-param"sv };
        expect(fatal(temp_path.success()));

        irt::modeling mod;

        const auto dir_id = mod.write([&](auto& fs, auto&) {
            const auto reg_id                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.sv();

            const auto dir_id             = fs.alloc_dir(reg_id);
            fs.dir_paths.get(dir_id).path = "param";
            fs.create_directories(reg_id);
            fs.create_directories(dir_id);
            return dir_id;
        });

        const auto compo_id = mod.write([&](auto& fs, auto& ids) {
            const auto compo_id = ids.alloc_generic_component();
            auto&      compo    = ids.components[compo_id];
            auto&      gen = ids.generic_components.get(compo.id.generic_id);

            auto&      k             = gen.alloc(irt::dynamics_type::constant);
            const auto k_id          = gen.children.get_id(k);
            k.flags                  = irt::child_flags::configurable;
            gen.children_names[k_id] = "k";
            gen.children_parameters[k_id].set_constant(1.0, 0.0);

            {
                ids.component_file_paths[compo_id].file = fs.alloc_file(
                  dir_id, "param.irt", irt::file_type::component_file);
            }
            return compo_id;
        });

        const auto constant_value = [](irt::project& pj) noexcept {
            const auto* tn = pj.tree_nodes.try_to_get(pj.tn_head());
            expect(fatal(tn != nullptr));

            const auto* target = tn->unique_id_to_model_id.get("k"sv);
            expect(fatal(target != nullptr));

            irt::parameter p;
            p.copy_from(pj.sim.models.get(target->mdl_id));
            return p.reals[irt::constant_tag::value];
        };

        irt::project pj;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(mod.save(ids, fs, compo_id).has_value()));
            expect(fatal(pj.set(ids, fs, compo_id).has_value()));
        });

        const auto* tn = pj.tree_nodes.try_to_get(pj.tn_head());
        expect(fatal(tn != nullptr));
        const auto* param_id = tn->parameters_ids.get("k"sv);
        expect(fatal(param_id != nullptr));

        pj.parameters.get<irt::parameter>(*param_id).set_constant(5.0, 0.0);
        pj.apply_parameter(*param_id);
        expect(fatal(pj.simulation_init(mod).has_value()));
        expect(eq(constant_value(pj), 5.0));

        irt::vector<char> buffer;
        mod.read([&](const auto& files, const auto& ids) {
            auto ret = irt::save_project(pj, files, ids);
            expect(fatal(ret.has_value()));
            buffer = std::move(*ret);
        });

        irt::project loaded;
        mod
          .read(
            [&](const auto& files, const auto& ids) {
                expect(fatal(irt::load_project(loaded, files, ids,
                                               std::span<const char>(
                                                 buffer.data(), buffer.size()))
                               .has_value()));
            });

        expect(fatal(loaded.simulation_init(mod).has_value()));
        expect(eq(constant_value(loaded), 5.0));
    };

    "project: only the changed parameters are saved, by name"_test = [] {
        const auto temp_path = irt::temp_directory{ "changed-param"sv };
        expect(fatal(temp_path.success()));

        irt::modeling mod;

        const auto dir_id = mod.write([&](auto& fs, auto&) {
            const auto reg_id                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.sv();

            const auto dir_id             = fs.alloc_dir(reg_id);
            fs.dir_paths.get(dir_id).path = "param";
            fs.create_directories(reg_id);
            fs.create_directories(dir_id);
            return dir_id;
        });

        const auto compo_id = mod.write([&](auto& fs, auto& ids) {
            const auto compo_id = ids.alloc_generic_component();
            auto&      compo    = ids.components[compo_id];
            auto&      gen = ids.generic_components.get(compo.id.generic_id);

            for (const auto name : { "a"sv, "b"sv }) {
                auto& c = gen.alloc(irt::dynamics_type::qss3_integrator);
                c.flags.set(irt::child_flags::configurable);
                c.flags.set(irt::child_flags::observable);
                gen.children_names[gen.children.get_id(c)] = name;
                gen.children_parameters[gen.children.get_id(c)].set_integrator(
                  1.0, 0.01);
            }

            auto& k = gen.alloc(irt::dynamics_type::constant);
            k.flags = irt::child_flags::configurable;
            gen.children_names[gen.children.get_id(k)] = "k";
            gen.children_parameters[gen.children.get_id(k)].set_constant(1.0,
                                                                         0.0);

            {
                ids.component_file_paths[compo_id].file = fs.alloc_file(
                  dir_id, "param.irt", irt::file_type::component_file);
            }
            return compo_id;
        });

        irt::project pj;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(mod.save(ids, fs, compo_id).has_value()));
            expect(fatal(pj.set(ids, fs, compo_id).has_value()));
        });

        auto* tn = pj.tree_nodes.try_to_get(pj.tn_head());
        expect(fatal(tn != nullptr));
        const auto param = [&](const std::string_view name) {
            const auto* id = tn->parameters_ids.get(name);
            expect(fatal(id != nullptr));
            return *id;
        };

        for (const auto name : { "a"sv, "b"sv, "k"sv })
            expect(not pj.is_parameter_changed(param(name)));

        auto& a = pj.parameters.get<irt::parameter>(param("a"));
        a.reals[irt::qss_integrator_tag::dQ] = 0.5;
        expect(pj.is_parameter_changed(param("a")));
        a.reals[irt::qss_integrator_tag::dQ] = 0.01;
        expect(not pj.is_parameter_changed(param("a")));
        a.reals[irt::qss_integrator_tag::dQ] = 0.5;
        pj.apply_parameter(param("a"));

        pj.parameters.get<irt::parameter>(param("k")).set_constant(5.0, 0.0);
        pj.apply_parameter(param("k"));

        // A plot observer of b: its color is the shortest decimal of the float
        // and its type, line by default, is not written.
        expect(fatal(pj.variable_observers.can_alloc(1) or
                     pj.variable_observers.grow<2, 1>()));
        auto& vobs = pj.alloc_variable_observer();
        vobs.push_back(pj.tn_head(),
                       tn->unique_id_to_model_id.get("b"sv)->mdl_id,
                       irt::color{ 0.9f, 0.1f, 1.0f, 0.0f });

        irt::vector<char> buffer;
        mod.read([&](const auto& files, const auto& ids) {
            auto ret = irt::save_project(pj, files, ids);
            expect(fatal(ret.has_value()));
            buffer = std::move(*ret);
        });

        const auto text = std::string_view(buffer.data(), buffer.size());
        expect(text.find(R"("access":["a"])"sv) != std::string_view::npos);
        expect(text.find(R"("access":["b"])"sv) == std::string_view::npos or
               text.find(R"("access":["b"])"sv) > text.find("observations"));
        expect(text.find(R"("dQ":0.5)"sv) != std::string_view::npos);
        expect(text.find(R"("access":["k"],"parameter")"sv) !=
               std::string_view::npos);
        expect(text.find(R"("color":[0.9,0.1,1.0,0.0])"sv) !=
               std::string_view::npos);
        expect(text.find(R"("type":"line")"sv) == std::string_view::npos);

        irt::project loaded;
        mod
          .read(
            [&](const auto& files, const auto& ids) {
                expect(fatal(irt::load_project(loaded, files, ids,
                                               std::span<const char>(
                                                 buffer.data(), buffer.size()))
                               .has_value()));
            });

        const auto* ltn = loaded.tree_nodes.try_to_get(loaded.tn_head());
        expect(fatal(ltn != nullptr));
        const auto value = [&](const std::string_view name, const int i) {
            const auto* id = ltn->parameters_ids.get(name);
            expect(fatal(id != nullptr));
            return loaded.parameters.get<irt::parameter>(*id).reals[i];
        };
        expect(eq(value("a", irt::qss_integrator_tag::dQ), 0.5));
        expect(eq(value("a", irt::qss_integrator_tag::X), 1.0));
        expect(eq(value("b", irt::qss_integrator_tag::dQ), 0.01));
        expect(eq(value("k", irt::constant_tag::value), 5.0));
        expect(loaded.is_parameter_changed(*ltn->parameters_ids.get("a"sv)));
        expect(
          not loaded.is_parameter_changed(*ltn->parameters_ids.get("b"sv)));

        expect(fatal(eq(loaded.variable_observers.size(), 1u)));
        const auto& lv = *loaded.variable_observers.begin();
        for (const auto id : lv.subs) {
            expect(lv.subs.get<irt::color>(id) ==
                   irt::color{ 0.9f, 0.1f, 1.0f, 0.0f });
            expect(lv.subs.get<irt::plot_type_options>(id) ==
                   irt::plot_type_options::line);
        }

        // The former format, reals and integers of every parameter, still
        // reads.
        const auto old = std::string(text).replace(
          text.find(R"("parameters":{"global":[)"sv),
          std::string_view(R"("parameters":{"global":[)").size(),
          R"("parameters":{"global":[{"name":"b","access":["b"],"parameter":{"real":[2.0,0.25,0.0,0.0],"integer":[0,0,0,0]}},)");
        irt::project former;
        mod
          .read(
            [&](const auto& files, const auto& ids) {
                expect(fatal(irt::load_project(
                               former, files, ids,
                               std::span<const char>(old.data(), old.size()))
                               .has_value()));
            });
        const auto* ftn = former.tree_nodes.try_to_get(former.tn_head());
        expect(fatal(ftn != nullptr));
        const auto* fb = ftn->parameters_ids.get("b"sv);
        expect(fatal(fb != nullptr));
        expect(eq(former.parameters.get<irt::parameter>(*fb)
                    .reals[irt::qss_integrator_tag::dQ],
                  0.25));
        expect(former.is_parameter_changed(*fb));
    };

    "project: the observation files of a complete run"_test = [] {
        const auto temp_path = irt::temp_directory{ "obs-files"sv };
        expect(fatal(temp_path.success()));

        irt::modeling          mod;
        irt::registred_path_id reg_id{ 0 };

        mod.write([&](auto& fs, auto&) {
            reg_id                              = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.sv();
        });

        const auto compo_id = mod.write([&](auto&, auto& ids) {
            const auto compo_id = ids.alloc_generic_component();
            auto&      compo    = ids.components[compo_id];
            auto&      gen = ids.generic_components.get(compo.id.generic_id);

            auto& g = gen.alloc(irt::dynamics_type::generator);
            auto& c = gen.alloc(irt::dynamics_type::counter);

            gen.children_names[gen.children.get_id(g)] = "gen";
            gen.children_names[gen.children.get_id(c)] = "cnt";
            gen.children_parameters[gen.children.get_id(g)].set_generator_ta(
              0.25);
            gen.children_parameters[gen.children.get_id(g)].reals[1] = 1.0;

            expect(
              gen.connect(g, { .model = 0 }, c, { .model = 0 }).has_value());
            return compo_id;
        });

        irt::project pj;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, compo_id).has_value()));
        });

        pj.name            = "obs";
        pj.observation_dir = reg_id;
        pj.flags.set(irt::project::simulation_flag::write_irtb);
        pj.sim.limits.set_bound(0_t, 100_t);

        auto cnt_id = irt::undefined<irt::model_id>();
        for (const auto& mdl : pj.sim.models)
            if (mdl.type == irt::dynamics_type::counter)
                cnt_id = pj.sim.models.get_id(mdl);

        expect(fatal(irt::is_defined(cnt_id)));
        expect(fatal(pj.variable_observers.can_alloc(1) or
                     pj.variable_observers.grow<2, 1>()));
        pj.alloc_variable_observer().push_back(pj.tn_head(), cnt_id);

        // First run: written every ten steps, as the command line interface
        // does.
        expect(fatal(pj.simulation_init(mod).has_value()));
        expect(fatal(eq(pj.sim.observers.size(), 1u)));

        tee_sink               curves(pj.observation_file_sink());
        irt::simulation_player player(pj.sim);
        player.set_observation_sink(&curves);
        expect(player.keep_history(false).has_value());
        expect(player.start().has_value());

        while (not player.finished()) {
            expect(
              fatal(player.advance(std::chrono::seconds(60), 10).has_value()));
            expect(fatal(pj.flush_observations().has_value()));
        }

        expect(pj.close_observations().has_value());
        expect(pj.close_observations().has_value());

        // Second run: a rewind and a replay do not write the samples again.
        expect(fatal(pj.simulation_init(mod).has_value()));
        player.reset();
        player.set_observation_sink(&pj.observation_file_sink());
        expect(player.keep_history(true).has_value());
        expect(player.start().has_value());
        expect(player.advance(std::chrono::seconds(60), 50).has_value());
        expect(player.flush_observers().has_value());
        expect(player.go_to(10).has_value());
        expect(player.advance(std::chrono::seconds(60)).has_value());
        expect(fatal(player.finished()));
        expect(pj.close_observations().has_value());

        const auto dir    = irt::path{ temp_path.sv() };
        const auto first  = read_irtb(path_in(dir, "obs-0-0000.irb"));
        const auto second = read_irtb(path_in(dir, "obs-0-0001.irb"));

        expect(first.ok);
        expect(second.ok);
        expect(gt(first.chunks, 1u));
        expect(gt(first.rows, 0u));
        expect(eq(first.rows, second.rows));

        // The CSV resamples the raw samples like the simulation does.
        const auto csv = path_in(dir, "obs-0-0000.csv");
        expect(fatal(irt::write_observations_csv(
                       path_in(dir, "obs-0-0000.irb"),
                       path_in(dir, "obs-0-0000.manifest.jsonl"), csv)
                       .has_value()));

        const auto content = read_file(csv);
        auto       text    = std::string_view(content.data(), content.size());
        text.remove_prefix(text.find('\n') + 1);

        expect(fatal(not curves.points.empty()));
        for (const auto& p : curves.points) {
            const auto eol  = text.find('\n');
            const auto line = text.substr(0, eol);
            expect(fatal(eol != std::string_view::npos));

            expect(line.starts_with(fmt::format("{},", p.t)));
            expect(line.ends_with(fmt::format(",{}", p.value)));
            text.remove_prefix(eol + 1);
        }
        expect(text.empty());

        for (const auto* name :
             { "obs-0-0000.manifest.jsonl", "obs-0-0001.manifest.jsonl" }) {
            expect(file_contains(path_in(dir, name), "\"created_at\":0"));
            expect(file_contains(path_in(dir, name), "\"destroyed_at\":100"));
        }
    };
    "project: observation files to csv"_test = [] {
        const auto temp_path = irt::temp_directory{ "obs-csv"sv };
        expect(fatal(temp_path.success()));

        const auto dir      = irt::path{ temp_path.sv() };
        const auto irb      = path_in(dir, "run.irb");
        const auto manifest = path_in(dir, "run.manifest.jsonl");
        const auto csv      = path_in(dir, "run.csv");

        {
            // A sample in the file: the date is f64 whatever the type of time.
            struct irb_sample {
                irt::f64  t;
                irt::real value;
                irt::real slope     = 0;
                irt::real curvature = 0;
            };

            const irtb_header h1{ 2, 0.0, 0.5, 7 };
            const irb_sample  s1[] = { { 0.0, 1.0 }, { 0.5, 2.0 } };
            const irtb_header h2{ 1, 1.0, 1.0, 9 };
            const irb_sample  s2[] = { { 1.0, 3.0 } };
            const irtb_header h3{ 1, 1.0, 1.0, 7 };
            const irb_sample  s3[] = { { 1.0, 4.0 } };

            const auto as_bytes = [](const auto& v) noexcept {
                return std::span<const char>(reinterpret_cast<const char*>(&v),
                                             sizeof(v));
            };

            const irb_file_header file;

            irt::vector<char> bytes;
            for (const auto block :
                 { as_bytes(file), as_bytes(h1), as_bytes(s1), as_bytes(h2),
                   as_bytes(s2), as_bytes(h3), as_bytes(s3) })
                bytes.insert(bytes.end(), block.begin(), block.end());

            expect(fatal(write_file(irb, bytes)));
        }

        constexpr auto lines = "{\"model_id\": 7, \"name\": \"a,\\\"b\\\"\", "
                               "\"created_at\":0, \"dt\":0.5, "
                               "\"interpolation\": \"none\"}\n"
                               "{\"model_id\": 7, \"name\": \"a,\\\"b\\\"\", "
                               "\"destroyed_at\":1}\n"sv;
        expect(fatal(write_file(manifest, lines)));

        expect(irt::write_observations_csv(irb, manifest, csv).has_value());

        const auto content = read_file(csv);
        expect(eq(std::string_view(content.data(), content.size()),
                  "t,model_id,name,value\n"
                  "0,7,\"a,\"\"b\"\"\",1\n"
                  "1,9,,3\n"
                  "0.5,7,\"a,\"\"b\"\"\",2\n"
                  "1,7,\"a,\"\"b\"\"\",4\n"sv));

        // Without manifest the names are empty and the samples are raw.
        const auto no_names = path_in(dir, "no-names.csv");
        expect(
          irt::write_observations_csv(irb, irt::path{}, no_names).has_value());
        expect(file_contains(no_names, "0.5,7,,2\n1,9,,3\n1,7,,4\n"));

        // A truncated file, another magic or another version are errors:
        // expected ones, without breakpoint.
        const auto callback    = irt::on_error_callback;
        irt::on_error_callback = nullptr;

        const auto bytes   = read_file(irb);
        const auto refused = [&](const std::span<const char> content) {
            return write_file(irb, content) and
                   irt::write_observations_csv(irb, irt::path{},
                                               path_in(dir, "bad.csv"))
                     .has_error();
        };

        expect(refused(std::span<const char>(
          bytes.data(), sizeof(irb_file_header) + sizeof(irtb_header) + 8)));

        auto other = bytes;
        other[0]   = 'X';
        expect(refused(other));

        other    = bytes;
        other[4] = 2; // the version 2 stored resampled samples
        expect(refused(other));

        irt::on_error_callback = callback;
    };

    "json: the sources survive a round trip"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id    = ids.alloc_generic_component();
            auto&      compo = ids.components[id];
            compo.srcs.data.reserve(4);

            auto& cst = compo.srcs.alloc_constant_source("cst");
            cst.data.emplace_back(1.0);
            cst.data.emplace_back(2.0);

            auto& rnd    = compo.srcs.alloc_random_source("rnd");
            rnd.type     = irt::distribution_type::fisher_f;
            rnd.reals[0] = 2.0;
            rnd.reals[1] = 3.0;

            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& srcs = ids.components[*read].srcs.data;
            expect(eq(srcs.size(), 2u));

            for (const auto src_id : srcs) {
                const auto& elem = srcs.template get<
                  irt::external_source_definition::source_element>(src_id);
                if (elem.type == irt::source_type::random) {
                    expect(elem.rnd.type == irt::distribution_type::fisher_f);
                    expect(eq(elem.rnd.reals[0], 2.0));
                    expect(eq(elem.rnd.reals[1], 3.0));
                } else {
                    expect(eq(elem.cst.data.size(), 2u));
                }
            }
        });

        expect(same_buffers(first, json_save_component(mod, *read)));
    };

    "json: the connections between incompatible ports are skipped"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id  = ids.alloc_generic_component();
            auto&      gen = ids.generic_components.get(
              ids.components[id].id.generic_id);

            auto& sum = gen.alloc(irt::dynamics_type::qss1_sum_2);
            auto& cst = gen.alloc(irt::dynamics_type::constant);
            auto& lgc = gen.alloc(irt::dynamics_type::logical_and_2);

            expect(!!gen.connect(cst, irt::connection::port{ .model = 0 }, lgc,
                                 irt::connection::port{ .model = 1 }));

            const auto callback = std::exchange(irt::on_error_callback,
                                                nullptr);
            const auto refused  = gen.connect(
              sum, irt::connection::port{ .model = 0 }, lgc,
              irt::connection::port{ .model = 0 });
            irt::on_error_callback = callback;

            expect(not refused.has_value());
            expect(
              refused.error() ==
              irt::error_code(
                irt::modeling_errc::generic_connection_compatibility_error));

            // Written as a file from before the port types were checked.
            gen.connections.alloc(
              gen.children.get_id(sum), irt::connection::port{ .model = 0 },
              gen.children.get_id(lgc), irt::connection::port{ .model = 0 });

            return id;
        });

        const auto first = json_save_component(mod, id);

        const auto callback = std::exchange(irt::on_error_callback, nullptr);
        const auto read     = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        irt::on_error_callback = callback;

        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& gen = ids.generic_components.get(
              ids.components[*read].id.generic_id);
            expect(eq(gen.children.size(), 3u));
            expect(eq(gen.connections.size(), 1u));
        });
    };

    "json: the positions of many children survive a round trip"_test = [] {
        irt::modeling mod;
        constexpr int children = 300;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id  = ids.alloc_generic_component();
            auto&      gen = ids.generic_components.get(
              ids.components[id].id.generic_id);

            for (int i = 0; i < children; ++i) {
                expect(fatal(gen.grow_children()));
                auto& cst = gen.alloc(irt::dynamics_type::constant);
                gen.children_positions[gen.children.get_id(cst)]
                  .x = static_cast<float>(i);
            }

            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& gen = ids.generic_components.get(
              ids.components[*read].id.generic_id);
            expect(fatal(eq(gen.children.ssize(), children)));
            expect(eq(gen.children_positions.ssize(), gen.children.capacity()));

            float sum = 0.f;
            for (const auto& child : gen.children)
                sum += gen.children_positions[gen.children.get_id(child)].x;
            expect(eq(sum, static_cast<float>(children * (children - 1) / 2)));
        });
    };

    "json: the connections of a large component survive a round trip"_test =
      [] {
          irt::modeling mod;
          constexpr int children = 300;

          const auto id = mod.write([&](auto&, auto& ids) {
              const auto id  = ids.alloc_generic_component();
              auto&      c   = ids.components[id];
              auto&      gen = ids.generic_components.get(c.id.generic_id);
              const auto x   = c.get_or_add_x("in");
              const auto y   = c.get_or_add_y("out");

              // A chain of and gates: each one also reads the input and
              // feeds the output of the component.
              const auto grow = [](auto& connections) {
                  return connections.can_alloc(1) or
                         connections.template grow<2, 1>();
              };

              std::optional<irt::child_id> previous;
              for (int i = 0; i < children; ++i) {
                  expect(fatal(gen.grow_children()));
                  expect(fatal(grow(gen.connections) and
                               grow(gen.input_connections) and
                               grow(gen.output_connections)));

                  auto& gate = gen.alloc(irt::dynamics_type::logical_and_2);
                  if (previous)
                      expect(
                        !!gen.connect(gen.children.get(*previous),
                                      irt::connection::port{ .model = 0 }, gate,
                                      irt::connection::port{ .model = 0 }));
                  expect(!!gen.connect_input(
                    x, gate, irt::connection::port{ .model = 1 }));
                  expect(!!gen.connect_output(
                    y, gate, irt::connection::port{ .model = 0 }));
                  previous = gen.children.get_id(gate);
              }

              return id;
          });

          const auto first = json_save_component(mod, id);
          const auto read  = json_load_component(
            mod, std::string_view(first.data(), first.size()));
          expect(fatal(read.has_value()));

          mod.read([&](const auto&, const auto& ids) {
              const auto& gen = ids.generic_components.get(
                ids.components[*read].id.generic_id);
              expect(eq(gen.connections.ssize(), children - 1));
              expect(eq(gen.input_connections.ssize(), children));
              expect(eq(gen.output_connections.ssize(), children));
          });
      };

    "json: the parameters of a logical_clock survive a round trip"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id  = ids.alloc_generic_component();
            auto&      gen = ids.generic_components.get(
              ids.components[id].id.generic_id);

            auto& clk = gen.alloc(irt::dynamics_type::logical_clock);
            gen.children_parameters[gen.children.get_id(clk)].set_logical_clock(
              0.5, 2.0);

            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& gen = ids.generic_components.get(
              ids.components[*read].id.generic_id);
            expect(fatal(eq(gen.children.ssize(), 1)));

            const auto& child = *gen.children.begin();
            expect(child.id.mdl_type == irt::dynamics_type::logical_clock);

            const auto& p = gen.children_parameters[gen.children.get_id(child)];
            expect(eq(p.reals[irt::logical_clock_tag::period], 0.5));
            expect(eq(p.reals[irt::logical_clock_tag::offset], 2.0));
        });
    };

    "json: the logical_xor_2 survives a round trip"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id  = ids.alloc_generic_component();
            auto&      gen = ids.generic_components.get(
              ids.components[id].id.generic_id);

            auto& cst = gen.alloc(irt::dynamics_type::constant);
            auto& lxr = gen.alloc(irt::dynamics_type::logical_xor_2);
            expect(!!gen.connect(cst, irt::connection::port{ .model = 0 }, lxr,
                                 irt::connection::port{ .model = 1 }));

            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& gen = ids.generic_components.get(
              ids.components[*read].id.generic_id);
            expect(eq(gen.connections.size(), 1u));

            int xor_number = 0;
            for (const auto& child : gen.children)
                if (child.type == irt::child_type::model and
                    child.id.mdl_type == irt::dynamics_type::logical_xor_2)
                    ++xor_number;
            expect(eq(xor_number, 1));
        });
    };

    "json: the hsm source and constants survive a round trip"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id    = ids.alloc_hsm_component();
            auto&      compo = ids.components[id];
            auto&      hsm   = ids.hsm_components.get(compo.id.hsm_id);
            compo.srcs.data.reserve(2);

            compo.srcs.alloc_constant_source("unused");
            compo.srcs.alloc_constant_source("cst").data.emplace_back(1.0);
            hsm.src = *(++compo.srcs.data.begin());

            hsm.machine.constants[0] = 1.5;
            hsm.machine.constants[7] = 8.0;

            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& compo = ids.components[*read];
            const auto& hsm   = ids.hsm_components.get(compo.id.hsm_id);

            expect(fatal(compo.srcs.data.exists(hsm.src)));
            expect(eq(compo.srcs.data.template get<irt::name_str>(hsm.src).sv(),
                      "cst"sv));
            expect(eq(hsm.machine.constants[0], 1.5));
            expect(eq(hsm.machine.constants[7], 8.0));
        });

        expect(same_buffers(first, json_save_component(mod, *read)));
    };

    "json: the priority selections survive a round trip"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id    = ids.alloc_generic_component();
            auto&      compo = ids.components[id];
            auto&      gen   = ids.generic_components.get(compo.id.generic_id);
            auto&      prio  = gen.alloc(irt::dynamics_type::qss2_priority_3);
            auto&      p = gen.children_parameters[gen.children.get_id(prio)];

            p.integers[0] = irt::ordinal(irt::priority_selection::minimum);
            p.integers[1] = irt::ordinal(irt::priority_selection::mean);
            p.integers[2] = irt::ordinal(irt::priority_selection::maximum);

            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto text  = std::string_view(first.data(), first.size());
        expect(text.find("\"selection-1\": \"mean\"") != text.npos);

        const auto read = json_load_component(mod, text);
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& compo = ids.components[*read];
            const auto& gen   = ids.generic_components.get(compo.id.generic_id);
            expect(fatal(eq(gen.children.ssize(), 1)));

            for (const auto& child : gen.children) {
                expect(child.id.mdl_type ==
                       irt::dynamics_type::qss2_priority_3);
                const auto&
                  p = gen.children_parameters[gen.children.get_id(child)];
                expect(eq(p.integers[0], 1));
                expect(eq(p.integers[1], 2));
                expect(eq(p.integers[2], 0));
            }
        });

        expect(same_buffers(first, json_save_component(mod, *read)));
    };

    "json: a failed read releases its internal component"_test = [] {
        auto callback = std::exchange(irt::on_error_callback, nullptr);

        irt::modeling mod;

        const auto missing_child = R"({"name": "a", "type": "simple",
            "children": [{"id": 0, "type": "component",
                          "component-type": "simple", "path": "unknown",
                          "directory": "unknown", "file": "unknown.irt"}]})"sv;

        expect(json_load_component(mod, missing_child).has_error());
        expect(json_load_component(mod, missing_child).has_error());
        expect(json_load_component(mod, R"({"name": "b", "type": "simple"})"sv)
                 .has_value());

        mod.read([&](const auto&, const auto& ids) {
            expect(eq(ids.generic_components.size(), 1u));
        });

        irt::on_error_callback = callback;
    };

    "json: the grid options survive a round trip"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id = ids.alloc_grid_component();
            auto& grid = ids.grid_components.get(ids.components[id].id.grid_id);
            grid.resize(2, 3, irt::undefined<irt::component_id>());
            grid.wrapping  = irt::grid_component::wrap::torus;
            grid.neighbors = irt::grid_component::neighborhood::eight;
            grid.in_ports  = irt::grid_component::port_names::offset;
            grid.out_ports = irt::grid_component::port_names::single;
            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& grid = ids.grid_components.get(
              ids.components[*read].id.grid_id);
            expect(eq(grid.row(), 2));
            expect(eq(grid.column(), 3));
            expect(grid.wrapping == irt::grid_component::wrap::torus);
            expect(grid.neighbors == irt::grid_component::neighborhood::eight);
            expect(grid.in_ports == irt::grid_component::port_names::offset);
            expect(grid.out_ports == irt::grid_component::port_names::single);
        });

        expect(same_buffers(first, json_save_component(mod, *read)));
    };

    "json: a grid of the old format is read"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id = ids.alloc_grid_component();
            auto& grid = ids.grid_components.get(ids.components[id].id.grid_id);
            grid.resize(2, 2, irt::undefined<irt::component_id>());
            grid.wrapping  = irt::grid_component::wrap::horizontal;
            grid.in_ports  = irt::grid_component::port_names::offset;
            grid.out_ports = irt::grid_component::port_names::cardinal;
            return id;
        });

        const auto saved = json_save_component(mod, id);
        auto       old   = std::string(saved.data(), saved.size());

        const auto replace = [&](std::string_view from, std::string_view to) {
            const auto pos = old.find(from);
            expect(fatal(pos != std::string::npos)) << from;
            old.replace(pos, from.size(), to);
        };
        replace(R"("in-ports": "offset")", R"("in-connection-type": 2)");
        replace(R"("out-ports": "cardinal")", R"("out-connection-type": 1)");
        replace(R"("wrap": "horizontal")", R"("options": "column_cylinder")");

        const auto read = json_load_component(mod, old);
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& grid = ids.grid_components.get(
              ids.components[*read].id.grid_id);
            expect(grid.wrapping == irt::grid_component::wrap::horizontal);
            expect(grid.in_ports == irt::grid_component::port_names::offset);
            expect(grid.out_ports == irt::grid_component::port_names::cardinal);
        });

        expect(same_buffers(saved, json_save_component(mod, *read)));
    };

    "json: the wrappers without component are valid json"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id  = ids.alloc_generic_component();
            auto&      gen = ids.generic_components.get(
              ids.components[id].id.generic_id);
            gen.alloc(irt::dynamics_type::hsm_wrapper);
            gen.alloc(irt::dynamics_type::simulation_wrapper);
            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(read.has_value());
        expect(same_buffers(first, json_save_component(mod, *read)));
    };

    "json: the examples are readable"_test = [] {
        irt::modeling mod;

        const auto examples = (std::filesystem::path(EXAMPLES_DIR)
                                 .parent_path() /
                               "examples")
                                .string();

        mod.write([&](auto& fs, auto&) {
            const auto reg_id = fs.alloc_registred("system", 0);
            fs.registred_paths.get(reg_id).path = irt::path{ examples };
        });

        expect(fatal(mod.fill_components().has_value()));

        mod.read([&](const auto&, const auto& ids) {
            expect(eq(ids.ssize(), 4));

            for (const auto id : ids)
                expect(ids.components[id].file_status ==
                       irt::component_file_status::saved)
                  << ids.components[id].name.sv();
        });
    };

    "modeling: the file status after reading the components"_test = [] {
        auto callback = std::exchange(irt::on_error_callback, nullptr);

        const auto temp_path = irt::temp_directory{ "file-status"sv };
        const auto dir       = std::filesystem::path(temp_path.sv()) / "lib";
        std::filesystem::create_directories(dir);

        const auto write = [&](const char* name, std::string_view json) {
            std::ofstream(dir / name) << json;
        };

        const auto child_of = [](std::string_view file) {
            return fmt::format(R"({{"name": "p", "type": "simple",
                "children": [{{"id": 0, "type": "component",
                "component-type": "simple", "directory": "lib",
                "file": "{}"}}]}})",
                               file);
        };

        write("good.irt", R"({"name": "good", "type": "simple"})");
        write("bad.irt", R"({"name": "bad", "type": )");
        write("uses-good.irt", child_of("good.irt"));
        write("uses-bad.irt", child_of("bad.irt"));

        irt::modeling mod;
        mod.write([&](auto& fs, auto&) {
            const auto reg_id                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.sv();
        });

        auto       journal     = std::make_unique<irt::thread_journal>();
        const auto old_journal = std::exchange(irt::current_journal,
                                               journal.get());
        expect(fatal(mod.fill_components().has_value()));
        irt::current_journal = old_journal;

        // A component waiting for a dependency is not an error: only the
        // malformed file and the one depending on it are reported.
        auto errors = 0;
        for (irt::log_record r; journal->pop(r);) {
            if (r.level != irt::log_level::error)
                continue;

            ++errors;
            expect(r.msg.sv().find("uses-good") == std::string_view::npos)
              << r.msg.sv();
        }
        expect(eq(errors, 2));

        mod
          .read(
            [&](const auto& fs, const auto& ids) {
                expect(eq(ids.ssize(), 4));

                for (const auto id : ids) {
                    const auto* f = fs.file_paths.try_to_get(
                      ids.component_file_paths[id].file);
                    expect(fatal(f != nullptr));

                    const auto readable = f->path.sv() == "good.irt" or
                                          f->path.sv() == "uses-good.irt";
                    expect(ids.components[id].file_status ==
                           (readable ? irt::component_file_status::saved
                                     : irt::component_file_status::unreadable))
                      << f->path.sv();
                }
            });

        irt::on_error_callback = callback;
    };

    "simulation: a wrapper runs its unobserved selections"_test = [] {
        const auto temp_path = irt::temp_directory{ "sim-wrapper"sv };
        const auto dir       = std::filesystem::path(temp_path.sv()) / "lib";
        std::filesystem::create_directories(dir);

        const auto write = [&](const char* name, std::string_view json) {
            std::ofstream(dir / name) << json;
        };

        write("model.irt", R"({"name": "model", "type": "simple",
            "children": [
              {"id": 0, "name": "a", "configurable": true, "type": "constant",
               "dynamics": {"value": 0.0, "offset": 0.0, "type": "constant"}},
              {"id": 1, "name": "b", "configurable": true, "type": "constant",
               "dynamics": {"value": 0.0, "offset": 0.0, "type": "constant"}},
              {"id": 2, "name": "g", "observable": true, "type": "qss1_gain",
               "dynamics": {"k": 1.0}}],
            "connections": [{"type": "internal", "source": 0,
              "port-source": 0, "destination": 2, "port-destination": 0}]})");

        write("project.pirt", R"({"begin": 0.0, "end": 5.0,
            "component-type": "simple", "component-path": "temp",
            "component-directory": "lib", "component-file": "model.irt"})");

        write("sim.irt", R"({"name": "sim", "type": "simulation",
            "path": "temp", "directory": "lib", "file": "project.pirt",
            "factors": [
              {"name": "a", "type": "fixed", "access": ["a"],
               "values": [1.0, 3.0, 2.0]},
              {"name": "b", "type": "fixed", "access": ["b"], "values": [0.0]}],
            "selections": [{"name": "g", "access": ["g"], "criteria": "max"}],
            "objective": {"method": "simple", "type": "maximize",
              "simple-parameters": {"primary": "g"}}})");

        // As in the user files, only the run port of the wrapper is
        // connected: the complete run type does not need an init message.
        write("top.irt", R"({"name": "top", "type": "simple",
            "children": [
              {"id": 0, "type": "simulation_wrapper",
               "dynamics": {"sim": {"path": "temp", "directory": "lib",
                 "file": "sim.irt"}, "run-type": "complete",
                 "factors": 2, "selections": 1}},
              {"id": 1, "type": "constant",
               "dynamics": {"value": 0.0, "offset": 1.0, "type": "constant"}},
              {"id": 2, "name": "best", "observable": true, "type": "counter",
               "dynamics": {}}],
            "connections": [
              {"type": "internal", "source": 1, "port-source": 0,
               "destination": 0, "port-destination": 1},
              {"type": "internal", "source": 0, "port-source": 2,
               "destination": 2, "port-destination": 0}]})");

        irt::modeling mod;
        mod.write([&](auto& fs, auto&) {
            const auto reg_id                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg_id).path = temp_path.sv();
        });
        expect(fatal(mod.fill_components().has_value()));

        irt::project pj;
        mod.read([&](const auto& fs, const auto& ids) {
            auto top = irt::undefined<irt::component_id>();
            for (const auto id : ids)
                if (ids.components[id].name.sv() == "top")
                    top = id;

            expect(fatal(irt::is_defined(top)));

            {
                expect(fatal(pj.set(ids, fs, top).has_value()));
            }
        });

        pj.sim.limits.set_bound(0_t, 5_t);
        expect(fatal(pj.simulation_init(mod).has_value()));

        do {
            expect(fatal(pj.sim.run().has_value()));
        } while (not pj.sim.current_time_expired());

        auto received = false;
        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::counter) {
                const auto& cpt = irt::get_dyn<irt::counter>(mdl);
                received        = cpt.event_number > 0;
                expect(eq(cpt.last_value, 3.0));
            }
        }

        expect(received);
    };

    "simulation: a wrapper with one factor and one selection"_test = [] {
        const auto r = run_wrapper({});

        expect(fatal(r.initialized));
        expect(r.ended);
        expect(eq(r.events, 1));
        expect(eq(r.last_value, 3.0));
    };

    "simulation: a wrapper runs the until run type"_test = [] {
        // The value of the run message is a date of the sub-simulations: the
        // results leave the wrapper at once.
        const auto r = run_wrapper({ .run_type = "until", .run_value = 5.0 });

        expect(fatal(r.initialized));
        expect(r.ended);
        expect(not r.failed);
        expect(eq(r.events, 1));
        expect(eq(r.last_value, 3.0));
    };

    "simulation: a wrapper runs the during run type"_test = [] {
        // The value of the run message is a duration: the results leave the
        // wrapper after it, once.
        const auto r = run_wrapper({ .run_type = "during", .run_value = 2.0 });

        expect(fatal(r.initialized));
        expect(r.ended);
        expect(not r.failed);
        expect(eq(r.events, 1));
        expect(eq(r.last_value, 3.0));
    };

    "simulation: a wrapper runs the bag and time run types"_test = [] {
        for (const auto run_type : { "bag"sv, "time"sv }) {
            const auto r = run_wrapper({ .run_type = run_type });

            expect(fatal(r.initialized)) << run_type;
            expect(r.ended) << run_type;
            expect(not r.failed) << run_type;
            expect(le(r.events, 1)) << run_type;
        }
    };

    "simulation: the weighted sum normalizes each selection alike"_test = [] {
        // Maximize g (weight 0.7) and minimize the same g (weight 0.3): with
        // the same scale for both, the best scenario has the largest g. The
        // global type does not apply, the selections carry the direction.
        for (const auto type : { "maximize"sv, "minimize"sv })
            for (const auto norm : { "z-score"sv, "min-max"sv }) {
                const auto
                  objective = std::string(R"({"method": "weighted-sum",
                "type": ")") + std::string(type) +
                              R"(", "weighted-sum-parameters": {"norm": ")" +
                              std::string(norm) + R"(",
                "types": ["maximize", "minimize"],
                "weights": [0.7, 0.3]}})";

                const auto r = run_wrapper(
                  { .selections    = R"({"name": "g", "access": ["g"],
                    "criteria": "max"}, {"name": "h", "access": ["g"],
                    "criteria": "max"})",
                    .nb_selections = 2,
                    .objective     = objective });

                expect(fatal(r.initialized)) << norm;
                expect(eq(r.events, 1)) << norm;
                expect(eq(r.last_value, 3.0)) << norm;
            }
    };

    "simulation: the epsilon constrained method without candidate"_test = [] {
        const auto r = run_wrapper(
          { .objective = R"({"method": "epsilon-constrained",
              "type": "maximize", "epsilon-constrained-parameters": {
                "epsilons": [100.0], "operations": ["greater-equal"],
                "primary": "g"}})" });

        expect(fatal(r.initialized));
        expect(r.ended);
        expect(eq(r.events, 0));
    };

    "files: remove a file from the disk and the library"_test = [] {
        const auto temp_path = irt::temp_directory{ "remove-file"sv };

        irt::modeling mod;

        mod.write([&](auto& fs, auto&) {
            const auto reg                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg).path = temp_path.sv();

            const auto dir               = fs.alloc_dir(reg);
            fs.dir_paths.get(dir).parent = reg;
            fs.dir_paths.get(dir).path   = "remove-file";
            fs.create_directories(dir);

            const auto file = fs.alloc_file(dir, "a.pirt",
                                            irt::file_type::project_file);

            const auto dir_path = std::filesystem::path(temp_path.sv()) /
                                  "remove-file";
            std::ofstream(dir_path / "a.pirt") << "{}";

            expect(fs.remove_file(file));
            expect(not std::filesystem::exists(dir_path / "a.pirt"));
            expect(not fs.file_paths.exists(file));
            expect(fs.dir_paths.get(dir).children.empty());

            // The system does not remove a directory that is not empty.
            std::filesystem::create_directories(dir_path / "b.pirt" / "sub");
            const auto kept = fs.alloc_file(dir, "b.pirt",
                                            irt::file_type::project_file);
            expect(not fs.remove_file(kept));
            expect(fs.file_paths.exists(kept));
            expect(eq(fs.dir_paths.get(dir).children.size(), 1u));
        });
    };

    "simulation: the factors target the models with a first real"_test = [] {
        using irt::dynamics_type;
        using irt::simulation_component;

        expect(simulation_component::can_be_factor(dynamics_type::constant));
        expect(simulation_component::can_be_factor(dynamics_type::queue));
        expect(simulation_component::can_be_factor(dynamics_type::generator));
        expect(
          simulation_component::can_be_factor(dynamics_type::qss2_integrator));
        expect(not simulation_component::can_be_factor(dynamics_type::counter));
        expect(
          not simulation_component::can_be_factor(dynamics_type::qss1_sum_2));
    };

    "simulation: a wrapper refuses an empty design"_test = [] {
        const auto r = run_wrapper({ .factors = R"({"name": "a",
            "type": "fixed", "access": ["a"], "values": []})" });

        expect(not r.initialized);
    };

    "project: a state machine which reads a source needs one"_test = [] {
        using hsm_t = irt::hierarchical_state_machine;

        // A machine which reads the source in its first state, wrapped with
        // or without a source.
        const auto build = [](const bool with_source) {
            irt::modeling mod;
            irt::project  pj;

            const auto top = mod.write([&](auto&, auto& ids) {
                const auto hsm_id  = ids.alloc_hsm_component();
                auto&      machine = ids.hsm_components
                                       .get(ids.components[hsm_id].id.hsm_id)
                                       .machine;
                expect(!!machine.set_state(0u, hsm_t::invalid_state_id, 1u));
                expect(!!machine.set_state(1u, 0u));
                machine.states[1u].enter_action.set_affect(
                  hsm_t::variable::var_r1, hsm_t::variable::source);

                const auto id    = ids.alloc_generic_component();
                auto&      compo = ids.components[id];
                auto& gen = ids.generic_components.get(compo.id.generic_id);

                compo.srcs.data.reserve(1);
                auto& cst = compo.srcs.alloc_constant_source("values");
                cst.data.emplace_back(1.0);
                const auto src_id = *compo.srcs.data.begin();

                auto& w = gen.alloc(irt::dynamics_type::hsm_wrapper);
                auto& p = gen.children_parameters[gen.children.get_id(w)];
                p.set_hsm_wrapper(ordinal(hsm_id));
                if (with_source)
                    p.integers
                      [irt::hsm_wrapper_tag::source_value] = static_cast<
                      irt::i64>(ordinal(src_id));

                return id;
            });

            irt::status ret = irt::success();
            mod.read([&](const auto& fs, const auto& ids) {
                ret = pj.set(ids, fs, top);
            });
            return ret;
        };

        const auto callback    = irt::on_error_callback;
        irt::on_error_callback = nullptr;
        const auto without     = build(false);
        irt::on_error_callback = callback;

        expect(not without.has_value());
        expect(without.error() ==
               irt::error_code(irt::project_errc::hsm_source_missing));
        expect(build(true).has_value());
    };

    "project: a component that contains itself is refused"_test = [] {
        const auto build = [](const bool through_grid) {
            irt::modeling     mod;
            irt::project      pj;
            irt::component_id top{};

            mod.write([&](auto&, auto& ids) {
                top       = ids.alloc_generic_component();
                auto& gen = ids.generic_components.get(
                  ids.components[top].id.generic_id);
                expect(fatal(gen.grow_children(2)));
                gen.alloc(irt::dynamics_type::counter);

                if (through_grid) {
                    const auto grid = ids.alloc_grid_component();
                    ids.grid_components.get(ids.components[grid].id.grid_id)
                      .resize(2, 2, top);
                    gen.alloc(grid);
                } else {
                    gen.alloc(top);
                }
            });

            const auto callback    = irt::on_error_callback;
            irt::on_error_callback = nullptr;
            irt::status ret        = irt::success();
            mod.read([&](const auto& fs, const auto& ids) {
                ret = pj.set(ids, fs, top);
            });
            irt::on_error_callback = callback;
            return ret;
        };

        for (const auto through_grid : { false, true }) {
            const auto ret = build(through_grid);
            expect(not ret.has_value());
            if (not ret.has_value())
                expect(ret.error() ==
                       irt::error_code(irt::project_errc::component_recursive));
        }
    };

    "modeling: the reading names the files that contain themselves"_test = [] {
        const auto callback = std::exchange(irt::on_error_callback, nullptr);
        const auto restore  = irt::scope_exit(
          [&]() noexcept { irt::on_error_callback = callback; });

        const auto temp_path = irt::temp_directory{ "recursive-files"sv };
        const auto dir       = std::filesystem::path(temp_path.sv()) / "lib";
        std::filesystem::create_directories(dir);

        const auto write = [&](const char* name, const std::string& text) {
            std::ofstream(dir / name) << text;
        };

        const auto simple_with = [](const char* name, const char* child) {
            return std::string(R"({"name": ")") + name +
                   R"(", "type": "simple", "children": [{"id": 0,
                     "type": "component", "component-type": "simple",
                     "directory": "lib", "file": ")" +
                   child + R"("}], "connections": []})";
        };

        write("a.irt", simple_with("a", "b.irt"));
        write("b.irt", simple_with("b", "a.irt"));
        write("self.irt", simple_with("self", "self.irt"));
        write("user.irt", simple_with("user", "a.irt"));
        write("ok.irt", R"({"name": "ok", "type": "simple",
              "children": [], "connections": []})");
        write("net.irt", R"({"name": "net", "type": "graph",
              "graph-type": "dot-file", "dir": "lib", "file": "net.dot"})");
        write("net.dot", R"(graph net {
              0 [component="lib:ok.irt"];
              1 [component="lib:net.irt"];
              0 -- 1;
          })");

        irt::journal_scope journal;
        irt::modeling      mod;
        mod.write([&](auto& fs, auto&) {
            const auto reg                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg).path = temp_path.sv();
        });
        expect(fatal(mod.fill_components().has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto find = [&](std::string_view name) {
                for (const auto id : ids)
                    if (ids.components[id].name.sv() == name)
                        return id;
                return irt::undefined<irt::component_id>();
            };

            const auto status = [&](const irt::component_id id) {
                return ids.exists(id) ? ids.components[id].file_status
                                      : irt::component_file_status::pending;
            };

            const auto ok  = find("ok");
            const auto net = find("net");
            expect(irt::is_loaded(status(ok)));
            expect(status(net) == irt::component_file_status::unreadable);
            expect(irt::is_undefined(ids.find_recursive_child(net)));
            expect(irt::is_undefined(ids.find_recursive_child(ok)));

            // The files in a loop are not read, the graph in a loop is
            // cleared.
            auto unreadable = 0;
            for (const auto id : ids)
                if (ids.components[id].file_status ==
                    irt::component_file_status::unreadable)
                    ++unreadable;
            expect(eq(unreadable, 5));
        });

        auto loops = 0, unreadable_dependency = 0;
        irt::current_journal->for_each([&](const irt::log_record& r) {
            const auto msg = r.msg.sv();
            if (msg.find("contains itself") != std::string_view::npos)
                ++loops;
            if (msg.find("depends on an unreadable") != std::string_view::npos)
                ++unreadable_dependency;
        });

        // a, b, self and net contain themselves, user only uses a.
        expect(eq(loops, 4));
        expect(eq(unreadable_dependency, 1));
    };

    "modeling: the descriptions grow with the components"_test = [] {
        irt::modeling mod;

        mod.write([](auto&, auto& ids) {
            const auto count = 2 * ids.ids.capacity();
            auto       last  = irt::undefined<irt::component_id>();

            for (auto i = 0; i < count; ++i) {
                last = ids.alloc_component();
                expect(fatal(irt::is_defined(last)));
            }

            expect(ge(ids.component_descriptions.ssize(), count));
            ids.component_descriptions[last] = "last";
            expect(ids.component_descriptions[last].sv() == "last");
        });
    };

    "modeling: a copy keeps the content of the component"_test = [] {
        irt::modeling mod;

        mod.write([](auto&, auto& ids) {
            const auto cell = ids.alloc_generic_component();
            const auto in   = ids.components[cell].get_or_add_x("in");

            const auto src  = ids.alloc_grid_component();
            auto&      c    = ids.components[src];
            auto&      grid = ids.grid_components.get(c.id.grid_id);
            grid.resize(2, 2, cell);

            // The removed port leaves a hole before the connected one.
            const auto removed = c.get_or_add_x("removed");
            const auto port    = c.get_or_add_x("port");
            expect(fatal(grid.connect_input(port, 0, 0, in).has_value()));
            c.x.free(removed);

            c.srcs.alloc_constant_source("source");
            c.file_status                   = irt::component_file_status::saved;
            ids.component_descriptions[src] = "description";
            ids.component_colors[src]       = { 1.f, 0.f, 0.f, 1.f };

            const auto copy = ids.copy(src);
            expect(fatal(copy.has_value()));

            const auto& d = ids.components[*copy];
            expect(d.id.grid_id != c.id.grid_id);
            expect(eq(d.x.size(), 1u));

            const auto& copied = ids.grid_components.get(d.id.grid_id);
            expect(fatal(eq(copied.input_connections.size(), 1u)));
            for (const auto& con : copied.input_connections) {
                expect(fatal(d.x.exists(con.x)));
                expect(d.x.template get<irt::port_str>(con.x).sv() == "port");
            }

            expect(eq(d.srcs.data.size(), 1u));
            expect(d.file_status == irt::component_file_status::modified);
            expect(ids.component_descriptions[*copy].sv() == "description");
            expect(eq(ids.component_colors[*copy][1], 0.f));
            expect(is_undefined(ids.component_file_paths[*copy].file));
        });
    };

    "modeling: the users of a file are found"_test = [] {
        irt::modeling mod;

        mod.write([](auto& fs, auto& ids) {
            const auto reg = fs.alloc_registred("r", 0);
            const auto dir = fs.alloc_dir(reg, "d");

            const auto add_file = [&](const char* name, const auto type) {
                return fs.alloc_file(dir, name, type);
            };

            const auto dot = add_file("a.dot", irt::file_type::dot_file);
            const auto csv = add_file("a.csv", irt::file_type::data_file);
            const auto bin = add_file("a.bin", irt::file_type::binary_file);
            const auto pj  = add_file("a.pirt", irt::file_type::project_file);

            const auto graph = ids.alloc_graph_component();
            const auto text  = ids.alloc_generic_component();
            const auto data  = ids.alloc_generic_component();
            const auto sim   = ids.alloc_sim_component();

            for (const auto id : { dot, csv, bin, pj })
                expect(irt::is_undefined(ids.find_file_user(id)));
            expect(irt::is_undefined(
              ids.find_file_user(irt::undefined<irt::file_path_id>())));

            graph_of(
              ids, ids.graph_components.get(ids.components[graph].id.graph_id))
              .file                                                       = dot;
            ids.components[text].srcs.alloc_text_source("t").file         = csv;
            ids.components[data].srcs.alloc_binary_source("b").file       = bin;
            ids.sim_components.get(ids.components[sim].id.sim_id).file_id = pj;

            expect(ids.find_file_user(dot) == graph);
            expect(ids.find_file_user(csv) == text);
            expect(ids.find_file_user(bin) == data);
            expect(ids.find_file_user(pj) == sim);
        });
    };

    "modeling: the user of a component is found"_test = [] {
        irt::modeling mod;

        mod.write([](auto& fs, auto& ids) {
            const auto add_generic = [&ids]() {
                const auto id  = ids.alloc_generic_component();
                auto&      gen = ids.generic_components.get(
                  ids.components[id].id.generic_id);
                expect(fatal(gen.grow_children(2)));
                return id;
            };

            const auto generic_of = [&ids](const auto id) -> auto& {
                return ids.generic_components.get(
                  ids.components[id].id.generic_id);
            };

            const auto child = add_generic();
            const auto user  = add_generic();
            generic_of(user).alloc(child);
            expect(ids.find_user(child) == user);
            expect(irt::is_undefined(ids.find_user(user)));

            const auto cell = add_generic();
            const auto grid = ids.alloc_grid_component();
            ids.grid_components.get(ids.components[grid].id.grid_id)
              .resize(2, 2, cell);
            expect(ids.find_user(cell) == grid);

            const auto wrap = [&](const irt::dynamics_type type,
                                  const auto index, const auto used) {
                const auto id  = add_generic();
                auto&      gen = generic_of(id);
                auto&      ch  = gen.alloc(type);
                gen.children_parameters[gen.children.get_id(ch)]
                  .integers[index] = irt::ordinal(used);
                return id;
            };

            const auto hsm = ids.alloc_hsm_component();
            const auto sim = ids.alloc_sim_component();
            expect(irt::is_undefined(ids.find_user(hsm)));

            const auto hsm_user = wrap(irt::dynamics_type::hsm_wrapper,
                                       irt::hsm_wrapper_tag::id, hsm);
            const auto sim_user = wrap(irt::dynamics_type::simulation_wrapper,
                                       irt::simulation_wrapper_tag::id, sim);
            expect(ids.find_user(hsm) == hsm_user);
            expect(ids.find_user(sim) == sim_user);

            // The component is the top of the project of a simulation.
            const auto top     = add_generic();
            const auto sim_top = ids.alloc_sim_component();
            auto& s = ids.sim_components.get(ids.components[sim_top].id.sim_id);
            expect(fatal(s.pj.set(ids, fs, top).has_value()));
            expect(ids.find_user(top) == sim_top);
        });
    };

    "modeling: a component is removed with its description"_test = [] {
        const auto temp_path = irt::temp_directory{ "remove-files"sv };
        const auto dir       = std::filesystem::path(temp_path.sv()) / "lib";
        std::filesystem::create_directories(dir);

        for (const auto* name :
             { "a.irt", "a.desc", "b.irt", "c.irt", "c.desc", "d.desc" })
            std::ofstream(dir / name) << "text";

        irt::modeling mod;
        mod.write([&](auto& fs, auto&) {
            const auto reg                   = fs.alloc_registred("temp", 0);
            fs.registred_paths.get(reg).path = temp_path.sv();
            fs.browse_registreds();

            // Saved after the reading of the directory.
            std::ofstream(dir / "b.desc") << "text";

            const auto find = [&](const std::string_view name) {
                return fs.find_file("temp", "lib", name, reg);
            };

            expect(fs.remove_component_files(find("a.irt")));
            expect(fs.remove_component_files(find("b.irt")));
            expect(not fs.remove_component_files(find("d.desc")));

            for (const auto* name : { "a.irt", "a.desc", "b.irt", "b.desc" })
                expect(not std::filesystem::exists(dir / name)) << name;
            for (const auto* name : { "c.irt", "c.desc", "d.desc" })
                expect(std::filesystem::exists(dir / name)) << name;

            expect(irt::is_undefined(find("a.irt")));
            expect(irt::is_undefined(find("a.desc")));
            expect(irt::is_defined(find("c.desc")));
        });
    };

    "modeling: a registred path that can not be read is flagged"_test = [] {
        const auto temp_path = irt::temp_directory{ "registred-flags"sv };
        const auto missing = (std::filesystem::path(temp_path.sv()) / "missing")
                               .string();

        irt::modeling mod;
        mod.write([&](auto& fs, auto&) {
            const auto good                   = fs.alloc_registred("good", 0);
            const auto bad                    = fs.alloc_registred("bad", 0);
            fs.registred_paths.get(good).path = temp_path.sv();
            fs.registred_paths.get(bad).path  = std::string_view(missing);
            fs.browse_registreds();

            const auto flag = irt::fs_flag::access_error;
            expect(not fs.registred_paths.get(good).flags[flag]);
            expect(fs.registred_paths.get(bad).flags[flag]);

            std::filesystem::create_directories(missing);
            fs.browse_registreds();
            expect(not fs.registred_paths.get(bad).flags[flag]);
        });
    };

    "json: the scale of the ta of a generator survives a round trip"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id    = ids.alloc_generic_component();
            auto&      compo = ids.components[id];
            auto&      gen   = ids.generic_components.get(compo.id.generic_id);

            compo.srcs.data.reserve(1);
            auto& rnd         = compo.srcs.alloc_random_source("rnd");
            rnd.type          = irt::distribution_type::exponential;
            rnd.reals[0]      = 1.0;
            const auto src_id = *compo.srcs.data.begin();

            auto& scaled = gen.alloc(irt::dynamics_type::generator);
            gen.children_parameters[gen.children.get_id(scaled)]
              .set_generator_ta(src_id)
              .set_generator_ta_scale(2.5);

            auto& plain = gen.alloc(irt::dynamics_type::generator);
            gen.children_parameters[gen.children.get_id(plain)]
              .clear()
              .set_generator_ta(src_id);

            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& gen = ids.generic_components.get(
              ids.components[*read].id.generic_id);

            int scaled = 0;
            int plain  = 0;
            for (const auto& child : gen.children) {
                const auto&
                  p = gen.children_parameters[gen.children.get_id(child)];
                const auto flags = irt::bitflags<irt::generator::option>(
                  p.integers[irt::generator_tag::i_options]);

                expect(flags[irt::generator::option::ta_use_source]);
                if (flags[irt::generator::option::ta_source_scaled]) {
                    expect(eq(p.reals[irt::generator_tag::sigma], 2.5));
                    ++scaled;
                } else {
                    ++plain;
                }
            }
            expect(eq(scaled, 1));
            expect(eq(plain, 1));
        });

        expect(same_buffers(first, json_save_component(mod, *read)));
    };

    "json: the fifo of the queues survives a round trip"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id    = ids.alloc_generic_component();
            auto&      compo = ids.components[id];
            auto&      gen   = ids.generic_components.get(compo.id.generic_id);

            const auto alloc = [&](irt::dynamics_type type,
                                   irt::fifo_overflow overflow,
                                   irt::i32           capacity) {
                auto& child = gen.alloc(type);
                gen.children_parameters[gen.children.get_id(
                  child)]   = irt::parameter(type).set_queue_fifo(overflow,
                                                                  capacity);
            };

            alloc(irt::dynamics_type::queue, irt::fifo_overflow::forget, 7);
            alloc(irt::dynamics_type::dynamic_queue,
                  irt::fifo_overflow::replace_first, 8);
            alloc(irt::dynamics_type::priority_queue, irt::fifo_overflow::error,
                  9);

            return id;
        });

        const auto first = json_save_component(mod, id);
        const auto read  = json_load_component(
          mod, std::string_view(first.data(), first.size()));
        expect(fatal(read.has_value()));

        mod.read([&](const auto&, const auto& ids) {
            const auto& gen = ids.generic_components.get(
              ids.components[*read].id.generic_id);

            int found = 0;
            for (const auto& child : gen.children) {
                const auto&
                  p = gen.children_parameters[gen.children.get_id(child)];
                const auto overflow = p.integers[irt::queue_tag::i_overflow];
                const auto capacity = p.integers[irt::queue_tag::i_capacity];

                switch (child.id.mdl_type) {
                case irt::dynamics_type::queue:
                    expect(overflow == ordinal(irt::fifo_overflow::forget));
                    expect(capacity == 7);
                    ++found;
                    break;
                case irt::dynamics_type::dynamic_queue:
                    expect(overflow ==
                           ordinal(irt::fifo_overflow::replace_first));
                    expect(capacity == 8);
                    ++found;
                    break;
                case irt::dynamics_type::priority_queue:
                    expect(overflow == ordinal(irt::fifo_overflow::error));
                    expect(capacity == 9);
                    ++found;
                    break;
                default:
                    break;
                }
            }
            expect(eq(found, 3));
        });

        expect(same_buffers(first, json_save_component(mod, *read)));
    };

    "json: a connection to an unknown port of a model is refused"_test = [] {
        irt::modeling mod;

        const auto id = mod.write([&](auto&, auto& ids) {
            const auto id  = ids.alloc_generic_component();
            auto&      gen = ids.generic_components.get(
              ids.components[id].id.generic_id);

            auto& cst = gen.alloc(irt::dynamics_type::constant);
            auto& g   = gen.alloc(irt::dynamics_type::generator);
            gen.children_parameters[gen.children.get_id(cst)] = irt::parameter(
              irt::dynamics_type::constant);
            gen.children_parameters[gen.children.get_id(g)] = irt::parameter(
              irt::dynamics_type::generator);

            irt::connection::port src, dst;
            src.model = 0;
            dst.model = irt::generator::x_t;
            expect(gen.connect(cst, src, g, dst).has_value());

            return id;
        });

        const auto first = json_save_component(mod, id);
        auto       json  = std::string(first.data(), first.size());
        expect(fatal(json_load_component(mod, json).has_value()));

        // The generator has two input ports since the removal of add-tr and
        // mult-tr: an old file connected to them is refused.
        const auto old_port = std::string(R"("port-destination": 1)");
        const auto pos      = json.find(old_port);
        expect(fatal(pos != std::string::npos));
        json.replace(pos, old_port.size(), R"("port-destination": 2)");

        const auto callback = std::exchange(irt::on_error_callback, nullptr);
        expect(not json_load_component(mod, json).has_value());
        irt::on_error_callback = callback;
    };

    "json: the malformed files are refused"_test = [] {
        auto callback = std::exchange(irt::on_error_callback, nullptr);

        irt::modeling mod;

        const std::string_view malformed[] = {
            R"([])",
            R"({"name": "a", "type": "hsm",
                "states": [{"id": 999}]})",
            R"({"name": "a", "type": "hsm",
                "constants": [1, 2, 3, 4, 5, 6, 7, 8, 9]})",
            R"({"name": "a", "type": "grid", "rows": 1, "columns": 1,
                "children": [{"component-type": "none"}],
                "connections": [{"type": "input", "col": 0,
                                 "id": "in", "x": "in"}]})",
            R"({"name": "a", "type": "simple",
                "children": [{"id": 0, "type": "counter",
                              "dynamics": {"observation-type": "bad"}}]})",
            R"({"name": "a", "type": "simple",
                "children": [{"id": 0, "type": "simulation_wrapper",
                              "dynamics": {"run-type": "bad"}}]})",
            R"({"name": "a", "type": "simple",
                "children": [{"id": 0, "type": "time_func",
                              "dynamics": {"function": "bad"}}]})",
        };

        for (const auto json : malformed)
            expect(json_load_component(mod, json).has_error()) << json;

        irt::on_error_callback = callback;
    };

    "project: the commands are applied between two steps"_test = [] {
        // The test checks errors: no breakpoint on them.
        const auto callback = std::exchange(irt::on_error_callback, nullptr);
        const auto restore  = irt::scope_exit(
          [&]() noexcept { irt::on_error_callback = callback; });

        irt::modeling mod;

        const auto compo_id = mod.write([&](auto&, auto& ids) {
            const auto compo_id = ids.alloc_generic_component();
            auto&      compo    = ids.components[compo_id];
            auto&      gen = ids.generic_components.get(compo.id.generic_id);

            auto& c = gen.alloc(irt::dynamics_type::constant);
            auto& n = gen.alloc(irt::dynamics_type::counter);

            gen.children_names[gen.children.get_id(c)] = "in";
            gen.children_names[gen.children.get_id(n)] = "cnt";
            gen.children_parameters[gen.children.get_id(c)].set_constant(1.0,
                                                                         0.0);

            expect(
              gen.connect(c, { .model = 0 }, n, { .model = 0 }).has_value());
            return compo_id;
        });

        irt::project pj;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, compo_id).has_value()));
        });

        pj.sim.limits.set_bound(0_t, 100_t);
        expect(fatal(pj.simulation_init(mod).has_value()));

        auto cst_id = irt::undefined<irt::model_id>();
        auto cnt_id = irt::undefined<irt::model_id>();
        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::constant)
                cst_id = pj.sim.models.get_id(mdl);
            if (mdl.type == irt::dynamics_type::counter)
                cnt_id = pj.sim.models.get_id(mdl);
        }
        expect(fatal(irt::is_defined(cst_id) and irt::is_defined(cnt_id)));

        const auto& cnt = irt::get_dyn<irt::counter>(pj.sim.models.get(cnt_id));

        const auto send = [](irt::model_id id, irt::real value) {
            return irt::command{ .type = irt::command_type::send_message,
                                 .data{ .send_message{ .mdl_id = id,
                                                       .value  = value } } };
        };

        const auto apply = [&](irt::command_queue& q) {
            return [&pj, &q]() noexcept { return pj.apply_commands(q); };
        };

        irt::command_queue     queue;
        irt::simulation_player player(pj.sim);

        // Not started: the simulation can not be edited.
        expect(queue.push(send(cst_id, 2.0)));
        expect(player.edit(apply(queue)).has_error());
        expect(not queue.empty()); // the commands wait for a started player

        queue.consume([](const auto&) noexcept {});
        expect(queue.empty());

        expect(fatal(player.start().has_value()));
        expect(fatal(
          player.advance_until(10.0_t, std::chrono::seconds(60)).has_value()));
        expect(eq(cnt.event_number, 1));
        expect(eq(cnt.last_value, 1.0));
        expect(eq(player.current_time(), 10.0_t));

        // The constant sends the new value at the current date, in the next
        // step: the clock does not move.
        expect(queue.push(send(cst_id, 3.5)));
        expect(fatal(player.edit(apply(queue)).has_value()));
        expect(queue.empty());
        expect(not player.can_step_back()); // the history is forgotten
        expect(eq(player.earliest_step(), player.step()));

        expect(fatal(
          player.advance_until(10.0_t, std::chrono::seconds(60)).has_value()));
        expect(eq(cnt.event_number, 2));
        expect(eq(cnt.last_value, 3.5));
        expect(eq(player.current_time(), 10.0_t));

        // A command that fails does not stop the next ones: the first error
        // is returned.
        expect(queue.push(send(cnt_id, 1.0)));
        expect(
          queue.push(send(cst_id, std::numeric_limits<double>::quiet_NaN())));
        expect(queue.push(send(cst_id, 7.0)));

        const auto ret = player.edit(apply(queue));
        expect(fatal(ret.has_error()));
        expect(ret.error() ==
               irt::error_code(irt::simulation_errc::command_model_error));
        expect(queue.empty());

        // Without history an edition takes no snapshot.
        expect(fatal(player.keep_history(false).has_value()));
        expect(fatal(
          player.advance_until(20.0_t, std::chrono::seconds(60)).has_value()));
        expect(eq(cnt.event_number, 3));
        expect(eq(cnt.last_value, 7.0));

        expect(queue.push(send(cst_id, -1.0)));
        expect(fatal(player.edit(apply(queue)).has_value()));
        expect(fatal(
          player.advance_until(30.0_t, std::chrono::seconds(60)).has_value()));
        expect(eq(cnt.event_number, 4));
        expect(eq(cnt.last_value, -1.0));

        // The edition holds the lock of the structure: the views can not
        // read the simulation meanwhile. The count tells them to rebuild.
        const auto count  = player.edit_count();
        bool       locked = false;
        expect(fatal(player
                       .edit([&]() noexcept -> irt::status {
                           locked = not player.try_lock_structure();
                           return irt::success();
                       })
                       .has_value()));
        expect(locked);
        expect(player.try_lock_structure().owns_lock());
        expect(eq(player.edit_count(), count + 1));

        // A copy joins the tree node of its source.
        const auto  tn_id  = pj.tn_head();
        const auto* tn_ptr = pj.tree_nodes.try_to_get(tn_id);
        expect(fatal(tn_ptr != nullptr));
        const auto& tn       = *tn_ptr;
        const auto  children = tn.children.size();
        expect(queue.push(irt::command{
          .type = irt::command_type::copy_model,
          .data{ .copy_model{ .tn_id = tn_id, .mdl_id = cst_id } } }));
        expect(fatal(player.edit(apply(queue)).has_value()));
        expect(eq(tn.children.size(), children + 1));
        expect(pj.sim.models.try_to_get(tn.children.back().mdl) != nullptr);
        expect(pj.sim.models.get(tn.children.back().mdl).type ==
               irt::dynamics_type::constant);

        // A finalized simulation can not be edited.
        while (not player.finished())
            expect(fatal(player.advance(std::chrono::seconds(60)).has_value()));
        expect(player.finalized());
        expect(queue.push(send(cst_id, 1.0)));
        expect(player.edit(apply(queue)).has_error());
        expect(eq(player.edit_count(), count + 2)); // a refused edition

        // The simulation built again has new models.
        player.reset();
        expect(eq(player.edit_count(), count + 3));
    };

    "project: the journal replays the editions"_test = [] {
        // The test checks errors: no breakpoint on them.
        const auto callback = std::exchange(irt::on_error_callback, nullptr);
        const auto restore  = irt::scope_exit(
          [&]() noexcept { irt::on_error_callback = callback; });

        irt::modeling mod;

        const auto compo_id = mod.write([&](auto&, auto& ids) {
            const auto compo_id = ids.alloc_generic_component();
            auto&      compo    = ids.components[compo_id];
            auto&      gen = ids.generic_components.get(compo.id.generic_id);

            auto& c = gen.alloc(irt::dynamics_type::constant);
            auto& n = gen.alloc(irt::dynamics_type::counter);

            gen.children_names[gen.children.get_id(c)] = "in";
            gen.children_names[gen.children.get_id(n)] = "cnt";
            c.flags = irt::child_flags::configurable; // named in the json
            gen.children_parameters[gen.children.get_id(c)].set_constant(1.0,
                                                                         0.0);

            expect(
              gen.connect(c, { .model = 0 }, n, { .model = 0 }).has_value());
            return compo_id;
        });

        irt::project pj;
        mod.read([&](const auto& fs, const auto& ids) {
            expect(fatal(pj.set(ids, fs, compo_id).has_value()));
        });

        pj.sim.limits.set_bound(0_t, 100_t);
        expect(fatal(pj.simulation_init(mod).has_value()));

        auto cst_id = irt::undefined<irt::model_id>();
        auto cnt_id = irt::undefined<irt::model_id>();
        for (const auto& mdl : pj.sim.models) {
            if (mdl.type == irt::dynamics_type::constant)
                cst_id = pj.sim.models.get_id(mdl);
            if (mdl.type == irt::dynamics_type::counter)
                cnt_id = pj.sim.models.get_id(mdl);
        }
        expect(fatal(irt::is_defined(cst_id) and irt::is_defined(cnt_id)));

        const auto send = [](irt::model_id id, irt::real value) {
            return irt::command{ .type = irt::command_type::send_message,
                                 .data{ .send_message{ .mdl_id = id,
                                                       .value  = value } } };
        };

        irt::command_queue     queue;
        irt::command_journal   journal(pj);
        irt::simulation_player player(pj.sim);
        player.set_edition_replay(&journal);

        const auto edit = [&](irt::real value) {
            expect(queue.push(send(cst_id, value)));
            return player.edit(
              [&]() noexcept { return journal.apply(queue, player.step()); });
        };

        const auto cnt_is = [&](irt::i64 n, irt::real last) {
            const auto& c = irt::get_dyn<irt::counter>(
              pj.sim.models.get(cnt_id));
            return c.event_number == n and c.last_value == last;
        };

        // Step 1 at 0: 1.0. Edition at 10 (the clock waits), step 2: 3.5.
        // Edition at 20, step 3: 7.0.
        expect(fatal(player.start().has_value()));
        expect(fatal(
          player.advance_until(10.0_t, std::chrono::seconds(60)).has_value()));
        expect(fatal(edit(3.5).has_value()));
        expect(fatal(
          player.advance_until(20.0_t, std::chrono::seconds(60)).has_value()));
        expect(fatal(edit(7.0).has_value()));
        expect(fatal(
          player.advance_until(25.0_t, std::chrono::seconds(60)).has_value()));

        expect(eq(player.step(), 3u));
        expect(cnt_is(3, 7.0));
        expect(eq(journal.entries().size(), 2u));
        expect(player.can_step_back()); // the history is kept

        // Back: the state of a step holds its editions.
        expect(fatal(player.step_back().has_value()));
        expect(eq(player.step(), 2u));
        expect(cnt_is(2, 3.5));
        expect(eq(player.current_time(), 20.0_t));

        // From the step 0: the replay does the editions again.
        expect(fatal(player.go_to(0).has_value()));
        expect(cnt_is(0, 0.0));
        expect(fatal(player.go_to(3).has_value()));
        expect(cnt_is(3, 7.0));
        expect(eq(player.current_time(), 20.0_t));

        // A new edition at the step 1 replaces the future.
        expect(fatal(player.go_to(1).has_value()));
        expect(eq(player.current_time(), 10.0_t));
        expect(fatal(edit(9.0).has_value()));
        expect(eq(journal.entries().size(), 2u)); // 3.5 and 9.0 at the step 1
        expect(eq(player.furthest_step(), 1u));
        expect(fatal(player.step_forward().has_value()));
        expect(cnt_is(2, 9.0));

        // A new game with the same journal: advance_until() waits for the
        // date of an edition.
        expect(fatal(player.start().has_value()));
        expect(fatal(
          player.advance_until(5.0_t, std::chrono::seconds(60)).has_value()));
        expect(eq(player.step(), 1u));
        expect(eq(player.current_time(), 5.0_t));
        expect(cnt_is(1, 1.0));

        expect(fatal(
          player.advance_until(15.0_t, std::chrono::seconds(60)).has_value()));
        expect(eq(player.step(), 2u));
        expect(cnt_is(2, 9.0));

        // An edition at the step 0 is in the first keyframe.
        journal.clear();
        expect(fatal(player.start().has_value()));
        expect(fatal(edit(2.0).has_value()));
        expect(fatal(player.step_forward().has_value()));
        expect(cnt_is(1, 2.0));
        expect(fatal(player.go_to(0).has_value()));
        expect(fatal(player.step_forward().has_value()));
        expect(cnt_is(1, 2.0));
        expect(fatal(player.start().has_value()));
        expect(fatal(player.step_forward().has_value()));
        expect(cnt_is(1, 2.0));

        // The journal in json, read for a new build of the simulation, gives
        // the same game.
        journal.clear();
        expect(fatal(player.start().has_value()));
        expect(fatal(
          player.advance_until(10.0_t, std::chrono::seconds(60)).has_value()));
        expect(fatal(edit(5.0).has_value()));
        expect(fatal(
          player.advance_until(20.0_t, std::chrono::seconds(60)).has_value()));
        expect(cnt_is(2, 5.0));

        const auto json = irt::save_journal(pj, journal);
        expect(fatal(json.has_value()));
        const auto text = std::string_view(json->data(), json->size());
        expect(text.find("\"name\":\"in\"") != std::string_view::npos)
          << text; // the constant is named, not numbered

        expect(fatal(pj.simulation_init(mod).has_value()));
        irt::command_journal   read(pj);
        irt::simulation_player again(pj.sim);
        again.set_edition_replay(&read);
        expect(
          fatal(irt::load_journal(
                  pj, read, std::span<const char>(json->data(), json->size()))
                  .has_value()));
        expect(eq(read.entries().size(), 1u));
        expect(fatal(again.start().has_value()));
        expect(fatal(
          again.advance_until(20.0_t, std::chrono::seconds(60)).has_value()));
        expect(eq(again.step(), 2u));
        expect(cnt_is(2, 5.0));

        const auto bad = [&](std::string_view j) {
            return irt::load_journal(pj, read,
                                     std::span<const char>(j.data(), j.size()));
        };
        expect(bad("[1, 2]").error() ==
               irt::error_code(irt::project_errc::journal_format_error));
        expect(
          bad(R"({"commands": [{"step": 1, "time": 0, "type": "send-message",
                    "model": {"tree-node": [], "name": "nope"}, "value": 1}]})")
            .error() ==
          irt::error_code(irt::project_errc::journal_model_error));
        expect(
          bad(R"({"commands": [{"step": 1, "time": 0, "type": "send-message",
                    "model": {"tree-node": [], "name": "cnt"}, "value": 1}]})")
            .error() ==
          irt::error_code(irt::project_errc::journal_model_error));

        // Without history the editions are recorded too.
        journal.clear();
        expect(fatal(player.start().has_value()));
        expect(fatal(player.keep_history(false).has_value()));
        expect(fatal(
          player.advance_until(10.0_t, std::chrono::seconds(60)).has_value()));
        expect(fatal(edit(4.0).has_value()));
        expect(eq(journal.entries().size(), 1u));
        expect(eq(journal.entries()[0].step, 1u));
        expect(eq(journal.entries()[0].t, 10.0_t));
    };

    "command_queue"_test = [] {
        irt::command_queue queue;
        expect(queue.empty());

        for (std::size_t i = 0; i < irt::command_queue::capacity; ++i)
            expect(queue.push(irt::command{
              .type = irt::command_type::send_message,
              .data{ .send_message{ .mdl_id = irt::model_id{ i },
                                    .value  = static_cast<irt::real>(i) } } }));

        expect(not queue.push(irt::command{}));

        std::size_t n = 0;

        queue.clear();
        expect(queue.empty());
        queue.consume([&](const irt::command&) noexcept { ++n; });
        expect(eq(n, 0u));

        for (std::size_t i = 0; i < irt::command_queue::capacity; ++i)
            expect(queue.push(irt::command{
              .type = irt::command_type::send_message,
              .data{ .send_message{ .mdl_id = irt::model_id{ i },
                                    .value  = static_cast<irt::real>(i) } } }));

        queue.consume([&](const irt::command& cmd) noexcept {
            expect(eq(cmd.data.send_message.value, static_cast<irt::real>(n)));
            ++n;
        });
        expect(eq(n, irt::command_queue::capacity));
        expect(queue.empty());

        // The counters wrap around the buffer.
        for (int round = 0; round < 3; ++round) {
            for (int i = 0; i < 40; ++i)
                expect(queue.push(irt::command{}));
            n = 0;
            queue.consume([&](const irt::command&) noexcept { ++n; });
            expect(eq(n, 40u));
        }

        // One producer and one consumer in two threads.
        std::atomic<bool> done{ false };
        std::size_t       received = 0;
        constexpr int     total    = 10000;

        std::thread consumer([&] {
            for (;;) {
                const bool finished = done.load();
                queue.consume([&](const irt::command& cmd) noexcept {
                    expect(eq(cmd.data.send_message.value,
                              static_cast<irt::real>(received)));
                    ++received;
                });
                if (finished and queue.empty())
                    return;
            }
        });

        for (int i = 0; i < total;) {
            if (queue.push(
                  irt::command{ .type = irt::command_type::send_message,
                                .data{ .send_message{
                                  .mdl_id = irt::model_id{ 0 },
                                  .value  = static_cast<irt::real>(i) } } }))
                ++i;
        }

        done = true;
        consumer.join();
        expect(eq(received, static_cast<std::size_t>(total)));
    };

    "graph name_suffix ignores duplicated edges"_test = [] {
        irt::modeling mod;

        mod.write([&](auto&, auto& ids) {
            const auto c_id = ids.alloc_generic_component();
            auto&      c    = ids.components[c_id];
            c.get_or_add_y("M");
            c.get_or_add_x("M_0");
            c.get_or_add_x("M_1");

            irt::graph_component g;
            g.type = irt::graph_component::connection_type::name_suffix;
            expect(fatal(ids.graphs.can_alloc(1) or
                         ids.graphs.template grow<2, 1>()));
            g.g_id = ids.graphs.get_id(ids.graphs.alloc());

            const auto a = graph_of(ids, g).alloc_node();
            const auto b = graph_of(ids, g).alloc_node();
            expect(a.has_value() and b.has_value()) << fatal;
            graph_of(ids, g).node_components[*a] = c_id;
            graph_of(ids, g).node_components[*b] = c_id;

            expect(graph_of(ids, g).alloc_edge(*a, *b).has_value());
            expect(graph_of(ids, g).alloc_edge(*a, *b).has_value());
            expect(graph_of(ids, g).alloc_edge(*b, *a).has_value());

            irt::data_array<irt::graph_component::child, irt::child_id> cache;
            irt::data_array<irt::connection, irt::connection_id>        cons;
            irt::vector<irt::name_str>                                  names;

            expect(g.build_cache(ids, cache, cons, names).has_value());
            expect(eq(cache.ssize(), 2));
            expect(eq(cons.ssize(), 4));
        });
    };
}
