// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/modeling-helpers.hpp>

#include "application.hpp"
#include "editor.hpp"
#include "imgui.h"
#include "internal.hpp"

namespace irt {

static void show_new_component_items(component_editor& ed) noexcept
{
    if (ImGui::MenuItem("Generic component"))
        ed.add_component(component_type::generic);

    if (ImGui::MenuItem("Grid component"))
        ed.add_component(component_type::grid);

    if (ImGui::MenuItem("Graph component"))
        ed.add_component(component_type::graph);

    if (ImGui::MenuItem("HSM component"))
        ed.add_component(component_type::hsm);

    if (ImGui::MenuItem("Simulation component"))
        ed.add_component(component_type::simulation);
}

static void copy_component(application& app, const component_id id) noexcept
{
    app.post_modeling_write([&app, id](auto&, auto& ids) noexcept {
        if (not ids.exists(id))
            return;

        const auto name = make_unique_name(ids, ids.components[id].name.sv());
        const auto copy = ids.copy(id);

        if (copy.has_error()) {
            log(log_level::error,
                std::string_view("library: fail to copy the component"));
            return;
        }

        ids.components[*copy].name = name;
        app.component_ed.request_to_open(*copy);
    });
}

static void add_example(application& app, const int example) noexcept
{
    app.post_modeling_write([&app, example](auto&, auto& ids) noexcept {
        const auto id = ids.alloc_generic_component();

        if (is_undefined(id)) {
            log(log_level::error,
                std::string_view("library: can not allocate a new component"));
            return;
        }

        if (ids.copy(enum_cast<internal_component>(example), id).has_error()) {
            log(log_level::error, [example](auto& m) {
                format(m, "library: fail to copy {} into a new component",
                       internal_component_names[example]);
            });
            ids.free(id);
            return;
        }

        ids.components[id].name = make_unique_name(
          ids, internal_component_names[example]);
        app.component_ed.request_to_open(id);
    });
}

/// @return Why the component and its file can not be deleted, empty if they
/// can. An undefined @a compo_id is for a file that is not a component.
static small_string<96> deletion_obstacle(const application&      app,
                                          const component_access& ids,
                                          const component_id      compo_id,
                                          const file_path_id file_id) noexcept
{
    auto user = ids.find_user(compo_id);
    if (is_undefined(user))
        user = ids.find_file_user(file_id);

    if (is_defined(user))
        return format_n<96>("used by {}", ids.components[user].name.sv());

    if (is_defined(compo_id))
        for (const auto& ed : app.pjs)
            for (const auto& tn : ed.pj.tree_nodes)
                if (tn.id == compo_id)
                    return format_n<96>("used by the project {}",
                                        ed.pj.name.sv());

    return {};
}

static void delete_entry(application&       app,
                         const component_id compo_id,
                         const file_path_id file_id) noexcept
{
    app.post_modeling_write(
      [&app, compo_id, file_id](auto& fs, auto& ids) noexcept {
          // It may be used since the menu was opened.
          if (const auto obstacle = deletion_obstacle(app, ids, compo_id,
                                                      file_id);
              not obstacle.empty()) {
              log(log_level::error, [&](auto& m) noexcept {
                  format(m, "library: nothing is deleted, {}", obstacle.sv());
              });
              return;
          }

          if (is_defined(file_id) and
              not(is_defined(compo_id) ? fs.remove_component_files(file_id)
                                       : fs.remove_file(file_id)))
              return;

          ids.free(compo_id);

          if (const auto pj_id = app.find_project_window(file_id);
              is_defined(pj_id))
              app.request_close_project_window(pj_id);
      });
}

static bool is_text(const file_type kind) noexcept
{
    return not any_equal(kind, file_type::binary_file, file_type::real_file,
                         file_type::irb_file);
}

static const char* status_text(const library_entry&        e,
                               const component_file_status status) noexcept
{
    switch (status) {
    case component_file_status::pending:
        return "(waiting)";
    case component_file_status::unreadable:
        return "(unreadable)";
    case component_file_status::modified:
        return e.info.is_saved() ? "(modified)" : nullptr;
    case component_file_status::saved:
        break;
    }

    return nullptr;
}

bool library_window::is_shown(const library_entry&       e,
                              const bitflags<file_type>& kinds) const noexcept
{
    return kinds[e.kind] and matches(e.info, m_filter.sv());
}

void library_window::show_delete_item(const component_access& ids,
                                      const library_entry&    e) noexcept
{
    const auto& app = container_of(this, &application::library_wnd);

    if (ImGui::IsWindowAppearing())
        m_obstacle = deletion_obstacle(app, ids, e.info.id, e.file_id);

    if (ImGui::MenuItem(is_defined(e.info.id) ? "Delete component"
                                              : "Delete file",
                        m_obstacle.c_str(), false, m_obstacle.empty()))
        m_to_delete = { .compo_id = e.info.id,
                        .file_id  = e.file_id,
                        .request  = true };
}

void library_window::show_component_menu(const component_access& ids,
                                         const library_entry&    e) noexcept
{
    if (not ImGui::BeginPopupContextItem())
        return;

    auto&      app    = container_of(this, &application::library_wnd);
    const auto id     = e.info.id;
    const auto loaded = is_loaded(ids.components[id].file_status);

    if (ImGui::BeginMenu("New")) {
        show_new_component_items(app.component_ed);
        ImGui::EndMenu();
    }

    ImGui::Separator();

    if (ImGui::MenuItem("Copy", nullptr, false, loaded))
        copy_component(app, id);

    if (ImGui::MenuItem("Open as text file", nullptr, false, e.info.is_saved()))
        app.open_text_file(e.file_id);

    if (ImGui::MenuItem("Set as main project model", nullptr, false, loaded))
        app.mod.read([&](const auto& fs, const auto& ids) noexcept {
            app.try_set_component_as_project(fs, ids, id);
        });

    ImGui::Separator();

    show_delete_item(ids, e);

    ImGui::EndPopup();
}

void library_window::show_component(const component_access& ids,
                                    const library_entry&    e) noexcept
{
    auto&      app    = container_of(this, &application::library_wnd);
    const auto id     = e.info.id;
    const auto status = ids.components[id].file_status;
    const auto loaded = is_loaded(status);

    auto color = ids.component_colors[id];
    if (ImGui::ColorEdit4("Color selection", color.data(),
                          ImGuiColorEditFlags_NoInputs |
                            ImGuiColorEditFlags_NoLabel) and
        loaded) {
        app.post_modeling_write([id, color](auto&, auto& ids) noexcept {
            if (ids.exists(id)) {
                ids.component_colors[id] = color;
                ids.components[id]
                  .file_status = component_file_status::modified;
            }
        });
    }

    ImGui::SameLine();

    const auto label = e.info.is_saved() and not e.info.name.empty()
                         ? format_n<160>("{} ({})", e.info.name.sv(),
                                         e.info.file.sv())
                         : format_n<160>("{}##component", e.label());

    // A disabled item has no popup menu: an unreadable file keeps its own, to
    // be opened as text or deleted.
    if (not loaded)
        ImGui::PushStyleColor(ImGuiCol_Text,
                              ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));

