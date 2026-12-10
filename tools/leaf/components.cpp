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

using hsm = hierarchical_state_machine;
using var = hsm::variable;

/// The model of the cells of plant-pathogens-cont (CellGraph.irt), with an
/// alert weaker than the defense and limited in time, a defense that stops with
/// the damage, and a signal and a necrosis faster in the phloem.
struct cell_model {
    real decay          = 0.5;  ///< loss of the defense signal s
    real emission       = 7.5;  ///< production of s at full defense
    real alert_emission = 0.5;  ///< fraction of the emission in alert
    real repair         = 0.5;  ///< damage removed by s: repair·s·d
    /// Diffusion coefficient of s in the phloem, 1 in the other cells: a
    /// diffusion standing for the long-distance transport of the signals.
    real phloem_diffusion = 10.0;
    /// Factor of the necrosis received by a phloem cell, 1 in the other
    /// cells: the fungus progresses faster in the phloem.
    real phloem_damage = 10.0;
    /// s above which the cell is in alert, and the duration of the alert. The
    /// alert is a wave around an attack far from the veins. With a duration of
    /// 5, it stays local between 1.2 and 1.4: it crosses the whole leaf at 1.1,
    /// and from 1.45 the cells not in alert let the necrosis invade the leaf.
    /// At 1.35, it stays local for durations of 3 to 7 and crosses the leaf
    /// from 10.
    real alert_level    = 1.3;
    real alert_duration = 5.0;
    real defense_level  = 0.2;  ///< d above which the cell defends itself
    real death_level    = 1.0;  ///< d above which the cell dies
    /// dQ of the integrators s and d. With 1e-3, the integration error
    /// decides the fate of the neighbours of the attacked cell: a contraction
    /// in FMA kills the whole leaf. The results converge from 1e-5.
    real quantum        = 1e-5;
    real attack_time    = 1.0;
    /// The necrosis reaches the whole leaf near t = 15 when the attack is
    /// close to a vein.
    real horizon = 20.0;
};

constexpr cell_model values;

struct automaton {
    enum state : hsm::state_id {
        top,
        idle,
        check_death,
        check_defense,
        check_alert,
        death,
        defense,
        alert,
        alert_arm,
        alert_wait,
        alert_check_death,
        alert_check_defense,
        alert_end,
        forget_alert,
        defense_wait,
        defense_check_death,
        defense_check_end,
        defense_end,
        death_stop_emission,
        death_stop_living,
        end,
    };
};

} // namespace

void fill_cell_automaton(hierarchical_state_machine& m) noexcept
{
    using enum automaton::state;

    constexpr auto none = hsm::invalid_state_id;
    auto&          st   = m.states;

    m.constants[0] = values.alert_duration;

    const auto state =
      [&](const automaton::state id, const automaton::state if_transition,
          const hsm::state_id else_transition = hsm::invalid_state_id) {
          fatal::ensure(!!m.set_state(id, top));
          st[id].if_transition   = if_transition;
          st[id].else_transition = else_transition;
      };

    const auto wait = [&](const automaton::state id,
                          const automaton::state on_message) {
        state(id, on_message);
        st[id].condition.set(0u, 0u);
    };

    const auto check = [&](const automaton::state id, const var port,
                           const automaton::state up,
                           const automaton::state otherwise) {
        state(id, up, otherwise);
        st[id].condition.set_greater(port, 0.f);
    };

    const auto output = [&](const automaton::state id, const var port,
                            const real value, const automaton::state next) {
        state(id, next);
        st[id].enter_action.set_output(port, static_cast<float>(value));
    };

    fatal::ensure(!!m.set_state(top, none, idle));
    st[top].enter_action.set_output(var::port_2, 1.f);

    wait(idle, check_death);
    check(check_death, var::port_2, death, check_defense);
    check(check_defense, var::port_1, defense, check_alert);
    state(check_alert, alert, forget_alert);
    st[check_alert].condition.set_greater(var::port_0, var::var_r1);

    // The checks come back to alert_wait, not to alert_arm: the timer keeps
    // running between the messages.
    output(alert, var::port_0, values.alert_emission, alert_arm);
    state(alert_arm, alert_wait);
    st[alert_arm].enter_action.set_affect(var::var_timer, var::hsm_constant_0);
    state(alert_wait, alert_end, alert_check_death);
    st[alert_wait].condition.set_timer();
    check(alert_check_death, var::port_2, death, alert_check_defense);
    check(alert_check_defense, var::port_1, defense, alert_wait);

    // r1 keeps the last crossing of the alert threshold seen: an alert needs
    // a crossing newer than r1, the stale up crossing of an ended alert or
    // defense does not alert the cell again.
    output(alert_end, var::port_0, 0.0, forget_alert);
    state(forget_alert, idle);
    st[forget_alert].enter_action.set_affect(var::var_r1, var::port_0);

    output(defense, var::port_0, 1.0, defense_wait);
    wait(defense_wait, defense_check_death);
    check(defense_check_death, var::port_2, death, defense_check_end);
    state(defense_check_end, defense_end, defense_wait);
    st[defense_check_end].condition.set_less(var::port_1, 0.f);
    output(defense_end, var::port_0, 0.0, forget_alert);

    output(death, var::port_1, 1.0, death_stop_emission);
    output(death_stop_emission, var::port_0, 0.0, death_stop_living);
    output(death_stop_living, var::port_2, 0.0, end);
    fatal::ensure(!!m.set_state(end, top));
}

