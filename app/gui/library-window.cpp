// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/modeling-helpers.hpp>

#include "application.hpp"
#include "editor.hpp"
#include "imgui.h"
#include "internal.hpp"

namespace irt {

/// @return Why the component can not be deleted, empty if it can.
static small_string<96> deletion_obstacle(const application&      app,
                                          const component_access& ids,
                                          const component_id      id) noexcept
{
    if (const auto user = ids.find_user(id); is_defined(user))
        return format_n<96>("used by {}", ids.components[user].name.sv());

    for (const auto& ed : app.pjs)
        for (const auto& tn : ed.pj.tree_nodes)
            if (tn.id == id)
                return format_n<96>("used by the project {}", ed.title.sv());

    return {};
}

void library_window::show_component_popup_menu(
  const file_access&      fs,
  const component_access& ids,
  const component_id      compo_id) noexcept
{
    using namespace std::string_view_literals;

    auto& app = container_of(this, &application::library_wnd);

    if (ImGui::BeginPopupContextItem()) {
        const auto loaded   = is_loaded(ids.components[compo_id].file_status);
        const auto file_id  = ids.component_file_paths[compo_id].file;
        const auto is_saved = fs.file_paths.try_to_get(file_id) != nullptr;

        if (ImGui::MenuItem("New generic component"))
            app.component_ed.add_generic_component_data();

        if (ImGui::MenuItem("New grid component"))
            app.component_ed.add_grid_component_data();

        if (ImGui::MenuItem("New graph component"))
            app.component_ed.add_graph_component_data();

        if (ImGui::MenuItem("New HSM component"))
            app.component_ed.add_hsm_component_data();

        if (ImGui::MenuItem("New simulation component"))
            app.component_ed.add_simulation_component_data();

        ImGui::Separator();

        if (ImGui::MenuItem("Copy", nullptr, false, loaded)) {
            app.post_modeling_write([compo_id](auto&, auto& ids) noexcept {
                if (not ids.can_alloc_component(1)) {
                    log(log_level::error,
                        "library: fail to copy model: too many component"sv);
                    return;
                }

                const auto c = ids.copy(compo_id);
                if (c.has_error()) {
                    log(log_level::error, "library: fail to copy model"sv);
                    return;
                }
            });
        }

        if (ImGui::MenuItem("Open as text file", nullptr, false, is_saved)) {
            if (app.file_viewers.can_alloc(1)) {
                auto& viewer = app.file_viewers.alloc();
                viewer.update(app, file_id);
            }
        }

        if (ImGui::MenuItem("Set as main project model", nullptr, false,
                            loaded)) {
            app.try_set_component_as_project(fs, ids, compo_id);
        }

        const auto obstacle = deletion_obstacle(app, ids, compo_id);
        if (ImGui::MenuItem("Delete component", obstacle.c_str(), false,
                            obstacle.empty()))
            to_delete = { .compo_id = compo_id,
                          .file_id  = file_id,
                          .request  = true };

        ImGui::EndPopup();
    }
}

void library_window::show_delete_modal() noexcept
{
    constexpr auto title = "Delete?##library-delete";

    auto& app = container_of(this, &application::library_wnd);

    if (std::exchange(to_delete.request, false))
        ImGui::OpenPopup(title);

    const auto center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (not ImGui::BeginPopupModal(title, nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize))
        return;

    const auto compo_id = to_delete.compo_id;
    const auto file_id  = to_delete.file_id;

    app.mod.read([&](const auto& fs, const auto& ids) noexcept {
        if (ids.exists(compo_id))
            ImGui::TextFormat("Component: {}",
                              ids.components[compo_id].name.sv());

        if (const auto file = make_file(fs, file_id); file.has_value())
            ImGui::TextFormat("The file {} is removed from the disk.",
                              file->sv());
        else
            ImGui::TextUnformatted("This component was never saved.");
    });
    ImGui::TextUnformatted("This can not be undone.");

    if (ImGui::Button("Delete", ImVec2(120, 0))) {
        if (is_defined(compo_id)) {
            app.component_ed.close(compo_id);
            app.post_modeling_write(
              [compo_id, file_id](auto& fs, auto& ids) noexcept {
                  fs.remove_file(file_id);
                  ids.free(compo_id);
              });
        } else {
            if (const auto open_file = get_open_file(file_id))
                app.request_close_project_window(open_file->pj_id);

            app.post_modeling_write(
              [file_id](auto& fs, auto&) noexcept { fs.remove_file(file_id); });
        }
        ImGui::CloseCurrentPopup();
    }

    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0)))
        ImGui::CloseCurrentPopup();
    ImGui::SetItemDefaultFocus();

    ImGui::EndPopup();
}

