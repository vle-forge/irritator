// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/helpers.hpp>
#include <irritator/io.hpp>
#include <irritator/macros.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include <optional>

#include "application.hpp"
#include "editor.hpp"
#include "internal.hpp"

#include <imgui.h>
#include <imgui_internal.h>

namespace irt {

project_editor::project_editor(const modeling&        mod,
                               const std::string_view default_name,
                               project&&              project_) noexcept
  : output_context{ ImPlot::CreateContext() }
  , pj(std::move(project_))
  , sim_player{ pj }
  , graph_eds{ 16 }
  , visualisation_eds{ 64, reserve_tag }
{
    set_title_name(default_name);

    if (const auto ret = pj.simulation_init(mod); ret.has_error()) {
        log(log_level::error, [&](auto& m) {
            format(m, "fail to open project-editor: {}", ret.error());
        });

        // @TODO prepare to close the window.
    }
}

void project_editor::set_title_name(const std::string_view name) noexcept
{
    format(title, "{}##project", name);
    format(observations_title, "Observations - {}##project-observations", name);
    pj.name = name;
}

project_editor::~project_editor() noexcept
{
    // A task blocked in a rewind waits for this lock: release it before
    // waiting for the task.
    sim_player.frame_lock = {};

    while (sim_player.busy.test(std::memory_order_acquire))
        std::this_thread::yield();

    while (view_tasks.load(std::memory_order_acquire) != 0)
        std::this_thread::yield();

    if (output_context)
        ImPlot::DestroyContext(output_context);
}

void project_editor::select(application& app, tree_node_id id) noexcept
{
    if (id != m_selected_tree_node) {
        m_selected_tree_node = undefined<tree_node_id>();

        if (auto* tree = pj.tree_nodes.try_to_get(id)) {
            app.mod.read([&](const auto&, const auto& ids) noexcept {
                if (ids.exists(tree->id)) {
                    auto& compo          = ids.components[tree->id];
                    m_selected_tree_node = id;

                    if (compo.type == component_type::generic) {
                        if (auto* gen = ids.generic_components.try_to_get(
                              compo.id.generic_id)) {
                            generic_sim.init(app, *this, *tree, compo, *gen);
                        }
                    }
                }
            });
        } else {
            generic_sim.init(app, *this);
        }
    }
}

static bool select_variable_observer(project&              pj,
                                     variable_observer_id& current) noexcept
{
    small_string<32> preview;

    auto* v_obs = pj.variable_observers.try_to_get(current);
    if (v_obs)
        preview = v_obs->name.sv();

    auto ret = false;
    if (ImGui::BeginCombo("##group", preview.c_str())) {
        for (auto& v_obs : pj.variable_observers) {
            const auto id       = pj.variable_observers.get_id(v_obs);
            const auto selected = id == current;

            ImGui::PushID(static_cast<int>(get_index(id)));
            if (ImGui::Selectable(v_obs.name.c_str(), selected)) {
                current = id;
                ret     = true;
            }
            ImGui::PopID();
        }

        ImGui::EndCombo();
    }

    return ret;
}

// Get the `variable_observer` if `vobs_id` exists else, try to get the first
// available `variable_observer` otherwise, allocate a new `variable_observer`.
static auto get_or_add_variable_observer(project&             pj,
                                         variable_observer_id vobs_id) noexcept
  -> variable_observer*
{
    if (auto* vobs = pj.variable_observers.try_to_get(vobs_id))
        return vobs;

    if (not pj.variable_observers.empty())
        return std::addressof(*pj.variable_observers.begin());

    if (not pj.variable_observers.can_alloc() and
        not pj.variable_observers.grow<2, 1>())
        return nullptr;

    auto& v = pj.variable_observers.alloc();
    v.name  = "New";

    return pj.variable_observers.try_to_get(pj.variable_observers.get_id(v));
}

static bool is_observable_child(const component_access& ids,
                                const tree_node&        tn,
                                const std::string_view  uid) noexcept
{
    const auto& compo    = ids.components[tn.id];
    const auto& gen      = ids.generic_components.get(compo.id.generic_id);
    const auto  child_id = gen.find_child(uid);

    return is_defined(child_id) and
           gen.children.get(child_id).flags[child_flags::observable];
}

/// Draws the 4 cells of the observable model @a mdl_id.
/// @return The number of changes of the observation.
static int show_local_simulation_plot_observers_line(
  project_editor&         ed,
  const component_access& ids,
  tree_node&              tn,
  const model_id          mdl_id,
  const std::string_view  uid) noexcept
{
    const auto tn_id      = ed.pj.tree_nodes.get_id(tn);
    auto       vobs_id    = undefined<variable_observer_id>();
    auto       sub_obs_id = undefined<variable_observer::sub_id>();

    auto enable = false;
    auto update = 0;

    if (auto* ptr = tn.variable_observer_ids.get(uid)) {
        if (auto* vobs = ed.pj.variable_observers.try_to_get(*ptr)) {
            enable     = true;
            vobs_id    = *ptr;
            sub_obs_id = vobs->find(tn_id, mdl_id);
        }
    }

    ImGui::BeginDisabled(ed.pj.is_task_running());
    if (ImGui::Checkbox("##enable", &enable)) {
        if (enable) {
            if (auto* vobs = get_or_add_variable_observer(ed.pj, vobs_id)) {
                const auto new_sub_id = vobs->push_back(tn_id, mdl_id);

                if (is_defined(new_sub_id)) {
                    vobs_id    = ed.pj.variable_observers.get_id(*vobs);
                    sub_obs_id = new_sub_id;
                    tn.variable_observer_ids.set(uid, vobs_id);

                    vobs->subs.template get<name_str>(sub_obs_id) = uid;

                    if (vobs->subs.size() == 1)
                        rename_observation(
                          vobs->name, {},
                          observation_name(ids, ed.pj, tn.id, tn_id, mdl_id));
                    ++update;
                } else {
                    enable = false;
                }
            } else {
                enable = false;
            }
        } else {
            if (auto* vobs = ed.pj.variable_observers.try_to_get(vobs_id))
                vobs->erase(tn_id, mdl_id);

            tn.variable_observer_ids.erase(uid);
            ++update;
        }
    }
    ImGui::EndDisabled();

    ImGui::TableNextColumn();

    if (enable) {
        if (auto* vobs = ed.pj.variable_observers.try_to_get(vobs_id)) {
            if (vobs->exists(sub_obs_id)) {
                ImGui::PushItemWidth(-1.f);
                if (ImGui::InputSmallString(
                      "##name", vobs->subs.template get<name_str>(sub_obs_id)))
                    update++;
                ImGui::PopItemWidth();
            }
        }
    } else {
        ImGui::TextUnformatted(uid.data(), uid.data() + uid.size());
    }

    ImGui::TableNextColumn();
    const auto dynamics_type = ed.pj.sim.models.get(mdl_id).type;
    ImGui::TextUnformatted(dynamics_type_names[ordinal(dynamics_type)]);
    ImGui::TableNextColumn();

    if (enable) {
        const auto old_vobs_id = vobs_id;

        ImGui::PushItemWidth(-1.f);
        const auto selected = select_variable_observer(ed.pj, vobs_id);
        ImGui::PopItemWidth();

        if (selected and old_vobs_id != vobs_id) {
            auto* o = ed.pj.variable_observers.try_to_get(old_vobs_id);
            auto* n = ed.pj.variable_observers.try_to_get(vobs_id);

            if (o and n) {
                const auto old_sub_id = o->find(tn_id, mdl_id);
                const auto new_sub_id = n->push_back(tn_id, mdl_id);

                // A full group keeps the model in its previous group.
                if (o->exists(old_sub_id) and n->exists(new_sub_id)) {
                    auto& colors = n->subs.template get<color>();
                    auto& opts   = n->subs.template get<plot_type_options>();
                    auto& names  = n->subs.template get<name_str>();

                    const auto& ccolors = o->subs.template get<color>();
                    const auto& copts   = o->subs
                                          .template get<plot_type_options>();
                    const auto& cnames = o->subs.template get<name_str>();

                    colors(new_sub_id) = ccolors(old_sub_id);
                    opts(new_sub_id)   = copts(old_sub_id);
                    names(new_sub_id)  = cnames(old_sub_id);

                    o->erase(tn_id, mdl_id);
                    tn.variable_observer_ids.set(uid, vobs_id);
                    ++update;
                }
            }
        }
    } else {
        ImGui::TextUnformatted("-");
    }

    return update;
}

static bool show_local_simulation_plot_observers_table(
  project_editor&         ed,
  const component_access& ids,
  tree_node&              tn) noexcept
{
    debug::ensure(!component_is_grid_or_graph(ids, tn));

    auto is_modified = 0;

    if (ImGui::CollapsingHeader("Plot observers",
                                ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginTable("Observation table", 4)) {
            ImGui::TableSetupColumn("enable");
            ImGui::TableSetupColumn("name");
            ImGui::TableSetupColumn("model type");
            ImGui::TableSetupColumn("plot name");
            ImGui::TableHeadersRow();

            for (sz i = 0, e = tn.unique_id_to_model_id.data.size(); i < e;
                 ++i) {
                if (not is_observable_child(
                      ids, tn, tn.unique_id_to_model_id.data[i].id.sv()))
                    continue;

                ImGui::TableNextRow();
                ImGui::TableNextColumn();

                const auto mdl_id = tn.unique_id_to_model_id.data[i]
                                      .value.mdl_id;
                const auto uid    = tn.unique_id_to_model_id.data[i].id.sv();

                debug::ensure(ed.pj.sim.models.try_to_get(mdl_id));

                ImGui::PushID(static_cast<int>(i));
                is_modified += show_local_simulation_plot_observers_line(
                  ed, ids, tn, mdl_id, uid);
                ImGui::PopID();
            }

            ImGui::EndTable();
        }
    }

    return is_modified > 0;
}

static memory_observer* find_memory_observer(project&           pj,
                                             const tree_node_id tn_id,
                                             const model_id     mdl_id) noexcept
{
    for (auto& mem : pj.memory_observers)
        if (mem.tn_id == tn_id and mem.mdl_id == mdl_id)
            return &mem;

    return nullptr;
}

/** The logical memories of the tree node drawn as a screen. */
static bool show_local_simulation_memory_observers(project_editor& ed,
                                                   tree_node&      tn) noexcept
{
    const auto tn_id       = ed.pj.tree_nodes.get_id(tn);
    auto       is_modified = false;
    auto       header      = false;

    for (sz i = 0, e = tn.unique_id_to_model_id.data.size(); i < e; ++i) {
        const auto  mdl_id = tn.unique_id_to_model_id.data[i].value.mdl_id;
        const auto* mdl    = ed.pj.sim.models.try_to_get(mdl_id);
        if (not mdl or mdl->type != dynamics_type::logical_memory)
            continue;

        if (not header) {
            header = true;
            if (not ImGui::CollapsingHeader("Screen observers",
                                            ImGuiTreeNodeFlags_DefaultOpen))
                return false;
        }

        ImGui::PushID(static_cast<int>(i));
        auto* mem    = find_memory_observer(ed.pj, tn_id, mdl_id);
        auto  enable = mem != nullptr;

        ImGui::BeginDisabled(ed.pj.is_task_running());
        if (ImGui::Checkbox(tn.unique_id_to_model_id.data[i].id.c_str(),
                            &enable)) {
            if (enable and (ed.pj.memory_observers.can_alloc() or
                            ed.pj.memory_observers.grow<2, 1>())) {
                auto& obs  = ed.pj.alloc_memory_observer();
                obs.tn_id  = tn_id;
                obs.mdl_id = mdl_id;
                obs.name   = tn.unique_id_to_model_id.data[i].id.sv();
            } else if (not enable and mem) {
                ed.pj.memory_observers.free(*mem);
            }
            is_modified = true;
        }
        ImGui::EndDisabled();
        ImGui::PopID();
    }

    return is_modified;
}

static void apply_parameter(project_editor&           ed,
                            const global_parameter_id id) noexcept
{
    ed.pj.apply_parameter(id);
    ed.sim_player.parameters_changed = true;
}

static bool show_local_simulation_settings(application&    app,
                                           project_editor& ed,
                                           tree_node&      tn) noexcept
{
    int is_modified = 0;

    if (ImGui::CollapsingHeader("Parameters", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::BeginChild("project-local-parameters")) {
            constexpr auto tflags = ImGuiTableFlags_SizingStretchProp;
            constexpr auto fflags = ImGuiTableColumnFlags_WidthFixed;
            constexpr auto sflags = ImGuiTableColumnFlags_WidthStretch;

            if (ImGui::BeginTable("Parameter table", 3, tflags)) {
                ImGui::TableSetupColumn("name", fflags, 100.f);
                ImGui::TableSetupColumn("model type", fflags, 120.f);
                ImGui::TableSetupColumn("parameter", sflags);
                ImGui::TableHeadersRow();

                for (const auto& elem : tn.parameters_ids.data) {
                    const auto mdl_id = ed.pj.parameters.get<model_id>(
                      elem.value);
                    const auto& mdl = ed.pj.sim.models.get(mdl_id);

                    debug::ensure(ed.pj.parameters.get<name_str>(elem.value) ==
                                  elem.id);

                    ImGui::PushID(get_index(elem.value));

                    ImGui::TableNextRow();
                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(elem.id.c_str());

                    ImGui::TableNextColumn();
                    ImGui::TextUnformatted(
                      dynamics_type_names[ordinal(mdl.type)]);

                    ImGui::TableNextColumn();
                    if (show_parameter_editor(
                          app, ed.pj.sim.srcs, mdl.type,
                          ed.pj.parameters.get<parameter>(elem.value))) {
                        apply_parameter(ed, elem.value);
                        ++is_modified;
                    }

                    ImGui::PopID();
                }

                ImGui::EndTable();
            }
        }

        ImGui::EndChild();
    }

    return is_modified > 0;
}

static bool show_local_simulation_specific_observers(application&    app,
                                                     project_editor& ed,
                                                     tree_node& tn) noexcept
{
    return app.mod.read([&](const auto&, const auto& ids) noexcept {
        if (ids.exists(tn.id)) {
            const auto& compo = ids.components[tn.id];

            switch (compo.type) {
            case component_type::graph:
                if (auto* g = ids.graph_components.try_to_get(
                      compo.id.graph_id))
                    return show_local_observers(app, ed, ids, tn, compo, *g);
                break;

            case component_type::grid:
                if (auto* g = ids.grid_components.try_to_get(compo.id.grid_id))
                    return show_local_observers(app, ed, ids, tn, compo, *g);
                break;

            case component_type::generic: {
                const auto plot = show_local_simulation_plot_observers_table(
                  ed, ids, tn);
                const auto screen = show_local_simulation_memory_observers(ed,
                                                                           tn);
                return plot or screen;
            }

            default:
                ImGui::TextFormat(
                  "Not yet implemented observers for component {}",
                  component_type_names[ordinal(compo.type)]);
                break;
            }
        }

        return false;
    });
}

static void show_local_variables_plot(application&       app,
                                      project_editor&    ed,
                                      variable_observer& v_obs,
                                      tree_node_id       tn_id) noexcept
{
    for (const auto id : v_obs.subs) {
        const auto obs_id = v_obs.subs.template get<observer_id>(id);
        auto*      obs    = ed.pj.sim.observers.try_to_get(obs_id);

        if (not obs)
            continue;

        const auto tn = v_obs.subs.template get<tree_node_id>(id);
        if (tn_id != tn)
            continue;

        const auto  opts = v_obs.subs.template get<plot_type_options>(id);
        const auto& name = v_obs.subs.template get<name_str>(id);

        app.plot_obs.show_plot_line(ed.sim_player.curves.get(obs_id), opts,
                                    name.c_str());
    }
}

// @TODO merge the three next functions with a template on
// template<typename DataArray>
// static bool
// show_simulation_main_observations(application& app, DataArray& d)
// noexcept {...}

static void show_model_type(const project& pj, const model_id mdl_id) noexcept
{
    if (const auto* mdl = pj.sim.models.try_to_get(mdl_id))
        ImGui::TextUnformatted(dynamics_type_names[ordinal(mdl->type)]);
    else
        ImGui::TextUnformatted("-");
}

static bool show_simulation_table_memory_observers(project_editor& ed) noexcept
{
    auto to_delete   = undefined<memory_observer_id>();
    bool is_modified = false;

    if (ImGui::BeginTable("Memory observers", 6)) {
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("address");
        ImGui::TableSetupColumn("rows x columns");
        ImGui::TableSetupColumn("scale");
        ImGui::TableSetupColumn("color");
        ImGui::TableSetupColumn("delete");
        ImGui::TableHeadersRow();

        for (auto& mem : ed.pj.memory_observers) {
            ImGui::PushID(get_index(ed.pj.memory_observers.get_id(mem)));

            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::PushItemWidth(-1.0f);
            if (ImGui::InputFilteredString("##name", mem.name))
                is_modified = true;
            ImGui::PopItemWidth();

            // The size of the area is checked when the simulation starts.
            ImGui::BeginDisabled(ed.pj.is_task_running());
            ImGui::TableNextColumn();
            ImGui::PushItemWidth(-1.0f);
            if (ImGui::InputScalar("##address", ImGuiDataType_U16, &mem.address,
                                   nullptr, nullptr, "%04X",
                                   ImGuiInputTextFlags_CharsHexadecimal))
                is_modified = true;
            ImGui::PopItemWidth();

            ImGui::TableNextColumn();
            ImGui::PushItemWidth(-1.0f);
            std::array<int, 2> size{ mem.rows, mem.cols };
            if (ImGui::InputInt2("##size", size.data())) {
                mem.rows    = std::clamp(size[0], 1, 256);
                mem.cols    = std::clamp(size[1], 1, 256);
                is_modified = true;
            }
            ImGui::PopItemWidth();
            ImGui::EndDisabled();

            ImGui::TableNextColumn();
            ImGui::PushItemWidth(-1);
            if (ImGui::DragFloatRange2("##scale", &mem.scale_min,
                                       &mem.scale_max, 1.f, 0.f, 255.f))
                is_modified = true;
            ImGui::PopItemWidth();

            ImGui::TableNextColumn();
            if (ImPlot::ColormapButton(ImPlot::GetColormapName(mem.color_map),
                                       ImVec2(225, 0), mem.color_map)) {
                mem.color_map = (mem.color_map + 1) %
                                ImPlot::GetColormapCount();
                is_modified = true;
            }

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(ed.pj.is_task_running());
            if (ImGui::Button("del"))
                to_delete = ed.pj.memory_observers.get_id(mem);
            ImGui::EndDisabled();

            ImGui::PopID();
        }

        ImGui::EndTable();
    }

    if (is_defined(to_delete)) {
        ed.pj.memory_observers.free(to_delete);
        is_modified = true;
    }

    return is_modified;
}

static bool show_simulation_table_grid_observers(application& /*app*/,
                                                 project_editor& ed) noexcept
{
    auto to_delete   = undefined<grid_observer_id>();
    bool is_modified = false;

    if (ImGui::BeginTable("Grid observers", 6)) {
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("model");
        ImGui::TableSetupColumn("scale");
        ImGui::TableSetupColumn("color");
        ImGui::TableSetupColumn("time-step");
        ImGui::TableSetupColumn("delete");
        ImGui::TableHeadersRow();

        for (auto& grid : ed.pj.grid_observers) {
            ImGui::PushID(get_index(ed.pj.grid_observers.get_id(grid)));

            ImGui::TableNextRow();
            ImGui::TableNextColumn();

            ImGui::PushItemWidth(-1.0f);
            if (ImGui::InputFilteredString("##name", grid.name))
                is_modified = true;
            ImGui::PopItemWidth();

            ImGui::TableNextColumn();
            show_model_type(ed.pj, grid.mdl_id);

            ImGui::TableNextColumn();
            if (ImGui::Checkbox("##auto-scale", &grid.auto_scale))
                is_modified = true;
            ImGui::SetItemTooltip("Automatic scale");
            ImGui::SameLine();
            ImGui::PushItemWidth(-1);
            if (grid.auto_scale) {
                const auto [min, max] = grid.color_range();
                ImGui::TextFormat("{:.6g} .. {:.6g}", min, max);
            } else {
                if (ImGui::DragFloatRange2("##scale", &grid.scale_min,
                                           &grid.scale_max, 0.01f))
                    is_modified = true;
            }
            ImGui::PopItemWidth();
            ImGui::TableNextColumn();
            if (ImPlot::ColormapButton(ImPlot::GetColormapName(grid.color_map),
                                       ImVec2(225, 0), grid.color_map)) {
                grid.color_map = (grid.color_map + 1) %
                                 ImPlot::GetColormapCount();
                is_modified = true;
            }

            ImGui::TableNextColumn();
            ImGui::PushItemWidth(-1);
            if (ImGui::DragFraction("##timestep", &grid.timestep))
                is_modified = true;
            ImGui::PopItemWidth();

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(ed.pj.is_task_running());
            if (ImGui::Button("del"))
                to_delete = ed.pj.grid_observers.get_id(grid);
            ImGui::EndDisabled();

            ImGui::PopID();
        }

        ImGui::EndTable();
    }

    if (is_defined(to_delete)) {
        ed.pj.grid_observers.free(to_delete);
        is_modified = true;
    }

    return is_modified;
}

static bool show_simulation_table_graph_observers(application& /*app*/,
                                                  project_editor& ed) noexcept
{
    auto to_delete   = undefined<graph_observer_id>();
    bool is_modified = false;

    if (ImGui::BeginTable("Graph observers", 4)) {
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("model");
        ImGui::TableSetupColumn("time-step");
        ImGui::TableSetupColumn("delete");
        ImGui::TableHeadersRow();

        for_each_data(ed.pj.graph_observers, [&](auto& graph) noexcept {
            ImGui::PushID(get_index(ed.pj.graph_observers.get_id(graph)));

            ImGui::TableNextRow();
            ImGui::TableNextColumn();

            ImGui::PushItemWidth(-1.0f);
            if (ImGui::InputFilteredString("##name", graph.name))
                is_modified = true;
            ImGui::PopItemWidth();

            ImGui::TableNextColumn();

            show_model_type(ed.pj, graph.mdl_id);

            ImGui::TableNextColumn();
            ImGui::PushItemWidth(-1);
            if (ImGui::DragFraction("##timestep", &graph.timestep))
                is_modified = true;
            ImGui::PopItemWidth();

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(ed.pj.is_task_running());
            if (ImGui::Button("del"))
                to_delete = ed.pj.graph_observers.get_id(graph);
            ImGui::EndDisabled();

            ImGui::PopID();
        });

        ImGui::EndTable();
    }

    if (is_defined(to_delete)) {
        ed.pj.graph_observers.free(to_delete);
        is_modified = true;
    }

    return is_modified;
}

static bool show_simulation_table_variable_observers(
  application& /*app*/,
  project_editor& ed) noexcept
{
    auto       to_delete   = undefined<variable_observer_id>();
    auto       is_modified = false;
    const auto can_alloc   = ed.pj.variable_observers.can_alloc(1) or
                           ed.pj.variable_observers.grow<3, 2>();

    if (not can_alloc)
        ImGui::TextFormatDisabled(
          "Can not allocate more multi-plot observers (max reached: {})",
          ed.pj.variable_observers.capacity());

    if (not ed.pj.variable_observers.empty() and
        ImGui::BeginTable("Plot observers", 4)) {
        ImGui::TableSetupColumn("name");
        ImGui::TableSetupColumn("curves");
        ImGui::TableSetupColumn("time-step");
        ImGui::TableSetupColumn("delete");
        ImGui::TableHeadersRow();

        for_each_data(ed.pj.variable_observers, [&](auto& variable) noexcept {
            ImGui::PushID(get_index(ed.pj.variable_observers.get_id(variable)));

            ImGui::TableNextRow();
            ImGui::TableNextColumn();

            ImGui::PushItemWidth(-1.0f);
            if (ImGui::InputFilteredString("##name", variable.name))
                is_modified = true;
            ImGui::PopItemWidth();

            ImGui::TableNextColumn();

            ImGui::TextFormat("{}", variable.size());


            ImGui::TableNextColumn();
            ImGui::PushItemWidth(-1);
            if (ImGui::DragFraction("##frac", &variable.timestep))
                is_modified = true;
            ImGui::PopItemWidth();

            ImGui::TableNextColumn();
            ImGui::BeginDisabled(ed.pj.is_task_running());
            if (ImGui::Button("del"))
                to_delete = ed.pj.variable_observers.get_id(variable);
            ImGui::EndDisabled();

            ImGui::PopID();
        });

        ImGui::EndTable();
    }

    if (can_alloc) {
        if (ImGui::Button("new plot")) {
            auto& o = ed.pj.alloc_variable_observer();
            o.clear();
            is_modified = true;
        }
    }

    if (is_defined(to_delete)) {
        ed.pj.variable_observers.free(to_delete);
        is_modified = true;
    }

    return is_modified;
}

static bool show_project_parameters(application&    app,
                                    project_editor& ed) noexcept
{
    constexpr auto tflags = ImGuiTableFlags_SizingStretchProp;
    constexpr auto fflags = ImGuiTableColumnFlags_WidthFixed;
    constexpr auto sflags = ImGuiTableColumnFlags_WidthStretch;
    auto           up     = 0;

    if (ImGui::BeginChild("project-parameters")) {
        if (ImGui::BeginTable("Parameter table", 4, tflags)) {
            ImGui::TableSetupColumn("uid", fflags, 100.f);
            ImGui::TableSetupColumn("name", fflags, 100.f);
            ImGui::TableSetupColumn("model type", fflags, 120.f);
            ImGui::TableSetupColumn("parameters", sflags);
            ImGui::TableHeadersRow();

            const auto& names   = ed.pj.parameters.get<name_str>();
            const auto& tn_ids  = ed.pj.parameters.get<tree_node_id>();
            const auto& mdl_ids = ed.pj.parameters.get<model_id>();
            auto&       params  = ed.pj.parameters.get<parameter>();

            for (const auto id : ed.pj.parameters) {
                const auto* mdl = ed.pj.sim.models.try_to_get(mdl_ids[id]);
                if (not mdl)
                    continue;

                const auto* tn = ed.pj.tree_nodes.try_to_get(tn_ids[id]);
                if (not tn)
                    continue;

                ImGui::PushID(mdl);

                ImGui::TableNextRow();
                ImGui::TableNextColumn();
                ImGui::TextUnformatted(tn->unique_id.c_str());

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(names[id].c_str());

                ImGui::TableNextColumn();
                ImGui::TextUnformatted(dynamics_type_names[ordinal(mdl->type)]);

                ImGui::TableNextColumn();
                if (show_parameter_editor(app, ed.pj.sim.srcs, mdl->type,
                                          params[id])) {
                    apply_parameter(ed, id);
                    ++up;
                }

                ImGui::PopID();
            }

            ImGui::EndTable();
        }
    }

    ImGui::EndChild();

    return up;
}

static void show_component_observations_actions(project_editor& sim_ed) noexcept
{
    if (ImGui::Button("1"))
        sim_ed.tree_node_observation = project_editor::tree_node_observation_t(
          1);
    ImGui::SameLine();
    if (ImGui::Button("2"))
        sim_ed.tree_node_observation = project_editor::tree_node_observation_t(
          2);
    ImGui::SameLine();
    if (ImGui::Button("3"))
        sim_ed.tree_node_observation = project_editor::tree_node_observation_t(
          3);
    ImGui::SameLine();
    if (ImGui::Button("4"))
        sim_ed.tree_node_observation = project_editor::tree_node_observation_t(
          4);
    ImGui::SameLine();
    ImGui::TextUnformatted("-");
    ImGui::SameLine();
    if (ImGui::Button("Default"))
        sim_ed.tree_node_observation_height = 300.f;
    ImGui::SameLine();
    if (ImGui::Button("+50"))
        sim_ed.tree_node_observation_height += 50.f;
    ImGui::SameLine();
    if (ImGui::Button("-50")) {
        sim_ed.tree_node_observation_height -= 50.f;
        if (sim_ed.tree_node_observation_height <= 0.f)
            sim_ed.tree_node_observation_height = 10.f;
    }
    ImGui::SameLine();
    if (ImGui::Button("x2"))
        sim_ed.tree_node_observation_height *= 2.f;
    ImGui::SameLine();
    if (ImGui::Button("x0.5")) {
        sim_ed.tree_node_observation_height *= 0.5f;
        if (sim_ed.tree_node_observation_height <= 0.f)
            sim_ed.tree_node_observation_height = 10.f;
    }
}

bool project_editor::add_visualisation_editor(
  const tree_node_id      tn_id,
  const graph_observer_id obs_id) noexcept
{
    for (const auto& v : visualisation_eds)
        if (v.graph_obs_id == obs_id)
            return true;

    if (not graph_eds.can_alloc())
        return false;

    auto& g_ed = graph_eds.alloc();
    visualisation_eds.push_back(
      visualisation_editor{ .graph_ed_id  = graph_eds.get_id(g_ed),
                            .tn_id        = tn_id,
                            .graph_obs_id = obs_id });

    return true;
}

static int show_all_visualisation_editor(application&    app,
                                         project_editor& ed,
                                         int             current_pos,
                                         const int       max_column) noexcept
{
    for_each_cond(ed.visualisation_eds, [&](const auto v) noexcept {
        auto* g_ed  = ed.graph_eds.try_to_get(v.graph_ed_id);
        auto* g_obs = ed.pj.graph_observers.try_to_get(v.graph_obs_id);
        auto* tn    = ed.pj.tree_nodes.try_to_get(v.tn_id);

        if (not(g_ed and g_obs and tn)) {
            if (g_ed)
                ed.graph_eds.free(*g_ed);
            return true;
        }

        ImGui::PushID(current_pos);
        g_ed->show(app, ed, *tn, *g_obs);
        ImGui::PopID();

        ++current_pos;
        if (current_pos >= max_column) {
            current_pos = 0;
            ImGui::TableNextRow();
        }
        ImGui::TableNextColumn();
        return false;
    });

    return current_pos;
}

static int show_part_visualisation_editor(application&    app,
                                          project_editor& ed,
                                          tree_node&      tn,
                                          int             current_pos,
                                          const int       max_column) noexcept
{
    const auto parent = ed.pj.tree_nodes.get_id(tn);

    for_each_cond(ed.visualisation_eds, [&](const auto v) noexcept {
        if (v.tn_id == parent) {
            auto* g_ed  = ed.graph_eds.try_to_get(v.graph_ed_id);
            auto* g_obs = ed.pj.graph_observers.try_to_get(v.graph_obs_id);

            if (not(g_ed and g_obs)) {
                if (g_ed)
                    ed.graph_eds.free(*g_ed);
                return true;
            }

            ImGui::PushID(current_pos);
            g_ed->show(app, ed, tn, *g_obs);
            ImGui::PopID();

            ++current_pos;
            if (current_pos >= max_column) {
                current_pos = 0;
                ImGui::TableNextRow();
            }
            ImGui::TableNextColumn();
        }
        return false;
    });

    return current_pos;
}

static void show_subplots(application&       app,
                          project_editor&    ed,
                          const ImVec2&      sub_obs_size,
                          variable_observer& vobs) noexcept
{
    if (ImPlot::BeginPlot(vobs.name.c_str(), sub_obs_size)) {
        ImPlot::SetupLegend(ImPlotLocation_NorthWest);
        ImPlot::SetupAxisLimits(ImAxis_X1,
                                time_domain::to_real(ed.pj.sim.limits.begin()),
                                time_domain::to_real(ed.pj.sim.limits.end()));
        ImPlot::SetupAxis(ImAxis_Y1, nullptr,
                          ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit);
        ImPlot::SetupFinish();

        for (const auto id : vobs.subs) {
            const auto  obs_id = vobs.subs.template get<observer_id>(id);
            const auto* obs    = ed.pj.sim.observers.try_to_get(obs_id);

            if (not obs)
                continue;

            const auto  opts = vobs.subs.template get<plot_type_options>(id);
            const auto& name = vobs.subs.template get<name_str>(id);

            app.plot_obs.show_plot_line(ed.sim_player.curves.get(obs_id), opts,
                                        name.c_str());
        }

        ImPlot::EndPlot();
    }
}

static bool show_project_observations(application&    app,
                                      project_editor& ed) noexcept
{
    ImGuiContext& g            = *GImGui;
    const auto    sub_obs_size = ImVec2(
      (ImGui::GetContentRegionAvail().x - 2.f * g.Style.IndentSpacing) /
        *ed.tree_node_observation,
      ed.tree_node_observation_height / *ed.tree_node_observation);

    auto updated = 0;

    if (ImGui::TreeNodeEx("All", ImGuiTreeNodeFlags_DefaultOpen)) {
        if (ImGui::TreeNodeEx("Observers")) {
            updated += show_simulation_table_variable_observers(app, ed);

            if (not ed.pj.grid_observers.empty())
                updated += show_simulation_table_grid_observers(app, ed);

            if (not ed.pj.graph_observers.empty())
                updated += show_simulation_table_graph_observers(app, ed);

            if (not ed.pj.memory_observers.empty())
                updated += show_simulation_table_memory_observers(ed);

            ImGui::TreePop();
        }

        if (ImGui::TreeNodeEx("Display", ImGuiTreeNodeFlags_DefaultOpen)) {
            show_component_observations_actions(ed);

            if (ImGui::BeginTable("##obs-table", *ed.tree_node_observation)) {
                ImGui::TableNextRow();
                ImGui::TableNextColumn();

                auto pos = 0;
                for_each_data(ed.pj.grid_observers, [&](auto& grid) noexcept {
                    app.grid_obs.show(grid, ed.pj, sub_obs_size);

                    ++pos;

                    if (pos >= *ed.tree_node_observation) {
                        pos = 0;
                        ImGui::TableNextRow();
                    }
                    ImGui::TableNextColumn();
                });

                for (auto& mem : ed.pj.memory_observers) {
                    app.memory_obs.show(mem, ed.pj, sub_obs_size);

                    ++pos;

                    if (pos >= *ed.tree_node_observation) {
                        pos = 0;
                        ImGui::TableNextRow();
                    }
                    ImGui::TableNextColumn();
                }

                // A project loaded from its file has graph observers without
                // view.
                for (const auto& graph : ed.pj.graph_observers)
                    if (not ed.add_visualisation_editor(
                          graph.parent_id, ed.pj.graph_observers.get_id(graph)))
                        break;

                pos = show_all_visualisation_editor(app, ed, pos,
                                                    *ed.tree_node_observation);

                for (auto& vobs : ed.pj.variable_observers) {
                    ImGui::PushID(
                      get_index(ed.pj.variable_observers.get_id(vobs)));
                    ImGui::BeginChild("##vobs", sub_obs_size);

                    show_subplots(app, ed, sub_obs_size, vobs);

                    ImGui::EndChild();
                    ImGui::PopID();

                    ++pos;
                    if (pos >= *ed.tree_node_observation) {
                        pos = 0;
                        ImGui::TableNextRow();
                    }
                    ImGui::TableNextColumn();
                }
                ImGui::EndTable();
            }
            ImGui::TreePop();
        }

        ImGui::TreePop();
    }
    return updated;
}

static void show_component_observations(application&    app,
                                        project_editor& sim_ed,
                                        tree_node&      selected)
{
    show_local_simulation_specific_observers(app, sim_ed, selected);
    show_component_observations_actions(sim_ed);

    const auto sub_obs_size = ImVec2(ImGui::GetContentRegionAvail().x /
                                       *sim_ed.tree_node_observation,
                                     sim_ed.tree_node_observation_height);

    auto pos = 0;
    if (ImGui::BeginTable("##obs-table", *sim_ed.tree_node_observation)) {
        ImGui::TableHeadersRow();
        ImGui::TableNextRow();
        ImGui::TableNextColumn();

        for_specified_data(sim_ed.pj.grid_observers, selected.grid_observer_ids,
                           [&](auto& grid) noexcept {
                               app.grid_obs.show(grid, sim_ed.pj, sub_obs_size);
                               ++pos;

                               if (pos >= *sim_ed.tree_node_observation) {
                                   pos = 0;
                                   ImGui::TableNextRow();
                               }
                               ImGui::TableNextColumn();
                           });

        const auto selected_id = sim_ed.pj.tree_nodes.get_id(selected);
        for (auto& mem : sim_ed.pj.memory_observers) {
            if (mem.tn_id != selected_id)
                continue;

            app.memory_obs.show(mem, sim_ed.pj, sub_obs_size);
            ++pos;

            if (pos >= *sim_ed.tree_node_observation) {
                pos = 0;
                ImGui::TableNextRow();
            }
            ImGui::TableNextColumn();
        }

        pos = show_part_visualisation_editor(app, sim_ed, selected, pos,
                                             *sim_ed.tree_node_observation);

        for (auto& vobs : sim_ed.pj.variable_observers) {
            const auto tn_id = sim_ed.pj.tree_nodes.get_id(selected);
            if (vobs.exists(tn_id)) {
                ImGui::PushID(
                  get_index(sim_ed.pj.variable_observers.get_id(vobs)));
                if (ImPlot::BeginPlot(vobs.name.c_str(), sub_obs_size)) {
                    ImPlot::SetupLegend(ImPlotLocation_NorthWest);
                    ImPlot::SetupAxisLimits(
                      ImAxis_X1,
                      time_domain::to_real(sim_ed.pj.sim.limits.begin()),
                      time_domain::to_real(sim_ed.pj.sim.limits.end()));
                    ImPlot::SetupAxis(ImAxis_Y1, vobs.name.c_str(),
                                      ImPlotAxisFlags_AutoFit |
                                        ImPlotAxisFlags_RangeFit);
                    ImPlot::SetupFinish();

                    if (sim_ed.pj.simulation_state !=
                        simulation_status::initializing)
                        show_local_variables_plot(app, sim_ed, vobs, tn_id);
                    ImPlot::EndPlot();
                }
                ImGui::PopID();

                ++pos;
                if (pos >= *sim_ed.tree_node_observation) {
                    pos = 0;
                    ImGui::TableNextRow();
                }
                ImGui::TableNextColumn();
            }
        }

        ImGui::EndTable();
    }

    if (ImGui::TreeNode("simulation-wrappers")) {
        for (const auto& c : selected.children) {
            if (not(c.is_model() and sim_ed.pj.sim.models.exists(c.mdl) and
                    sim_ed.pj.sim.models.get(c.mdl).type ==
                      dynamics_type::simulation_wrapper))
                continue;

            const auto& sim_wrapper = get_dyn<simulation_wrapper>(
              sim_ed.pj.sim.models.get(c.mdl));

            if (sim_wrapper.state != simulation_wrapper::run_state::finish)
                continue;

            if (not sim_ed.pj.sim.sims.exists(sim_wrapper.sim_id))
                continue;

            auto&       embed_sims = sim_ed.pj.sim.sims.get(sim_wrapper.sim_id);
            const auto& sub_obs    = embed_sims.embedded_sims.get<
              embedded_simulation::simulation_observation>();

            const auto& sim_src = sim_ed.pj.sim.sims.get(sim_wrapper.sim_id);
            const auto& select_names  = sim_src.selections.get<name_str>();
            const auto& select_models = sim_src.selections.get<model_id>();
            for (const auto select_id : sim_src.selections) {
                const auto select_idx = get_index(select_id);

                ImGui::PushID(select_idx);

                if (ImGui::TreeNode(select_names[select_idx].c_str())) {
                    const auto label = format_n<64>(
                      "{}##{}", select_names[select_idx].sv(), select_idx);

                    if (ImPlot::BeginPlot(label.c_str(), ImVec2(-1, 400))) {
                        ImPlot::SetupAxes(
                          nullptr, nullptr, ImPlotAxisFlags_AutoFit,
                          ImPlotAxisFlags_AutoFit | ImPlotAxisFlags_RangeFit);
                        for (const auto id : embed_sims.embedded_sims) {
                            const auto idx = get_index(id);

                            if (const auto* data = sub_obs[idx].get(
                                  select_models[select_idx])) {
                                ImPlotSpec spec;
                                spec.LineWeight = 1.f;
                                spec.MarkerSize = 6.f;
                                spec.Flags      = ImPlotLineFlags_SkipNaN;

                                ImPlot::PlotLineG(
                                  format_n<64>("{}", idx).c_str(),
                                  resampled_sample_point,
                                  resampled_sample_data(data->values),
                                  length(data->values), spec);
                            }
                        }

                        ImPlot::EndPlot();
                    }

                    ImGui::TreePop();
                }

                ImGui::PopID();
            }
        }
        ImGui::TreePop();
    }
}

static void show_simulation_editor_treenode(application&    app,
                                            project_editor& ed,
                                            tree_node&      tn) noexcept
{
    const auto ret = app.mod.read(
      [&](const auto&, const auto& ids) noexcept
        -> std::optional<std::pair<component_type, component::sub_id>> {
          if (ids.exists(tn.id)) {
              const auto type   = ids.components[tn.id].type;
              const auto sub_id = ids.components[tn.id].id;
              return std::make_pair(type, sub_id);
          } else {
              return std::nullopt;
          }
      });

    if (ret.has_value()) {
        switch (ret->first) {
        case component_type::none:
            break;

        case component_type::generic:
            ed.generic_sim.display(app, ed);
            break;

        case component_type::grid:
            app.grid_sim.display(app, ed, tn, ret->second.grid_id);
            break;

        case component_type::graph:
            ed.graph_ed.show(app, ed, tn);
            break;

        case component_type::hsm:
            app.hsm_sim.show_observations(app, ed, tn, ret->second.hsm_id);
            break;

        case component_type::simulation:
            // app.sim_ed.show_observations(app, ed, tn, ret->second.sim_id);
            break;
        }
    }
}

/// The observations of the selected component, or of all the project
/// without selection.
static void show_scope_observations(application&    app,
                                    project_editor& ed,
                                    tree_node*      selected) noexcept
{
    if (selected)
        show_component_observations(app, ed, *selected);
    else
        (void)show_project_observations(app, ed);
}

/// "Project > root > ... > selected": the scope of the tabs. A click on the
/// project or on a parent changes the selection.
static void show_scope_breadcrumb(application& app, project_editor& ed) noexcept
{
    auto next = ed.m_selected_tree_node;

    if (ImGui::SmallButton("Project"))
        next = undefined<tree_node_id>();

    small_vector<const tree_node*, max_component_stack_size> path;
    for (const auto* tn = ed.pj.tree_nodes.try_to_get(ed.m_selected_tree_node);
         tn and path.can_alloc(1); tn = tn->tree.get_parent())
        path.emplace_back(tn);

    app.mod.read([&](const auto&, const auto& ids) noexcept {
        for (auto i = static_cast<int>(path.size()) - 1; i >= 0; --i) {
            const auto& tn = *path[i];

            const auto& compo = ids.components[tn.id];
            const auto  name  = format_n<127>("{} ({})", compo.name.sv(),
                                              tn.unique_id.sv());

            ImGui::SameLine();
            ImGui::TextUnformatted(">");
            ImGui::SameLine();

            ImGui::PushID(i);
            if (i == 0) {
                ImGui::TextFormat("{} - {}", name.sv(),
                                  component_type_names[ordinal(compo.type)]);
            } else if (ImGui::SmallButton(name.c_str())) {
                next = ed.pj.tree_nodes.get_id(tn);
            }
            ImGui::PopID();
        }
    });

    if (next != ed.m_selected_tree_node)
        ed.select(app, next);
}

void project_editor::show_observations_window_content(application& app) noexcept
{
    if (not sim_player.simulation_readable()) {
        ImGui::TextUnformatted("Restoring the simulation...");
        return;
    }

    show_scope_observations(app, *this,
                            pj.tree_nodes.try_to_get(m_selected_tree_node));
}

auto project_editor::show(application& app) noexcept -> show_result_t
{
    // Before the window of the project: its early returns do not skip it.
    if (show_observations_window) {
        ImGui::SetNextWindowSize(ImVec2(600.f, 400.f), ImGuiCond_FirstUseEver);
        if (ImGui::Begin(observations_title.c_str(),
                         &show_observations_window)) {
            show_observations_window_content(app);
        }
        ImGui::End();
    }

    if (not is_dock_init) {
        ImGui::SetNextWindowDockID(app.get_main_dock_id());
        is_dock_init = true;
    }

    bool is_open = true;
    if (not ImGui::Begin(title.c_str(), &is_open)) {
        ImGui::End();
        return is_open ? show_result_t::success
                       : show_result_t::request_to_close;
    }

    if (not sim_player.simulation_readable()) {
        ImGui::TextUnformatted("Restoring the simulation...");
        ImGui::End();
        return is_open ? show_result_t::success
                       : show_result_t::request_to_close;
    }

    if (ImGui::BeginTable("##ed", 2, ImGuiTableFlags_Resizable)) {
        ImGui::TableSetupColumn("Hierarchy", ImGuiTableColumnFlags_WidthStretch,
                                0.2f);
        ImGui::TableSetupColumn("Graph", ImGuiTableColumnFlags_WidthStretch,
                                0.8f);

        const auto old_selected_tree_node = m_selected_tree_node;

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);
        show_settings_and_hierarchy(app);

        ImGui::TableSetColumnIndex(1);
        if (ImGui::BeginChild("##ed-sim", ImGui::GetContentRegionAvail())) {
            show_scope_breadcrumb(app, *this);

            auto* selected = pj.tree_nodes.try_to_get(m_selected_tree_node);
            if (m_selected_tree_node != old_selected_tree_node)
                graph_ed.request_update();

            // The same tabs for the two scopes: the active tab stays when the
            // selection changes.
            if (ImGui::BeginTabBar("##SimulationTabBar")) {
                if (ImGui::BeginTabItem("Graph")) {
                    if (selected)
                        show_simulation_editor_treenode(app, *this, *selected);
                    else
                        flat_sim.display(app, *this);
                    ImGui::EndTabItem();
                }

                if (ImGui::BeginTabItem("Parameters")) {
                    if (selected)
                        show_local_simulation_settings(app, *this, *selected);
                    else
                        show_project_parameters(app, *this);
                    ImGui::EndTabItem();
                }

                if (ImGui::BeginTabItem("Observations")) {
                    if (show_observations_window) {
                        ImGui::TextUnformatted(
                          "Shown in the observations window.");
                        if (ImGui::Button("Back to the tab"))
                            show_observations_window = false;
                    } else {
                        if (ImGui::Button("Open in a window"))
                            show_observations_window = true;
                        show_scope_observations(app, *this, selected);
                    }
                    ImGui::EndTabItem();
                }

                ImGui::EndTabBar();
            }
        }

        ImGui::EndChild();
        ImGui::EndTable();
    }

    ImGui::End();

    return is_open ? show_result_t::success : show_result_t::request_to_close;
}

} // namesapce irt