namespace {

component_id build_automaton(component_access& ids) noexcept
{
    const auto compo_id = ids.alloc_hsm_component();
    auto&      compo    = ids.components[compo_id];
    compo.name          = "cell-automaton";
    fill_cell_automaton(ids.hsm_components.get(compo.id.hsm_id).machine);

    ids.component_descriptions[compo_id] = description_str(format_n<1024>(
      "The states of a cell. idle: an up crossing of the alert threshold "
      "(input 0) gives alert, emission {} (output 0); of the defense "
      "threshold (input 1) gives defense, emission 1; of the death threshold "
      "(input 2) gives death: necrosis 1 on output 1, emission 0, living "
      "factor 0 on output 2 (1 from the start). An alert cell can defend "
      "itself or die; after {} (constant 0) without defense, its emission "
      "goes back to 0 and only a new up crossing alerts it again. A "
      "defending cell can die; a down crossing of the defense threshold "
      "stops its emission.",
      values.alert_emission, values.alert_duration));

    return compo_id;
}

component_id build_cell(component_access&  ids,
                        const component_id automaton,
                        const cell_type    type) noexcept
{
    const auto compo_id = ids.alloc_generic_component();
    auto&      compo    = ids.components[compo_id];
    auto&      gen      = ids.generic_components.get(compo.id.generic_id);
    compo.name          = cell_type_names[ordinal(type)];

    const auto add = [&](const dynamics_type t, const std::string_view name,
                         const bool observed) -> generic_component::child& {
        auto&      c           = gen.alloc(t);
        const auto id          = gen.children.get_id(c);
        gen.children_names[id] = name;
        if (observed) {
            c.flags.set(child_flags::configurable);
            c.flags.set(child_flags::observable);
        }
        return c;
    };
    const auto param = [&](const generic_component::child& c) -> parameter& {
        return gen.children_parameters[gen.children.get_id(c)];
    };

    auto& automata = add(dynamics_type::hsm_wrapper, "automata", true);
    auto& s        = add(dynamics_type::qss3_integrator, "s", true);
    auto& d        = add(dynamics_type::qss3_integrator, "d", true);
    auto& one      = add(dynamics_type::constant, "one", false);
    auto& degree_s = add(dynamics_type::qss3_multiplier, "degree_s", false);
    auto& ds       = add(dynamics_type::qss3_wsum_4, "ds", false);
    auto& s_d      = add(dynamics_type::qss3_multiplier, "s_d", false);
    auto& dd       = add(dynamics_type::qss3_wsum_2, "dd", false);
    auto& alert   = add(dynamics_type::qss3_threshold_crossing, "alert", false);
    auto& defense = add(dynamics_type::qss3_threshold_crossing, "defense",
                        false);
    auto& death   = add(dynamics_type::qss3_threshold_crossing, "death", false);
    auto& living  = add(dynamics_type::qss3_multiplier, "living", false);

    param(automata).set_hsm_wrapper(ordinal(automaton));
    param(automata).set_hsm_wrapper(0, 0, 0.0, 0.0, time_domain::infinity);
    param(s).set_integrator(0.0, values.quantum);
    param(d).set_integrator(0.0, values.quantum);
    param(one).set_constant(1.0, 0.0);
    const real diffusion = type == cell_type::phloem ? values.phloem_diffusion
                                                     : 1.0;
    param(ds).set_wsum4(diffusion, -diffusion, -values.decay, values.emission);
    const real damage = type == cell_type::phloem ? values.phloem_damage : 1.0;
    param(dd).set_wsum2(damage, -values.repair);
    param(alert).reals[threshold_crossing_tag::level]   = values.alert_level;
    param(defense).reals[threshold_crossing_tag::level] = values.defense_level;
    param(death).reals[threshold_crossing_tag::level]   = values.death_level;

    const auto m = compo.get_or_add_x("m");
    const auto n = compo.get_or_add_x("n");
    const auto u = compo.get_or_add_x("u");
    for (const auto x : { m, n, u })
        compo.x.template get<port_option>(x) = port_option::sum;

    const auto connect =
      [&](const generic_component::child& src, const int p_src,
          const generic_component::child& dst, const int p_dst) {
          (void)gen.connect(src, { .model = p_src }, dst, { .model = p_dst });
      };

    // s' = Σ s_neighbours - degree·s - decay·s + emission·level
    (void)gen.connect_input(m, ds, { .model = 0 });
    (void)gen.connect_input(u, degree_s, { .model = 0 });
    connect(s, 0, degree_s, 1);
    connect(degree_s, 0, ds, 1);
    connect(s, 0, ds, 2);
    connect(automata, 0, ds, 3);
    connect(ds, 0, s, 0);

    // d' = living·(n - repair·s·d): the damage of a dead cell stays above the
    // death threshold.
    (void)gen.connect_input(n, dd, { .model = 0 });
    connect(s, 0, s_d, 0);
    connect(d, 0, s_d, 1);
    connect(s_d, 0, dd, 1);
    connect(dd, 0, living, 0);
    connect(automata, 2, living, 1);
    connect(living, 0, d, 0);

    connect(s, 0, alert, 0);
    connect(d, 0, defense, 0);
    connect(d, 0, death, 0);
    connect(alert, 0, automata, 0);
    connect(defense, 0, automata, 1);
    connect(death, 0, automata, 2);

    (void)gen.connect_output(compo.get_or_add_y("m"), s, { .model = 0 });
    (void)gen.connect_output(compo.get_or_add_y("n"), automata, { .model = 1 });
    (void)gen.connect_output(compo.get_or_add_y("u"), one, { .model = 0 });

    ids.component_descriptions[compo_id] = description_str(format_n<1024>(
      "A {} cell of the leaf. The defense signal s diffuses between the "
      "neighbours: s' = {}·(m - u·s) - {}·s + {}·level, with m the sum of s "
      "and u "
      "the number of the neighbours (each one sends 1 on u). The damage d "
      "grows with the dead neighbours: d' = living·({}·n - {}·s·d), with n the "
      "number of dead neighbours. The automata sets the level: {} in alert "
      "(s >= {}, during {}), 1 in defense (d >= {}), 0 at the death (d >= {}) "
      "which "
      "sends 1 on n and sets living to 0: d keeps its value.",
      cell_type_names[ordinal(type)], diffusion, values.decay, values.emission,
      damage, values.repair, values.alert_emission, values.alert_level,
      values.alert_duration, values.defense_level, values.death_level));

    return compo_id;
}

/// A necrosis of 1 sent on the port n of its neighbours at the attack time.
/// Without the ports m and u, it does not count as a neighbour in the
/// diffusion of s.
component_id build_attack(component_access& ids) noexcept
{
    const auto compo_id = ids.alloc_generic_component();
    auto&      compo    = ids.components[compo_id];
    auto&      gen      = ids.generic_components.get(compo.id.generic_id);
    compo.name          = "attack";

    auto&      attack = gen.alloc(dynamics_type::constant);
    const auto id     = gen.children.get_id(attack);
    attack.flags.set(child_flags::configurable);
    gen.children_names[id] = "attack";
    gen.children_parameters[id].set_constant(1.0, values.attack_time);

    (void)gen.connect_output(compo.get_or_add_y("n"), attack, { .model = 0 });

    ids.component_descriptions[compo_id] = description_str(format_n<1024>(
      "A pathogen: sends 1 at t = {} on the port n of the cells it touches, "
      "as a dead neighbour.",
      values.attack_time));

    return compo_id;
}

/// The abaxial stomata nearest to a phloem cell, or cells.size() without
/// stomata.
std::size_t attacked_stomata(const std::span<const cell> cells) noexcept
{
    auto  best          = cells.size();
    float best_distance = std::numeric_limits<float>::infinity();

    for (std::size_t i = 0; i < cells.size(); ++i) {
        if (cells[i].type != cell_type::stomata or cells[i].layer != 0)
            continue;

        for (const auto& c : cells) {
            if (c.type != cell_type::phloem)
                continue;

            const float dx = c.pos.x - cells[i].pos.x;
            const float dy = c.pos.y - cells[i].pos.y;
            const float dz = c.pos.z - cells[i].pos.z;
            const float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best_distance) {
                best_distance = d2;
                best          = i;
            }
        }
    }