void library_window::show_file_project(const file_access&      fs,
                                       const component_access& ids,
                                       const file_path&        file,
                                       const file_path_id      file_id) noexcept
{
    debug::ensure(file.type == file_type::project_file);

    auto& app = container_of(this, &application::library_wnd);

    const auto* name            = file.path.c_str();
    const auto  target_file     = get_open_file(file_id);
    const auto  is_project_open = target_file.has_value();

    if (ImGui::Selectable(name, is_project_open, false)) {
        app.try_open_project_window(fs, ids, file_id);
    }

    if (ImGui::BeginPopupContextItem()) {
        if (is_project_open) {
            if (ImGui::MenuItem("Close project")) {
                app.request_close_project_window(target_file->pj_id);
            }
        } else {
            if (ImGui::MenuItem("Open project")) {
                app.try_open_project_window(fs, ids, file_id);
            }
        }

        ImGui::Separator();

        if (ImGui::MenuItem("Delete file"))
            to_delete = { .compo_id = undefined<component_id>(),
                          .file_id  = file_id,
                          .request  = true };

        ImGui::EndPopup();
    }
}

void library_window::show_file_component(const file_access&      fs,
                                         const component_access& ids,
                                         const component_id      id) noexcept
{
    auto&       app      = container_of(this, &application::library_wnd);
    const bool  selected = app.component_ed.is_component_open(id);
    const auto& compo    = ids.components[id];
    const auto  status   = compo.file_status;

    const auto* f = fs.file_paths.try_to_get(ids.component_file_paths[id].file);
    if (not f)
        return;

    ImGui::PushID(ordinal(id));

    auto im = ids.component_colors[id];

    if (ImGui::ColorEdit4("Color selection", im.data(),
                          ImGuiColorEditFlags_NoInputs |
                            ImGuiColorEditFlags_NoLabel)) {
        if (ids.exists(id)) {
            app.post_modeling_write([id, im](auto&, auto& ids) noexcept {
                if (ids.exists(id)) {
                    ids.component_colors[id] = im;
                    ids.components[id]
                      .file_status = component_file_status::modified;
                }
            });
        }
    }

    ImGui::SameLine();

    // The name is in the file: an unreadable one has no name.
    const auto name = compo.name.empty()
                        ? format_n<160>("{}", f->path.sv())
                        : format_n<160>("{} ({})", compo.name.sv(),
                                        f->path.sv());

    // A disabled item has no popup menu: an unreadable file keeps its own, to
    // be opened as text or deleted.
    const auto loaded = is_loaded(status);
    if (not loaded)
        ImGui::PushStyleColor(ImGuiCol_Text,
                              ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));

    if (ImGui::Selectable(name.c_str(), selected) and loaded)
        app.component_ed.request_to_open(id);

    if (not loaded)
        ImGui::PopStyleColor();

    show_component_popup_menu(fs, ids, id);
    ImGui::PopID();

    ImGui::PushStyleColor(ImGuiCol_Text,
                          ImGui::GetStyle().Colors[ImGuiCol_TextDisabled]);

    switch (status) {
    case component_file_status::pending:
        ImGui::SameLine();
        ImGui::TextUnformatted(" (waiting)");
        break;
    case component_file_status::unreadable:
        ImGui::SameLine();
        ImGui::TextUnformatted(" (unreadable)");
        break;
    case component_file_status::saved:
        break;
    case component_file_status::modified:
        ImGui::SameLine();
        ImGui::TextUnformatted(" (modified)");
        break;
    }

    ImGui::PopStyleColor();
}

