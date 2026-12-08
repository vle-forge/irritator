// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "leaf.hpp"

#include <irritator/dot-parser.hpp>
#include <irritator/format.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

namespace irt::leaf {

namespace {

/// The exchange coefficient with each neighbour and the loss of a cell:
/// X' = a·Σ X_neighbours - b·X.
constexpr real exchange = 0.1;
constexpr real loss     = 1.0;

/// About 5 000 cells: a midvein as thin as a secondary vein keeps the vascular
/// cells from filling the half square millimetre.
parameters small_leaf_parameters() noexcept
{
    parameters p;
    p.leaf_area_mm2   = 0.5f;
    p.secondary_pairs = 2;
    p.veins[0]        = p.veins[1];
    return p;
}

component_id build_cell(component_access& ids, const cell_type type) noexcept
{
    const auto compo_id = ids.alloc_generic_component();
    auto&      compo    = ids.components[compo_id];
    auto&      gen      = ids.generic_components.get(compo.id.generic_id);

    compo.name = cell_type_names[ordinal(type)];

    auto& sum = gen.alloc(dynamics_type::qss3_wsum_2);
    auto& X   = gen.alloc(dynamics_type::qss3_integrator);
    X.flags.set(child_flags::configurable);
    X.flags.set(child_flags::observable);

    const auto sum_id          = gen.children.get_id(sum);
    const auto X_id            = gen.children.get_id(X);
    gen.children_names[sum_id] = "sum";
    gen.children_names[X_id]   = "X";
    gen.children_parameters[sum_id].set_wsum2(exchange, -loss);
    gen.children_parameters[X_id].set_integrator(
      type == cell_type::stomata ? 1.0 : 0.0, 0.01);

    const auto x                         = compo.get_or_add_x("n");
    const auto y                         = compo.get_or_add_y("n");
    compo.x.template get<port_option>(x) = port_option::sum;

    (void)gen.connect_input(x, sum, { .model = 0 });
    (void)gen.connect(X, { .model = 0 }, sum, { .model = 1 });
    (void)gen.connect(sum, { .model = 0 }, X, { .model = 0 });
    (void)gen.connect_output(y, X, { .model = 0 });

    ids.component_descriptions[compo_id] = description_str(format_n<1024>(
      "A {} cell of the leaf with a simple diffusion model, to replace with "
      "the model of the cell: X' = {} * sum of X of the neighbours on the "
      "input "
      "port n - {} * X, X sent on the output port n. X starts at {}.",
      cell_type_names[ordinal(type)], exchange, loss,
      type == cell_type::stomata ? 1 : 0));

    return compo_id;
}

/// The cell graph written by the generator then read by the dot parser: the
/// nodes refer to the cell components by their file `system:leaf:<type>.irt`.
expected<graph> read_leaf(modeling& mod) noexcept
{
    leaf_graph g;
    irt_check(g.generate(small_leaf_parameters()));

    auto tmp = file::open_tmp();
    if (not tmp)
        return tmp.error();

    output_options opt;
    opt.class_prefix = "system:leaf:";
    opt.geometry     = false;
    irt_check(write_dot(g, *tmp, opt));

    const auto text = tmp->read_entire_file();

    return mod.files.read([&](const auto& fs, auto) {
        return mod.ids.read([&](const auto& ids, auto) {
            return parse_dot_buffer(fs, ids,
                                    std::string_view(text.data(), text.size()));
        });
    });
}

/// The first stomata and its neighbours.
vector<name_str> observed_cells(const graph_component& g,
                                const component_id     stomata) noexcept
{
    vector<name_str> names;

    for (const auto v : g.g.nodes) {
        if (g.g.node_components[v] != stomata)
            continue;

        names.emplace_back(g.make_unique_name_id(v));
        for (const auto e : g.g.edges) {
            const auto& ends = g.g.edges_nodes[e];
            if (ends[0].first == v)
                names.emplace_back(g.make_unique_name_id(ends[1].first));
            else if (ends[1].first == v)
                names.emplace_back(g.make_unique_name_id(ends[0].first));
        }
        break;
    }

    return names;
}

} // namespace

status generate(const std::string_view dir) noexcept
{
    modeling   mod;
    const auto reg = make_registred_dir(mod, "system", dir);
    if (not reg)
        return reg.error();

    const auto dir_id = make_dir(mod, *reg, "leaf");
    if (not dir_id)
        return dir_id.error();

    std::array<component_id, cell_type_count> cells{};
    for (std::size_t i = 0; i < cell_type_count; ++i) {
        const auto type = static_cast<cell_type>(i);
        cells[i]        = mod.ids.write(
          [&](auto& ids) { return build_cell(ids, type); });

        const auto file = format_n<32>("{}.irt", cell_type_names[i]);
        if (auto ret = save_component(mod, *dir_id, cells[i], file.sv());
            not ret)
            return ret.error();
    }

    auto leaf = read_leaf(mod);
    if (not leaf)
        return leaf.error();

    const auto dot_file = mod.files.write([&](auto& fs) {
        return fs.alloc_file(*dir_id, "leaf.dot", file_type::dot_file);
    });
    if (is_undefined(dot_file))
        return make_error(modeling_errc::file_error);

    vector<name_str> observed;
    const auto       top = mod.ids.write([&](auto& ids) {
        const auto compo_id = ids.alloc_graph_component();
        auto&      compo    = ids.components[compo_id];
        auto&      g        = ids.graph_components.get(compo.id.graph_id);

        compo.name = "leaf";
        g.g_type   = graph_component::graph_type::dot_file;
        g.dot.file = dot_file;
        g.type     = graph_component::connection_type::name;
        g.g        = std::move(*leaf);
        g.update_position();

        observed = observed_cells(g, cells[ordinal(cell_type::stomata)]);

        ids.component_descriptions[compo_id] = description_str(
          "A leaf of Arabidopsis thaliana of 0.5 mm2 written by "
                "irritator-leaf: "
                "one node by cell, the ports n of the neighbour cells connected.");
        return compo_id;
    });

    // The graph component writes the dot file of its graph.
    if (auto ret = save_component(mod, *dir_id, top, "leaf.irt"); not ret)
        return ret.error();

    const auto pirt = save_project(
      mod, *dir_id, "leaf.pirt", top, time{ 10 }, [&](project& pj) -> status {
          if (not pj.variable_observers.can_alloc(1) and
              not pj.variable_observers.grow<2, 1>())
              return make_error(project_errc::memory_error);

          auto& obs = pj.alloc_variable_observer();
          obs.name  = "stomata";

          for (const auto& name : observed) {
              unique_id_path path;
              path.emplace_back(name.sv());
              path.emplace_back("X");
              if (const auto mdl = pj.get_model_path(path))
                  obs.push_back(mdl->first, mdl->second,
                                color{ 0.5f, 0.5f, 0.5f, 0.f },
                                plot_type_options::line, name.sv());
          }

          return success();
      });

    return pirt ? success() : pirt.error();
}

} // namespace irt::leaf