    return best;
}

/// The cell graph written by the generator, with an attack node under the
/// abaxial stomata nearest to the phloem, read by the dot parser: the nodes
/// refer to the components by their file `leaf:<name>.irt`, relative to the
/// registry of the dot file.
expected<graph> read_leaf(modeling&               mod,
                          const registred_path_id reg,
                          const parameters&       p) noexcept
{
    leaf_graph g;
    irt_check(g.generate(p));

    auto tmp = file::open_tmp();
    if (not tmp)
        return tmp.error();

    output_options opt;
    opt.class_prefix = "leaf:";
    opt.geometry     = false;
    irt_check(write_dot(g, *tmp, opt));

    auto text = tmp->read_entire_file();

    const auto cells = g.cells();
    const auto i     = attacked_stomata(cells);
    if (i < cells.size()) {
        // Replaces the closing brace of the graph.
        while (not text.empty() and text.back() != '}')
            text.pop_back();
        if (not text.empty())
            text.pop_back();

        const auto r    = equivalent_radius(cells[i]);
        const auto node = format_n<256>(
          "  attack [class=\"leaf:attack.irt\", "
          "pos=\"{:.2f},{:.2f},{:.2f}\", area=\"{:.2f}\"];\n"
          "  attack -- {};\n}}\n",
          cells[i].pos.x, cells[i].pos.y, cells[i].pos.z - 2.f * r, r, i);
        text.insert(text.end(), node.begin(), node.end());
    }

    return mod.files.read([&](const auto& fs, auto) {
        return mod.ids.read([&](const auto& ids, auto) {
            return parse_dot_buffer(
              fs, ids, std::string_view(text.data(), text.size()), reg);
        });
    });
}