void library_window::show_notsaved_content(
  const file_access&        fs,
  const component_access&   ids,
  const bitflags<file_type> flags) noexcept
{
    auto& app = container_of(this, &application::library_wnd);

    if (flags[file_type::component_file]) {
        for (const auto id : ids) {
            const auto& compo        = ids.components[id];
            const auto& file         = ids.component_file_paths[id];
            const auto  f_id         = file.file;
            const auto  is_not_saved = not fs.file_paths.try_to_get(f_id);

            if (is_not_saved) {
                auto       color    = ids.component_colors[id];
                const auto selected = app.component_ed.is_component_open(id);

                ImGui::PushID(reinterpret_cast<const void*>(&compo));
                if (ImGui::ColorEdit4("Color selection", color.data(),
                                      ImGuiColorEditFlags_NoInputs |
                                        ImGuiColorEditFlags_NoLabel)) {
                    app.post_modeling_write(
                      [id, color](auto&, auto& ids) noexcept {
                          if (ids.exists(id)) {
                              ids.component_colors[id] = color;
                          }
                      });
                }

                ImGui::SameLine(50.f);
                if (ImGui::Selectable(compo.name.c_str(), selected))
                    app.component_ed.request_to_open(id);

                show_component_popup_menu(fs, ids, id);
                ImGui::PopID();
            }
        }
    }

    if (flags[file_type::project_file]) {
        for (const auto& pj : app.pjs) {
            const auto pj_id     = app.pjs.get_id(pj);
            const auto have_file = app.mod.read([&](const auto& fs,
                                                    const auto&) {
                return fs.file_paths.try_to_get(pj.pj.project_file) != nullptr;
            });

            if (not have_file) {
                ImGui::PushID(std::addressof(pj));
                if (ImGui::Selectable(pj.pj.name.c_str(), true)) {
                    ImGui::SetWindowFocus(pj.title.c_str());
                }

                if (ImGui::BeginPopupContextItem()) {
                    if (ImGui::MenuItem("Close project")) {
                        app.request_close_project_window(pj_id);
                    }

                    ImGui::EndPopup();
                }
                ImGui::PopID();
            }
        }
    }
}

void library_window::show_dirpath_content(
  const file_access&        fs,
  const component_access&   ids,
  const dir_path&           dir,
  const bitflags<file_type> flags) noexcept
{
    if (dir.flags[fs_flag::access_error]) {
        ImGui::TextFormatDisabled("{} (can not be read)", dir.path.sv());
        return;
    }

    const auto dir_id = fs.dir_paths.get_id(dir);

    ImGui::PushID(static_cast<int>(get_index(dir_id)));
    if (ImGui::TreeNodeEx("dir", ImGuiTreeNodeFlags_DefaultOpen, "%s",
                          dir.path.c_str())) {
        if (flags[file_type::component_file]) {
            for (const auto id : ids.ids) {
                const auto& file = ids.component_file_paths[id];

                if (const auto* f = fs.file_paths.try_to_get(file.file))
                    if (f->parent == dir_id)
                        show_file_component(fs, ids, id);
            }
        }

        for (const auto file_id : dir.children) {
            const auto* file = fs.file_paths.try_to_get(file_id);
            if (file == nullptr)
                continue;

            ImGui::PushID(file);

            if (file->type == file_type::project_file) {
                if (flags[file_type::project_file])
                    show_file_project(fs, ids, *file, file_id);
            }

            ImGui::PopID();
        }

        ImGui::TreePop();
    }
    ImGui::PopID();
}

void library_window::show_repertories_content(
  const file_access&        fs,
  const component_access&   ids,
  const bitflags<file_type> flags) noexcept
{
    for (const auto id : fs.recorded_paths) {
        const auto* reg_dir = fs.registred_paths.try_to_get(id);
        if (not reg_dir)
            continue;

        const auto* name = reg_dir->name.empty() ? "unknown"
                                                 : reg_dir->name.c_str();

        if (reg_dir->flags[fs_flag::access_error]) {
            ImGui::TextFormatDisabled("{} (can not be read)", name);
            ImGui::SetItemTooltip("%s", reg_dir->path.c_str());
            continue;
        }

        ImGui::PushID(static_cast<int>(get_index(id)));
        if (ImGui::TreeNodeEx("reg", ImGuiTreeNodeFlags_DefaultOpen, "%s",
                              name)) {
            for (const auto dir_id : reg_dir->children) {
                auto* dir = fs.dir_paths.try_to_get(dir_id);
                if (dir)
                    show_dirpath_content(fs, ids, *dir, flags);
            }
            ImGui::TreePop();
        }
        ImGui::PopID();
    }
}

