// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/format.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include "application.hpp"
#include "editor.hpp"
#include "imgui.h"
#include "internal.hpp"

namespace irt {

enum class component_editor_result_type : u8 {
    do_store_component,
    do_store_description,
    do_save_file,
    do_close_menu
};

using component_editor_result = bitflags<component_editor_result_type>;

/// The part after ### is the identifier of the window: it keeps its place
/// when the component is renamed.
static small_string<64> make_title(const std::string_view name,
                                   const component_id     compo_id) noexcept
{
    return format_n<64>("{}###component-{}", name, get_index(compo_id));
}

static bool edit_constant_source(
  external_source_definition::constant_source& cst) noexcept
{
    auto u    = 0;
    auto size = static_cast<int>(cst.data.size());

    if (ImGui::InputInt("length", &size)) {
        size = std::clamp(size, 1, external_source_chunk_size);

        if (std::cmp_not_equal(size, cst.data.size())) {
            cst.data.resize(size, 0.0);
            ++u;
        }
    }

    if (not cst.data.empty()) {
        const auto columns_sz = 3 < cst.data.size() ? 3 : cst.data.size();
        const auto rows_sz    = (cst.data.size() / columns_sz) +
                             ((cst.data.size() % columns_sz) > 0 ? 1 : 0);

        const auto columns = static_cast<int>(columns_sz);
        const auto rows    = static_cast<int>(rows_sz);

        if (ImGui::BeginChild(
              "##zone", ImVec2(ImGui::GetContentRegionAvail().x,
                               ImGui::GetFrameHeightWithSpacing() * rows))) {
            if (ImGui::BeginTable("Values", columns)) {
                for (int j = 0; j < columns; ++j)
                    ImGui::TableSetupColumn(
                      "", ImGuiTableColumnFlags_WidthFixed,
                      (ImGui::GetContentRegionAvail().x -
                       (2 * ImGui::GetStyle().ItemSpacing.x)) /
                        3.f);

                int i = 0;
                int j = 0;

                ImGui::TableNextRow();
                for (sz elem = 0; elem < cst.data.size(); ++elem) {
                    ImGui::TableSetColumnIndex(j);
                    ImGui::PushID(i * columns + j);
                    ImGui::PushItemWidth(-1);
                    if (ImGui::InputDouble("", &cst.data[i * columns + j]))
                        ++u;
                    ImGui::PopItemWidth();
                    ImGui::PopID();

                    ++j;
                    if (j == columns) {
                        j = 0;
                        ImGui::TableNextRow();
                        ++i;
                    }
                }

                ImGui::EndTable();
            }
        }
        ImGui::EndChild();
    }

    return u > 0;
}

/// Selects a file in the directory of the component.
static bool edit_source_file(application&                     app,
                             const component_editor::tab&     tab,
                             file_path_id&                    file,
                             std::initializer_list<file_type> types) noexcept
{
    return app.mod.read([&](const auto& fs, const auto&) noexcept -> bool {
        const auto* f = fs.file_paths.try_to_get(tab.file.file);
        if (not f or not fs.dir_paths.try_to_get(f->parent)) {
            ImGui::TextDisabled("Save the component to select a file");
            return false;
        }

        const auto selected = show_data_file_input(fs, f->parent, file, types);
        if (selected == file)
            return false;

        file = selected;
        return true;
    });
}

static bool edit_source(application&                         app,
                        component_editor::tab&               tab,
                        const external_source_definition::id id) noexcept
{
    auto& name = tab.compo.srcs.data.get<name_str>(id);
    auto& elem = tab.compo.srcs.data
                   .get<external_source_definition::source_element>(id);

    auto u        = 0;
    auto new_name = name;
    if (ImGui::InputFilteredString("name", new_name) and new_name != name) {
        name = new_name;
        ++u;
    }

    switch (elem.type) {
    case source_type::constant:
        u += edit_constant_source(elem.cst);
        break;

    case source_type::binary_file:
        u += edit_source_file(app, tab, elem.bin.file,
                              { file_type::binary_file, file_type::real_file });
        break;

    case source_type::text_file:
        u += edit_source_file(app, tab, elem.txt.file,
                              { file_type::data_file });
        break;

    case source_type::random:
        u += show_random_distribution_input(elem.rnd);
        break;
    }

    return u > 0;
}

static bool show_new_source_menu(external_source_definition& srcs) noexcept
{
    auto created = false;

    if (ImGui::Button("Add a source"))
        ImGui::OpenPopup("##new-source");

    if (ImGui::BeginPopup("##new-source")) {
        const auto available = srcs.data.can_alloc(1);

        if (ImGui::MenuItem("Constant", nullptr, false, available)) {
            srcs.alloc_constant_source();
            created = true;
        }

        if (ImGui::MenuItem("Binary file", nullptr, false, available)) {
            srcs.alloc_binary_source();
            created = true;
        }

        if (ImGui::MenuItem("Text file", nullptr, false, available)) {
            srcs.alloc_text_source();
            created = true;
        }

        if (ImGui::MenuItem("Random", nullptr, false, available)) {
            srcs.alloc_random_source();
            created = true;
        }

        ImGui::EndPopup();
    }

    return created;
}

static bool show_sources(application& app, component_editor::tab& tab) noexcept
{
    auto& srcs    = tab.compo.srcs;
    auto  to_del  = undefined<external_source_definition::id>();
    auto  changed = false;

    for (const auto id : srcs.data) {
        ImGui::PushID(get_index(id));

        if (ImGui::Button("x"))
            to_del = id;

        ImGui::SameLine();
        if (ImGui::TreeNode("source", "%s",
                            srcs.data.get<name_str>(id).c_str())) {
            changed = edit_source(app, tab, id) or changed;
            ImGui::TreePop();
        }

        ImGui::PopID();
    }

    if (is_defined(to_del)) {
        srcs.data.free(to_del);
        changed = true;
    }

    return show_new_source_menu(srcs) or changed;
}

template<typename ComponentEditor>
static component_editor_result display_component_editor_subtable(
  application&           app,
  ComponentEditor&       element,
  component_editor::tab& tab) noexcept
{
    auto&                   ed = app.component_ed;
    component_editor_result action;

    if (ImGui::BeginTable("##ed", 2)) {
        ImGui::TableSetupColumn("Component settings",
                                ImGuiTableColumnFlags_WidthStretch, 0.2f);
        ImGui::TableSetupColumn("Graph", ImGuiTableColumnFlags_WidthStretch,
                                0.8f);
        ImGui::TableHeadersRow();

        ImGui::TableNextRow();
        ImGui::TableSetColumnIndex(0);

        ImGui::BeginChild("ChildR", ImVec2(0, 0), ImGuiChildFlags_Borders,
                          ImGuiWindowFlags_MenuBar);

        if (ImGui::BeginMenuBar()) {
            if (ImGui::BeginMenu("File")) {
                if (ImGui::BeginMenu("Save")) {
                    action |= app.mod.read(
                      [&](const auto& fs,
                          const auto&) noexcept -> component_editor_result {
                          const auto selected = tab.file_select.combobox(
                            app, fs, file_type::component_file,
                            file_selector::flags(
                              file_selector::flag::show_save_button,
                              file_selector::flag::show_cancel_button));

                          if (selected.save) {
                              tab.file.file = selected.file_id;
                              return component_editor_result{
                                  component_editor_result_type::do_save_file,
                                  component_editor_result_type::do_close_menu
                              };
                          }

                          if (selected.close)
                              return component_editor_result{
                                  component_editor_result_type::do_close_menu
                              };

                          return component_editor_result{};
                      });

                    if (action[component_editor_result_type::do_close_menu])
                        ImGui::CloseCurrentPopup();
                    ImGui::EndMenu();
                }

                ImGui::EndMenu();
            }
            ImGui::EndMenuBar();
        }

        name_str copy_name = tab.compo.name;
        if (ImGui::InputFilteredString("Name", copy_name)) {
            tab.compo.name = copy_name;
            action |= component_editor_result_type::do_store_component;
        }

        if (ImGui::CollapsingHeader("Description") and
            ImGui::InputSmallStringMultiline(
              "##description", tab.desc,
              ImVec2(-FLT_MIN, 10.f * ImGui::GetTextLineHeight()),
              ImGuiInputTextFlags_AllowTabInput))
            action |= component_editor_result_type::do_store_description;

        if (tab.io.show(app, tab.id, tab.compo))
            action |= component_editor_result_type::do_store_component;

        if (ImGui::CollapsingHeader("Sources") and show_sources(app, tab))
            action |= component_editor_result_type::do_store_component;

        ImGui::SeparatorText("Content");

        if (app.mod.read([&](const auto&, const auto& ids) noexcept -> bool {
                return element.show_selected_nodes(ed, ids, tab.compo);
            }))
            action |= component_editor_result_type::do_store_component;

        ImGui::EndChild();

        ImGui::TableSetColumnIndex(1);
        if (app.mod.read([&](const auto&, const auto& ids) noexcept -> bool {
                return element.show(ed, ids, tab.compo);
            }))
            action |= component_editor_result_type::do_store_component;

        ImGui::EndTable();
    }

    return action;
}

static void save_component_file(application&       app,
                                const component_id compo_id) noexcept
{
    const auto saved = app.mod.read(
      [&](const auto& fs, const auto& ids) noexcept -> bool {
          if (not ids.exists(compo_id))
              return false;

          const auto& name = ids.components[compo_id].name;
          if (auto ret = app.mod.save(ids, fs, compo_id); not ret) {
              log(log_level::error, [&](auto& msg) {
                  format(msg, "component: fail to save {} (part: {} {})",
                         name.sv(), ordinal(ret.error().cat()),
                         ret.error().value());
              });
              return false;
          }

          log(log_level::notice, [&](auto& msg) {
              format(msg, "component: save {} success", name.sv());
          });
          return true;
      });

    if (not saved)
        app.post_modeling_write([compo_id](auto&, auto& ids) noexcept {
            if (ids.exists(compo_id))
                ids.components[compo_id]
                  .file_status = component_file_status::modified;
        });
}

template<typename T, typename ID>
static auto display_component_editor(component_editor&      ed,
                                     data_array<T, ID>&     data,
                                     const ID               id,
                                     component_editor::tab& tab) noexcept
  -> component_editor::show_result_t
{
    auto& app = container_of(&ed, &application::component_ed);

    const auto do_close = app.mod.read(
      [&](const auto&, const auto& ids) noexcept -> bool {
          const auto version = app.mod.version();
          if (version != tab.version) {
              tab.version = version;

              if (ids.exists(tab.id)) {
                  tab.compo = ids.components[tab.id];
                  tab.file  = ids.component_file_paths[tab.id];
                  tab.desc  = ids.component_descriptions[tab.id];
                  return false;
              }

              return true;
          }

          return false;
      });

    if (do_close)
        return component_editor::show_result_t::request_to_close;

    if (not tab.is_dock_init) {
        ImGui::SetNextWindowDockID(app.get_main_dock_id());
        tab.is_dock_init = true;
    }

    bool is_open = true;

    if (not ImGui::Begin(make_title(tab.compo.name.sv(), tab.id).c_str(),
                         &is_open)) {
        ImGui::End();
        return is_open ? component_editor::show_result_t::success
                       : component_editor::show_result_t::request_to_close;
    }

    component_editor_result action;

    if (auto* element = data.try_to_get(id)) {
        action |= display_component_editor_subtable(app, *element, tab);

        if (is_defined(tab.file.file)) {
            const auto is_valid_filename = app.mod.read(
              [&](const auto& fs, const auto&) noexcept -> bool {
                  if (const auto* f = fs.file_paths.try_to_get(tab.file.file))
                      return is_valid_irt_filename(f->path.sv());

                  return false;
              });

            if (is_valid_filename and
                ImGui::Shortcut(ImGuiMod_Ctrl | ImGuiKey_S)) {
                action |= component_editor_result_type::do_save_file;
            }
        }

        if (action[component_editor_result_type::do_save_file] or
            action[component_editor_result_type::do_store_component] or
            action[component_editor_result_type::do_store_description]) {
            const auto tab_id = ed.tabs.get_id(tab);

            app
              .post_modeling_write(
                [&app, tab_id, action](auto& fs, auto& ids) noexcept {
                    auto* tab = app.component_ed.tabs.try_to_get(tab_id);
                    if (not tab)
                        return;

                    if (not ids.exists(tab->id))
                        return;

                    if (action[component_editor_result_type::do_save_file]) {
                        auto& compo       = ids.components[tab->id];
                        compo             = tab->compo;
                        compo.file_status = component_file_status::modified;
                        ids.component_file_paths[tab->id]   = tab->file;
                        ids.component_descriptions[tab->id] = tab->desc;

                        if (compo.type == component_type::graph and
                            not is_defined(assign_dot_file(fs, ids, tab->id))) {
                            log(log_level::error,
                                std::string_view(
                                  "component: the graph has no dot file, "
                                  "save the component in a directory "
                                  "first"));
                            return;
                        }

                        // Saved before the end of the task: a change made
                        // meanwhile is then seen as not saved. A failure
                        // marks the component as modified again.
                        compo.file_status = component_file_status::saved;

                        // The file is written by a task: the frame does not
                        // wait for the disk.
                        app.add_gui_task([&app, compo_id = tab->id]() noexcept {
                            save_component_file(app, compo_id);
                        });

                        return;
                    }

                    if (action
                          [component_editor_result_type::do_store_component])
                        ids.components[tab->id] = tab->compo;

                    if (action
                          [component_editor_result_type::do_store_description])
                        ids.component_descriptions[tab->id] = tab->desc;

                    ids.components[tab->id]
                      .file_status = component_file_status::modified;
                });
        }
    }

    ImGui::End();

    return is_open ? component_editor::show_result_t::success
                   : component_editor::show_result_t::request_to_close;
}

auto component_editor::display_tab_content(tab& t) noexcept -> show_result_t
{
    auto& app = container_of(this, &application::component_ed);

    switch (t.type) {
    case component_type::generic:
        return display_component_editor(*this, app.generics, t.data.generic, t);
    case component_type::grid:
        return display_component_editor(*this, app.grids, t.data.grid, t);
    case component_type::graph:
        return display_component_editor(*this, app.graphs, t.data.graph, t);
    case component_type::hsm:
        return display_component_editor(*this, app.hsms, t.data.hsm, t);
    case component_type::simulation:
        return display_component_editor(*this, app.sims, t.data.sim, t);
    case component_type::none:
        break;
    }

    return show_result_t::success;
}

void component_editor::free_tab(tab& t) noexcept
{
    auto& app = container_of(this, &application::component_ed);

    switch (t.type) {
    case component_type::generic:
        app.generics.free(t.data.generic);
        break;
    case component_type::grid:
        app.grids.free(t.data.grid);
        break;
    case component_type::graph:
        app.graphs.free(t.data.graph);
        break;
    case component_type::hsm:
        app.hsms.free(t.data.hsm);
        break;
    case component_type::simulation:
        app.sims.free(t.data.sim);
        break;
    case component_type::none:
        break;
    }

    tabs.free(t);
}

component_editor::component_editor() noexcept
  : tabs{ component_editor::max_tab }
{}

void component_editor::display() noexcept
{
    // A closed tab cannot be freed while the tabs are iterated.
    small_vector<tab_id, max_tab> to_close;

    for (auto& t : tabs)
        if (display_tab_content(t) == show_result_t::request_to_close)
            to_close.push_back(tabs.get_id(t));

    for (const auto id : to_close)
        free_tab(tabs.get(id));
}

static auto find_in_tabs(
  const data_array<component_editor::tab, component_editor::tab_id>& v,
  const component_id id) noexcept -> component_editor::tab_id
{
    for (const auto& d : v)
        if (d.id == id)
            return v.get_id(d);

    return undefined<component_editor::tab_id>();
}

void component_editor::close(const component_id id) noexcept
{
    if (auto* t = tabs.try_to_get(find_in_tabs(tabs, id)))
        free_tab(*t);
}

void component_editor::request_to_open(const component_id id) noexcept
{
    auto& app = container_of(this, &application::component_ed);

    app.mod.read([&](const auto& fs, const auto& ids) noexcept {
        if (not ids.exists(id))
            return;

        const auto& compo = ids.components[id];

        if (is_component_open(id)) {
            ImGui::SetWindowFocus(make_title(compo.name.sv(), id).c_str());
            return;
        }

        // Adds the tab if @a editors has a place for its data.
        const auto open = [&](auto& editors, auto tab_data,
                              const auto&... args) noexcept {
            if (not tabs.can_alloc(1) or not editors.can_alloc(1)) {
                log(log_level::error,
                    std::string_view("component editor: fail to allocate more "
                                     "component editor"));
                return;
            }

            auto& t = tabs.alloc(
              id, compo.type,
              fs.get_full_access(ids.component_file_paths[id].file));
            t.data.*tab_data = editors.get_id(editors.alloc(id, args...));
        };

        using data = decltype(tab::data);

        switch (compo.type) {
        case component_type::generic:
            open(app.generics, &data::generic, compo, compo.id.generic_id,
                 ids.generic_components.get(compo.id.generic_id));
            break;
        case component_type::grid:
            open(app.grids, &data::grid, compo.id.grid_id);
            break;
        case component_type::graph:
            open(app.graphs, &data::graph, compo.id.graph_id);
            break;
        case component_type::hsm:
            open(app.hsms, &data::hsm, compo.id.hsm_id,
                 ids.hsm_components.get(compo.id.hsm_id));
            break;
        case component_type::simulation:
            open(app.sims, &data::sim, compo.id.sim_id,
                 ids.sim_components.get(compo.id.sim_id));
            break;
        case component_type::none:
            break;
        }
    });
}

bool component_editor::is_component_open(const component_id id) const noexcept
{
    return is_defined(find_in_tabs(tabs, id));
}

static component_id alloc_component(component_access&    ids,
                                    const component_type type) noexcept
{
    switch (type) {
    case component_type::generic:
        return ids.alloc_generic_component();
    case component_type::grid:
        return ids.alloc_grid_component();
    case component_type::graph:
        return ids.alloc_graph_component();
    case component_type::hsm:
        return ids.alloc_hsm_component();
    case component_type::simulation:
        return ids.alloc_sim_component();
    case component_type::none:
        break;
    }

    return undefined<component_id>();
}

void component_editor::add_component(const component_type type) noexcept
{
    auto& app = container_of(this, &application::component_ed);

    app.post_modeling_write([this, type](auto&, auto& ids) noexcept {
        if (const auto id = alloc_component(ids, type); is_defined(id))
            request_to_open(id);
    });
}

} // namespace irt