vector<graph_node_id> neighbours(const graph& g, const graph_node_id v) noexcept
{
    vector<graph_node_id> ret;

    for (const auto e : g.edges) {
        const auto& ends = g.edges_nodes[e];
        if (ends[0].first == v)
            ret.emplace_back(ends[1].first);
        else if (ends[1].first == v)
            ret.emplace_back(ends[0].first);
    }

    return ret;
}

/// The attacked cells and their neighbours.
vector<name_str> observed_cells(const graph_component& g,
                                const component_id     attack) noexcept
{
    vector<name_str> names;

    for (const auto v : g.g.nodes) {
        if (g.g.node_components[v] != attack)
            continue;

        for (const auto attacked : neighbours(g.g, v)) {
            names.emplace_back(g.make_unique_name_id(attacked));
            for (const auto w : neighbours(g.g, attacked))
                if (w != v)
                    names.emplace_back(g.make_unique_name_id(w));
        }
    }

    return names;
}

status observe(project&                        pj,
               const std::span<const name_str> cells,
               const std::string_view          variable) noexcept
{
    if (not pj.variable_observers.can_alloc(1) and
        not pj.variable_observers.grow<2, 1>())
        return make_error(project_errc::memory_error);

    auto& obs = pj.alloc_variable_observer();
    obs.name  = variable;

    for (std::size_t i = 0; i < cells.size(); ++i) {
        unique_id_path path;
        path.emplace_back(cells[i].sv());
        path.emplace_back(variable);

        // The attacked cell in red, its neighbours in shades of blue.
        const auto shade = static_cast<float>(i) /
                           static_cast<float>(cells.size());
        const auto c = i == 0 ? color{ 0.9f, 0.1f, 0.1f, 1.f }
                              : color{ 0.1f, 0.3f + 0.6f * shade, 0.9f, 1.f };

        if (const auto mdl = pj.get_model_path(path))
            obs.push_back(mdl->first, mdl->second, c, plot_type_options::line,
                          cells[i].sv());
    }

    return success();
}

} // namespace