    if (ImGui::Selectable(label.c_str(),
                          app.component_ed.is_component_open(id)) and
        loaded)
        app.component_ed.request_to_open(id);

    if (not loaded)
        ImGui::PopStyleColor();

    show_component_menu(ids, e);

    if (const auto* text = status_text(e, status)) {
        ImGui::SameLine();
        ImGui::TextDisabled("%s", text);
    }
}

void library_window::show_project(const component_access& ids,
                                  const library_entry&    e) noexcept
{
    auto&      app     = container_of(this, &application::library_wnd);
    const auto pj_id   = app.find_project_window(e.file_id);
    const auto is_open = is_defined(pj_id);

    const auto open = [&]() noexcept {
        app.mod.read([&](const auto& fs, const auto& ids) noexcept {
            app.try_open_project_window(fs, ids, e.file_id);
        });
    };

    if (ImGui::Selectable(e.info.file.c_str(), is_open))
        open();

    if (ImGui::BeginPopupContextItem()) {
        if (is_open) {
            if (ImGui::MenuItem("Close project"))
                app.pjs.get(pj_id).request_close(app);
        } else if (ImGui::MenuItem("Open project")) {
            open();
        }

        ImGui::Separator();

        show_delete_item(ids, e);
        ImGui::EndPopup();
    }

    if (is_open and app.pjs.get(pj_id).modified) {
        ImGui::SameLine();
        ImGui::TextDisabled("(modified)");
    }
}

void library_window::show_file(const component_access& ids,
                               const library_entry&    e) noexcept
{
    auto& app = container_of(this, &application::library_wnd);

    if (ImGui::Selectable(e.info.file.c_str()) and is_text(e.kind))
        app.open_text_file(e.file_id);

    if (ImGui::BeginPopupContextItem()) {
        if (ImGui::MenuItem("Open as text file", nullptr, false,
                            is_text(e.kind)))
            app.open_text_file(e.file_id);

        ImGui::Separator();
        show_delete_item(ids, e);
        ImGui::EndPopup();
    }
}