void library_window::show_menu() noexcept
{
    auto& app = container_of(this, &application::library_wnd);

    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu("New")) {
            if (ImGui::MenuItem("generic component"))
                app.component_ed.add_generic_component_data();

            if (ImGui::MenuItem("grid component"))
                app.component_ed.add_grid_component_data();

            if (ImGui::MenuItem("graph component"))
                app.component_ed.add_graph_component_data();

            if (ImGui::MenuItem("hsm component"))
                app.component_ed.add_hsm_component_data();

            if (ImGui::MenuItem("simulation component"))
                app.component_ed.add_simulation_component_data();

            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Options")) {
            auto show_component = flags[file_type::component_file];
            if (ImGui::MenuItem("Display components", nullptr, &show_component))
                flags.set(file_type::component_file, show_component);
            auto show_project = flags[file_type::project_file];
            if (ImGui::MenuItem("Display projects", nullptr, &show_project))
                flags.set(file_type::project_file, show_project);
            auto show_txt = flags[file_type::txt_file];
            if (ImGui::MenuItem("Display text files", nullptr, &show_txt))
                flags.set(file_type::txt_file, show_txt);
            auto show_data = flags[file_type::data_file];
            if (ImGui::MenuItem("Display data files", nullptr, &show_data))
                flags.set(file_type::data_file, show_data);
            auto show_dot = flags[file_type::dot_file];
            if (ImGui::MenuItem("Display dot files", nullptr, &show_dot))
                flags.set(file_type::dot_file, show_dot);
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Examples")) {
            for (auto i = 0; i < internal_component_count; ++i) {
                if (ImGui::MenuItem(internal_component_names[i])) {
                    app
                      .post_modeling_write(
                        [i](auto&, auto& ids) noexcept {
                            const auto compo_id = ids.alloc_generic_component();

                            if (is_undefined(compo_id)) {
                                log(log_level::error,
                                    std::string_view(
                                      "library: can not allocate a new "
                                      "component"));
                                return;
                            }

                            const auto ret = ids.copy(
                              enum_cast<internal_component>(i), compo_id);

                            if (ret.has_error())
                                log(log_level::error, [i](auto& m) {
                                    format(m,
                                           "library: fail to copy {} into a "
                                           "new generic "
                                           "component",
                                           internal_component_names[i]);
                                });
                        });
                }
            }
            ImGui::EndMenu();
        }

        ImGui::EndMenuBar();
    }
}

void library_window::show_file_treeview(
  const file_access&        fs,
  const component_access&   ids,
  const bitflags<file_type> flags) noexcept
{
    if (not ImGui::BeginChild("##library", ImGui::GetContentRegionAvail())) {
        ImGui::EndChild();
    } else {
        show_repertories_content(fs, ids, flags);

        if (ImGui::TreeNodeEx("Not saved", ImGuiTreeNodeFlags_DefaultOpen)) {
            auto& app = container_of(this, &application::library_wnd);
            app.mod.read([&](const auto&, const auto& ids) noexcept {
                show_notsaved_content(fs, ids, flags);
                ImGui::TreePop();
            });
        }

        ImGui::EndChild();
    }
}

void library_window::show() noexcept
{
    if (!ImGui::Begin(library_window::name, &is_open,
                      ImGuiWindowFlags_MenuBar)) {
        ImGui::End();
        return;
    }

    auto& app = container_of(this, &application::library_wnd);

    show_menu();

    app.mod.read([&](const auto& fs, const auto& ids) noexcept {
        if (ImGui::BeginTabBar("Library")) {
            if (ImGui::BeginTabItem("Components")) {
                show_file_treeview(
                  fs, ids, bitflags<file_type>(file_type::component_file));
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Projects")) {
                show_file_treeview(
                  fs, ids, bitflags<file_type>(file_type::project_file));
                ImGui::EndTabItem();
            }

            if (ImGui::BeginTabItem("Files")) {
                show_file_treeview(fs, ids, flags);
                ImGui::EndTabItem();
            }

            ImGui::EndTabBar();
        }
    });

    show_delete_modal();

    ImGui::End();
}

void library_window::add_open_file(const file_path_id file_id,
                                   const project_id   pj_id) noexcept
{
    if (auto* ret = open_file_list.get(file_id)) {
        ret->pj_id = pj_id;
    } else {
        open_file_list.set(file_id, file_target{ .pj_id = pj_id });
    }
}

auto library_window::get_open_file(const file_path_id file_id) noexcept
  -> std::optional<file_target>
{
    auto& app = container_of(this, &application::library_wnd);

    if (auto* ret = open_file_list.get(file_id)) {
        // The project windows are closed without notifying the library.
        const auto* pj = app.pjs.try_to_get(ret->pj_id);
        if (pj and pj->pj.project_file == file_id)
            return *ret;

        open_file_list.erase(file_id);
    }

    return std::nullopt;
}

} // namespace irt