parameters interface_leaf_parameters() noexcept
{
    parameters p;
    p.leaf_area_mm2   = 0.5f;
    p.secondary_pairs = 2;
    p.veins[0]        = p.veins[1];
    return p;
}

status generate(const std::string_view dir, const parameters& p) noexcept
{
    modeling   mod;
    const auto reg = make_registred_dir(mod, "system", dir);
    if (not reg)
        return reg.error();

    const auto dir_id = make_dir(mod, *reg, "leaf");
    if (not dir_id)
        return dir_id.error();

    const auto save = [&](const component_id     id,
                          const std::string_view file) -> status {
        if (auto ret = save_component(mod, *dir_id, id, file); not ret)
            return ret.error();
        return success();
    };

    const auto automaton = mod.ids.write(
      [&](auto& ids) { return build_automaton(ids); });
    irt_check(save(automaton, "cell-automaton.irt"));

    for (std::size_t i = 0; i < cell_type_count; ++i) {
        const auto type = static_cast<cell_type>(i);
        const auto cell = mod.ids.write(
          [&](auto& ids) { return build_cell(ids, automaton, type); });
        irt_check(save(cell, format_n<32>("{}.irt", cell_type_names[i]).sv()));
    }

    const auto attack = mod.ids.write(
      [&](auto& ids) { return build_attack(ids); });
    irt_check(save(attack, "attack.irt"));

    auto leaf = read_leaf(mod, *reg, p);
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

        observed = observed_cells(g, attack);

        ids.component_descriptions[compo_id] = description_str(format_n<1024>(
          "A leaf of Arabidopsis thaliana of {} mm2 (seed {}) written by "
          "irritator-leaf: one node by cell, the ports m, n and u of the "
          "neighbour cells connected, and an attack under the abaxial "
          "stomata nearest to the phloem.",
          p.leaf_area_mm2, p.seed));
        return compo_id;
    });

    // The graph component writes the dot file of its graph.
    irt_check(save(top, "leaf.irt"));

    const auto pirt = save_project(mod, *dir_id, "leaf.pirt", top,
                                   time_domain::from_real(values.horizon),
                                   [&](project& pj) -> status {
                                       irt_check(observe(pj, observed, "s"));
                                       return observe(pj, observed, "d");
                                   });

    return pirt ? success() : pirt.error();
}

} // namespace irt::leaf