void library_window::show_entry(const component_access& ids,
                                const library_entry&    e) noexcept
{
    const auto is_component = is_defined(e.info.id);

    ImGui::PushID(is_component ? "component" : "file");
    ImGui::PushID(static_cast<int>(is_component ? get_index(e.info.id)
                                                : get_index(e.file_id)));

    if (is_component)
        show_component(ids, e);
    else if (e.kind == file_type::project_file)
        show_project(ids, e);
    else
        show_file(ids, e);

    ImGui::PopID();
    ImGui::PopID();
}

void library_window::show_directory(const component_access&    ids,
                                    const dir_path_id          id,
                                    const dir_path&            dir,
                                    const bitflags<file_type>& kinds) noexcept
{
    if (dir.flags[fs_flag::access_error]) {
        ImGui::TextFormatDisabled("{} (can not be read)", dir.path.sv());
        return;
    }

    ImGui::PushID(static_cast<int>(get_index(id)));
    if (ImGui::TreeNodeEx("dir", ImGuiTreeNodeFlags_DefaultOpen, "%s",
                          dir.path.c_str())) {
        for (const auto& e : m_list.in_directory(id))
            if (is_shown(e, kinds))
                show_entry(ids, e);

        ImGui::TreePop();
    }
    ImGui::PopID();
}

void library_window::show_not_saved(const file_access&         fs,
                                    const component_access&    ids,
                                    const bitflags<file_type>& kinds) noexcept
{
    auto& app = container_of(this, &application::library_wnd);

    if (not ImGui::TreeNodeEx("Not saved", ImGuiTreeNodeFlags_DefaultOpen))
        return;

    for (const auto& e : m_list.in_directory(undefined<dir_path_id>()))
        if (is_shown(e, kinds))
            show_entry(ids, e);

    if (kinds[file_type::project_file]) {
        component_entry entry;

        for (auto& ed : app.pjs) {
            entry.name = ed.pj.name;
            if (fs.file_paths.try_to_get(ed.pj.project_file) or
                not matches(entry, m_filter.sv()))
                continue;

            const auto pj_id = app.pjs.get_id(ed);

            ImGui::PushID("project");
            ImGui::PushID(static_cast<int>(get_index(pj_id)));
            if (ImGui::Selectable(ed.title.c_str(), true))
                ImGui::SetWindowFocus(ed.title.c_str());

            if (ImGui::BeginPopupContextItem()) {
                if (ImGui::MenuItem("Close project"))
                    ed.request_close(app);

                ImGui::EndPopup();
            }
            ImGui::PopID();
            ImGui::PopID();
        }
    }

    ImGui::TreePop();
}

void library_window::show_tree(const file_access&         fs,
                               const component_access&    ids,
                               const bitflags<file_type>& kinds) noexcept
{
    const auto is_filtered = not m_filter.empty();

    const auto is_dir_shown = [&](const dir_path_id id) noexcept {
        return not is_filtered or
               std::ranges::any_of(
                 m_list.in_directory(id),
                 [&](const auto& e) noexcept { return is_shown(e, kinds); });
    };

    if (ImGui::BeginChild("##library", ImGui::GetContentRegionAvail())) {
        // The tree of a search has its own state: it starts open, and the
        // nodes closed by the user are still closed after the search.
        ImGui::PushID(is_filtered ? "search" : "all");

        for (const auto id : fs.recorded_paths) {
            const auto* reg = fs.registred_paths.try_to_get(id);
            if (not reg or (is_filtered and
                            std::ranges::none_of(reg->children, is_dir_shown)))
                continue;

            const auto* name = reg->name.empty() ? "unknown"
                                                 : reg->name.c_str();

            if (reg->flags[fs_flag::access_error]) {
                ImGui::TextFormatDisabled("{} (can not be read)", name);
                ImGui::SetItemTooltip("%s", reg->path.c_str());
                continue;
            }

            ImGui::PushID(static_cast<int>(get_index(id)));
            if (ImGui::TreeNodeEx("reg", ImGuiTreeNodeFlags_DefaultOpen, "%s",
                                  name)) {
                for (const auto dir_id : reg->children)
                    if (const auto* dir = fs.dir_paths.try_to_get(dir_id);
                        dir and is_dir_shown(dir_id))
                        show_directory(ids, dir_id, *dir, kinds);

                ImGui::TreePop();
            }
            ImGui::PopID();
        }

        show_not_saved(fs, ids, kinds);
        ImGui::PopID();
    }
    ImGui::EndChild();
}

void library_window::show_delete_modal() noexcept
{
    constexpr auto title = "Delete?##library-delete";

    auto& app = container_of(this, &application::library_wnd);

    if (std::exchange(m_to_delete.request, false))
        ImGui::OpenPopup(title);

    const auto center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (not ImGui::BeginPopupModal(title, nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize))
        return;

    const auto compo_id = m_to_delete.compo_id;
    const auto file_id  = m_to_delete.file_id;

    app.mod.read([&](const auto& fs, const auto& ids) noexcept {
        if (ids.exists(compo_id))
            ImGui::TextFormat("Component: {}",
                              ids.components[compo_id].name.sv());

        if (const auto file = make_file(fs, file_id); file.has_value())
            ImGui::TextFormat("The file {} is removed from the disk.",
                              file->sv());
        else if (is_defined(file_id))
            ImGui::TextUnformatted("Its file is not found.");
        else
            ImGui::TextUnformatted("This component was never saved.");

        if (is_defined(compo_id) and is_defined(file_id))
            ImGui::TextUnformatted("Its description file (.desc) too.");
    });

    if (const auto pj_id = app.find_project_window(file_id); is_defined(pj_id))
        ImGui::TextUnformatted(
          app.pjs.get(pj_id).modified
            ? "The project is open: it is closed and its changes are lost."
            : "The project is open: it is closed.");

    ImGui::TextUnformatted("This can not be undone.");

    if (ImGui::Button("Delete", ImVec2(120, 0))) {
        delete_entry(app, compo_id, file_id);
        ImGui::CloseCurrentPopup();
    }

    ImGui::SameLine();
    if (ImGui::Button("Cancel", ImVec2(120, 0)))
        ImGui::CloseCurrentPopup();
    ImGui::SetItemDefaultFocus();

    ImGui::EndPopup();
}

void library_window::show_menu() noexcept
{
    struct kind_item {
        const char* label;
        file_type   kind;
    };

    static constexpr kind_item kind_items[] = {
        { "Components", file_type::component_file },
        { "Projects", file_type::project_file },
        { "Descriptions", file_type::txt_file },
        { "Data files", file_type::data_file },
        { "Dot files", file_type::dot_file },
        { "Binary files (.bin)", file_type::binary_file },
        { "Real files (.f64)", file_type::real_file },
        { "Simulation results (.irb)", file_type::irb_file },
    };

    auto& app = container_of(this, &application::library_wnd);

    if (not ImGui::BeginMenuBar())
        return;

    if (ImGui::BeginMenu("New")) {
        show_new_component_items(app.component_ed);
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Options")) {
        ImGui::SeparatorText("In the Files tab");
        for (const auto& item : kind_items) {
            auto is_set = m_kinds[item.kind];
            if (ImGui::MenuItem(item.label, nullptr, &is_set))
                m_kinds.set(item.kind, is_set);
        }
        ImGui::EndMenu();
    }

    if (ImGui::BeginMenu("Examples")) {
        for (auto i = 0; i < internal_component_count; ++i)
            if (ImGui::MenuItem(internal_component_names[i]))
                add_example(app, i);
        ImGui::EndMenu();
    }

    ImGui::EndMenuBar();
}

void library_window::show() noexcept
{
    if (not ImGui::Begin(library_window::name, &is_open,
                         ImGuiWindowFlags_MenuBar)) {
        ImGui::End();
        return;
    }

    auto& app = container_of(this, &application::library_wnd);

    show_menu();

    ImGui::SetNextItemWidth(-FLT_MIN);
    FilterInput("Search a name, a directory, a file", m_filter,
                ImGuiInputTextFlags_EscapeClearsAll);

    m_list.update(app.mod);

    app.mod.read([&](const auto& fs, const auto& ids) noexcept {
        const auto show_tab = [&](const char*                label,
                                  const bitflags<file_type>& kinds) noexcept {
            if (ImGui::BeginTabItem(label)) {
                show_tree(fs, ids, kinds);
                ImGui::EndTabItem();
            }
        };

        if (ImGui::BeginTabBar("Library")) {
            show_tab("Components",
                     bitflags<file_type>(file_type::component_file));
            show_tab("Projects", bitflags<file_type>(file_type::project_file));
            show_tab("Files", m_kinds);
            ImGui::EndTabBar();
        }
    });

    show_delete_modal();

    ImGui::End();
}

} // namespace irt
