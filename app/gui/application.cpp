// Copyright (c) 2020 INRA Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include <irritator/core.hpp>
#include <irritator/file.hpp>
#include <irritator/io.hpp>
#include <irritator/modeling-helpers.hpp>
#include <irritator/modeling.hpp>

#include "application.hpp"
#include "internal.hpp"
#include "web/web.hpp"

#include <imgui.h>
#include <imgui_internal.h>

namespace irt {

static constexpr const char* empty = "-";

void file_selector::combobox_reg(const file_access& fs) noexcept
{
    const auto* r       = fs.registred_paths.try_to_get(reg_id_);
    const auto* preview = r ? r->path.c_str() : empty;

    if (ImGui::BeginCombo("Path", preview)) {
        if (ImGui::Selectable(empty, r == nullptr)) {
            reg_id_  = undefined<registred_path_id>();
            dir_id_  = undefined<dir_path_id>();
            file_id_ = undefined<file_path_id>();
        }

        const registred_path* list = nullptr;
        while (fs.registred_paths.next(list)) {
            if (list->flags[fs_flag::access_error])
                continue;

            ImGui::PushID(list);
            if (ImGui::Selectable(list->path.c_str(), r == list)) {
                if (r != list) {
                    reg_id_  = fs.registred_paths.get_id(list);
                    dir_id_  = undefined<dir_path_id>();
                    file_id_ = undefined<file_path_id>();
                }
            }
            ImGui::PopID();
        }

        ImGui::EndCombo();
    }
}

dir_path_id get_dir_id(std::atomic<dir_path_id>& dir_ptr,
                       const dir_path_id         other_id) noexcept
{
    return is_defined(dir_ptr.load()) ? dir_ptr.load() : other_id;
}

static void new_file_task(application&                        app,
                          dir_path_id                         dir_id,
                          file_type                           type,
                          std::unique_ptr<directory_path_str> filename,
                          std::atomic<file_path_id>&          file_b) noexcept
{
    app.post_modeling_write(
      [dir_id, name = std::move(filename), type, &file_b](auto& fs, auto&) {
          auto file_id = fs.alloc_file(dir_id, name->sv(), type);
          if (is_undefined(file_id)) {
              log(log_level::error, [&](auto& m) {
                  format(m, "irritator: fail to allocate a new file (max: {})",
                         fs.file_paths.size());
              });
          } else {
              file_b = file_id;
          }
      });
}

static void new_directory_task(application&                        app,
                               registred_path_id                   reg_id,
                               std::unique_ptr<directory_path_str> dirname,
                               std::atomic<dir_path_id>& dir_b) noexcept
{
    app
      .post_modeling_write(
        [reg_id, name = std::move(dirname), &dir_b](auto& fs, auto&) {
            auto dir_id = fs.alloc_dir(reg_id, name->sv());
            if (is_undefined(dir_id)) {
                log(log_level::error, [&](auto& m) {
                    format(
                      m,
                      "irritator: fail to allocate a new directory (max: {})",
                      fs.dir_paths.size());
                });
            } else {
                if (not fs.create_directories(dir_id)) {
                    log(log_level::error, [&](auto& m) {
                        format(
                          m, "irritator: fail to open and create directory {}",
                          name->sv());
                    });

                    fs.dir_paths.free(dir_id);
                    dir_id = undefined<dir_path_id>();
                }
            }

            dir_b = dir_id;
        });
}

void file_selector::combobox_dir(application&       app,
                                 const file_access& fs) noexcept
{
    debug::ensure(fs.registred_paths.try_to_get(reg_id_));

    dir_id_             = get_dir_id(new_dir_, dir_id_);
    const auto& r       = fs.registred_paths.get(reg_id_);
    const auto* d       = fs.dir_paths.try_to_get(dir_id_);
    const auto* preview = d ? d->path.c_str() : empty;
    auto        buffer  = directory_path_str{};

    if (ImGui::BeginCombo("Directory", preview)) {
        if (ImGui::Selectable(empty, d == nullptr)) {
            dir_id_  = undefined<dir_path_id>();
            file_id_ = undefined<file_path_id>();
        }

        for (const auto d_id : r.children) {
            if (const auto* dir = fs.dir_paths.try_to_get(d_id)) {
                ImGui::PushID(dir);
                if (ImGui::Selectable(dir->path.c_str(), d_id == dir_id_)) {
                    if (dir_id_ != d_id) {
                        dir_id_  = d_id;
                        file_id_ = undefined<file_path_id>();
                    }
                }
                ImGui::PopID();
            }
        }

        ImGui::EndCombo();
    }

    if (is_undefined(dir_id_)) {
        if (ImGui::InputDirname("New directory", buffer)) {
            const auto already_exist = [&]() {
                for (const auto d_id : r.children)
                    if (const auto* dir = fs.dir_paths.try_to_get(d_id))
                        if (dir->path == buffer.sv())
                            return true;

                return false;
            }();

            if (not already_exist) {
                new_directory_task(app, reg_id_,
                                   std::make_unique<directory_path_str>(buffer),
                                   new_dir_);
            }
        }
    }
}

void file_selector::combobox_dir_ro(const file_access& fs) noexcept
{
    debug::ensure(fs.registred_paths.try_to_get(reg_id_));

    const auto& r       = fs.registred_paths.get(reg_id_);
    const auto* d       = fs.dir_paths.try_to_get(dir_id_);
    const auto* preview = d ? d->path.c_str() : empty;

    if (ImGui::BeginCombo("Directory", preview)) {
        if (ImGui::Selectable(empty, d == nullptr)) {
            dir_id_  = undefined<dir_path_id>();
            file_id_ = undefined<file_path_id>();
        }

        for (const auto d_id : r.children) {
            if (const auto* dir = fs.dir_paths.try_to_get(d_id)) {
                ImGui::PushID(dir);
                if (ImGui::Selectable(dir->path.c_str(), d_id == dir_id_)) {
                    if (dir_id_ != d_id) {
                        dir_id_  = d_id;
                        file_id_ = undefined<file_path_id>();
                    }
                }
                ImGui::PopID();
            }
        }

        ImGui::EndCombo();
    }
}

file_path_id get_file_id(std::atomic<file_path_id>& file_ptr,
                         const file_path_id         other_id) noexcept
{
    return is_defined(file_ptr.load()) ? file_ptr.load() : other_id;
}

void file_selector::combobox_file(application&       app,
                                  const file_access& fs,
                                  const file_type    type) noexcept
{
    debug::ensure(fs.registred_paths.try_to_get(reg_id_) != nullptr);
    debug::ensure(fs.dir_paths.try_to_get(dir_id_) != nullptr);

    file_id_            = get_file_id(new_file_, file_id_);
    const auto& d       = fs.dir_paths.get(dir_id_);
    const auto* f       = fs.file_paths.try_to_get(file_id_);
    const auto* preview = f ? f->path.c_str() : empty;
    auto        buffer  = file_path_str{};

    if (ImGui::BeginCombo("File", preview)) {
        if (ImGui::Selectable(empty, f == nullptr))
            file_id_ = undefined<file_path_id>();

        for (const auto f_id : d.children) {
            if (const auto* file = fs.file_paths.try_to_get(f_id)) {
                if (file->type == type) {
                    ImGui::PushID(file);
                    if (ImGui::Selectable(file->path.c_str(), f_id == file_id_))
                        file_id_ = f_id;
                    ImGui::PopID();
                }
            }
        }

        ImGui::EndCombo();
    }

    if (is_undefined(file_id_)) {
        if (ImGui::InputFilename("New file", buffer, type)) {
            new_file_task(app, dir_id_, type,
                          std::make_unique<file_path_str>(buffer), new_file_);
        }
    }
}

void file_selector::combobox_file_ro(const file_access& fs,
                                     const file_type    type) noexcept
{
    debug::ensure(fs.registred_paths.try_to_get(reg_id_) != nullptr);
    debug::ensure(fs.dir_paths.try_to_get(dir_id_) != nullptr);

    const auto& d       = fs.dir_paths.get(dir_id_);
    const auto* f       = fs.file_paths.try_to_get(file_id_);
    const auto* preview = f ? f->path.c_str() : empty;

    if (ImGui::BeginCombo("File", preview)) {
        if (ImGui::Selectable(empty, f == nullptr))
            file_id_ = undefined<file_path_id>();

        for (const auto f_id : d.children) {
            if (const auto* file = fs.file_paths.try_to_get(f_id)) {
                if (file->type == type) {
                    ImGui::PushID(file);
                    if (ImGui::Selectable(file->path.c_str(), f_id == file_id_))
                        file_id_ = f_id;
                    ImGui::PopID();
                }
            }
        }

        ImGui::EndCombo();
    }
}

auto file_selector::combobox(application&       app,
                             const file_access& fs,
                             const file_type    type,
                             const flags flags) noexcept -> combo_box_result
{
    auto save  = false;
    auto close = false;

    combobox_reg(fs);

    if (is_defined(reg_id_)) {
        combobox_dir(app, fs);

        if (is_defined(dir_id_)) {
            combobox_file(app, fs, type);

            if (is_defined(file_id_)) {
                const auto have_cancel = flags[flag::show_cancel_button];
                const auto buttons     = have_cancel ? 2 : 1;
                const auto size        = ImGui::ComputeButtonSize(buttons);
                const auto button_name = flags[flag::show_load_button] ? "load"
                                         : flags[flag::show_save_button]
                                           ? "save"
                                           : "select";

                if (ImGui::Button(button_name, size)) {
                    save  = true;
                    close = true;
                }

                ImGui::SameLine();

                if (have_cancel) {
                    if (ImGui::Button("cancel", size)) {
                        save  = false;
                        close = true;
                    }
                }
            }
        }
    }

    return combo_box_result{ .file_id = file_id_,
                             .close   = close,
                             .save    = save };
}

auto file_selector::combobox_ro(const file_access& fs,
                                const file_type    type,
                                const flags flags) noexcept -> combo_box_result
{
    auto save  = false;
    auto close = false;

    combobox_reg(fs);

    if (is_defined(reg_id_)) {
        combobox_dir_ro(fs);

        if (is_defined(dir_id_)) {
            combobox_file_ro(fs, type);

            if (is_defined(file_id_)) {
                const auto have_cancel = flags[flag::show_cancel_button];
                const auto buttons     = have_cancel ? 2 : 1;
                const auto size        = ImGui::ComputeButtonSize(buttons);
                const auto button_name = flags[flag::show_load_button] ? "load"
                                         : flags[flag::show_save_button]
                                           ? "save"
                                           : "select";

                if (ImGui::Button(button_name, size)) {
                    save  = true;
                    close = true;
                }

                ImGui::SameLine();

                if (have_cancel) {
                    if (ImGui::Button("cancel", size)) {
                        save  = false;
                        close = true;
                    }
                }
            }
        }
    }

    return combo_box_result{ .file_id = file_id_,
                             .close   = close,
                             .save    = save };
}

auto get_component_color(const application& app, const component_id id) noexcept
  -> color
{
    return app.mod.read([&](const auto&, const auto& ids) noexcept -> color {
        if (ids.exists(id))
            return ids.component_colors[id];

        const auto c = app.config.vars.colors[style_color::component_undefined];
        return color{ c[0], c[1], c[2], c[3] };
    });
}

auto get_component_u32color(const application& app,
                            const component_id id) noexcept -> ImU32
{
    return to_ImU32(get_component_color(app, id));
}

void simulation_to_cpp::show(const project_editor& ed) noexcept
{
    ImGui::SeparatorText("C++");

    static const char* names[] = { "models and connections", "and final tests",
                                   "and tests in progress" };

    debug::ensure(options <= 2u);

    auto opt = static_cast<int>(options);
    if (ImGui::Combo("##", &opt, names, length(names))) {
        if (opt != static_cast<int>(options)) {
            options = static_cast<u8>(opt);
            status  = status_type::none;
        }
    }

    ImGui::SameLine();

    if (ImGui::Button("generate")) {
        auto& app = container_of(this, &application::sim_to_cpp);

        ed.add_view_task(app, [&app, &ed, opts = options]() noexcept {
            const auto structure = ed.sim_player.player.lock_structure();

            const auto ret = write_test_simulation(
              stdout, ed.pj.name.sv(), ed.pj.sim, ed.pj.sim.limits.begin(),
              ed.pj.sim.limits.end(),
              enum_cast<write_test_simulation_options>(opts));

            std::fflush(stdout);

            app.post_to_frame([&app, ret]() noexcept {
                auto& status = app.sim_to_cpp.status;

                switch (ret) {
                case write_test_simulation_result::success:
                    status = status_type::success;
                    break;

                case write_test_simulation_result::output_error:
                    status = status_type::output_error;
                    break;

                case write_test_simulation_result::external_source_error:
                    status = status_type::external_source_error;
                    break;

                case write_test_simulation_result::hsm_error:
                    status = status_type::hsm_error;
                    break;

                default:
                    status = status_type::none;
                }
            });
        });
    }

    switch (status) {
    case status_type::none:
        break;

    case status_type::success:
        ImGui::TextUnformatted("write success");
        break;

    case status_type::output_error:
        ImGui::TextUnformatted("error writing simulation to output stream");
        break;

    case status_type::external_source_error:
        ImGui::TextUnformatted(
          "error in external source: only use constant-source");
        break;

    case status_type::hsm_error:
        ImGui::TextUnformatted("error in project: missing HSM definition");
        break;
    }
}

application::application(log_history& jn_) noexcept
#if defined(__EMSCRIPTEN__)
  // Six threads whatever the hardware: see PTHREAD_POOL_SIZE.
  : task_mgr{ task_manager_options{ .list_count = 4, .worker_count = 2 } }
#else
  : task_mgr{ task_manager_options{ .list_count = 4, .worker_count = 0 } }
#endif
  , config(get_config_home(true))
  , jn{ jn_ }
  , pjs(16)
  , file_viewers{ 16 }
  , grids{ 16 }
  , graphs{ 16 }
  , generics{ 16 }
  , hsms{ 16 }
  , sims{ 16 }
  , graph_eds{ 16 }
  , copy_obs{ 16 }
{
    settings_wnd.apply_style(config.vars.theme.load());

    task_mgr.start();

    log(log_level::info, [&](auto& m) noexcept {
        format(m,
               "Starting with {} list and {} ordered - {} unordered threads\n",
               task_mgr.list_size(), task_mgr.ordered_worker_size(),
               task_mgr.unordered_worker_size());
    });
}

void application::set_player_task_list(project_editor& ed) noexcept
{
    ed.sim_player.player.set_task_list(task_mgr,
                                       get_task_manager_list(pjs.get_id(ed)));

    // Opened during a frame: its views are drawn in this frame.
    ed.sim_player.frame_lock = ed.sim_player.player.try_lock_structure();
}

application::~application() noexcept
{
    using namespace std::literals;

    log(log_level::info, "Task manager shutdown\n"sv);

    task_mgr.shutdown();

    log(log_level::info, "Application shutdown\n"sv);
}

void application::try_set_component_as_project(const file_access& /*files*/,
                                               const component_access& ids,
                                               const component_id id) noexcept
{
    if (ids.exists(id)) {
        add_gui_task([this, id]() noexcept {
            auto pj = mod.read(
              [&](const auto& fs,
                  const auto& ids) noexcept -> std::unique_ptr<project> {
                  auto pj = std::make_unique<project>();
                  if (const auto ret = pj->set(ids, fs, id); ret.has_error()) {
                      log(log_level::error, [&](auto& m) {
                          format(m, "project: error during import ({})",
                                 ret.error());
                      });
                      return nullptr;
                  }

                  return pj;
              });

            if (pj)
                post_to_frame([this, pj = std::move(pj)]() mutable noexcept {
                    open_project_window(std::move(pj));
                });
        });
    }
}

project_id application::find_project_window(
  const file_path_id file_id) const noexcept
{
    if (is_defined(file_id))
        for (const auto& pj_ed : pjs)
            if (pj_ed.pj.project_file == file_id)
                return pjs.get_id(pj_ed);

    return undefined<project_id>();
}

static small_string<64> make_viewer_title(const text_file_viewer_id id) noexcept
{
    return format_n<64>("file-viewer-{}", get_index(id));
}

void application::open_text_file(const file_path_id file_id) noexcept
{
    for (auto& viewer : file_viewers) {
        if (viewer.file() == file_id) {
            viewer.update(*this, file_id);
            ImGui::SetWindowFocus(
              make_viewer_title(file_viewers.get_id(viewer)).c_str());
            return;
        }
    }

    if (file_viewers.can_alloc(1))
        file_viewers.alloc().update(*this, file_id);
    else
        log(log_level::error,
            std::string_view("library: too many text files are opened"));
}

void application::try_open_project_window(const file_access& /*files*/,
                                          const component_access& /*ids*/,
                                          const file_path_id file_id) noexcept
{
    const auto pj_ed_id = find_project_window(file_id);

    // We found a project already open for this file, we set the focus on this
    // opened project_editor.
    if (is_defined(pj_ed_id)) {
        auto& pj_ed = pjs.get(pj_ed_id);
        ImGui::SetWindowFocus(pj_ed.title.c_str());

    } else {
        // Otherwise we try to open a new project_editor iff the file_id exists,
        // file_id is a project file and file_id can be set as a new project.

        add_gui_task([this, file_id]() noexcept {
            auto pj          = std::make_unique<project>();
            pj->project_file = file_id;

            const auto loaded = mod.read(
              [&](const auto& fs, const auto& ids) noexcept -> bool {
                  if (const auto ret = pj->load(fs, ids); ret.has_error()) {
                      log(log_level::error, [&](auto& m) {
                          format(m, "project: error during import ({})",
                                 ret.error());
                      });
                      return false;
                  }

                  return true;
              });

            if (loaded)
                post_to_frame([this, pj = std::move(pj)]() mutable noexcept {
                    open_project_window(std::move(pj));
                });
        });
    }
}

void application::open_project_window(std::unique_ptr<project> pj) noexcept
{
    if (not pj)
        return;

    for (auto& ed : pjs) {
        if (is_defined(pj->project_file) and
            ed.pj.project_file == pj->project_file) {
            ImGui::SetWindowFocus(ed.title.c_str());
            return;
        }
    }

    // A component can be deleted while a task reads the project.
    const auto is_complete = mod.read(
      [&](const auto&, const auto& ids) noexcept -> bool {
          return std::ranges::all_of(
            pj->tree_nodes,
            [&](const auto& tn) noexcept { return ids.exists(tn.id); });
      });

    if (not is_complete) {
        log(log_level::error,
            std::string_view("project: not opened, one of its components is "
                             "deleted"));
        return;
    }

    if (not pjs.can_alloc(1)) {
        log(log_level::error, [&](auto& msg) noexcept {
            format(msg,
                   "project: there is {} projects opened. Close one before.",
                   pjs.size());
        });
    } else {
        if (auto* pj_released = pj.get()) {
            const auto opened = mod.read(
              [&](const auto& fs, const auto&) noexcept -> bool {
                  const auto  f_id = pj_released->project_file;
                  const auto* f    = fs.file_paths.try_to_get(f_id);

                  if (f) {
                      const auto filename = f->path.sv();
                      const auto dot      = filename.find_last_of('.');
                      const auto label    = filename.substr(0, dot);

                      auto& ed = pjs.alloc(mod, label, std::move(*pj_released));
                      const auto pj_id = pjs.get_id(ed);
                      set_player_task_list(ed);
                      output_ed.add_project(pj_id);
                      return true;
                  }

                  return false;
              });

            if (not opened) {
                const auto next_key = pjs.next_key();
                const auto label    = format_n<32>("project-{}", next_key);
                auto& ed = pjs.alloc(mod, label.sv(), std::move(*pj_released));
                const auto pj_id = pjs.get_id(ed);
                set_player_task_list(ed);
                output_ed.add_project(pj_id);
            }
        }
    }
}

void application::apply_frame_tasks() noexcept
{
    if (m_frame_tasks_mutex.try_lock()) {
        for (auto& fn : m_posted_frame_tasks)
            m_frame_tasks.emplace_back(std::move(fn));
        m_posted_frame_tasks.clear();
        m_frame_tasks_mutex.unlock();
    }

    // A frame task may post another one: it runs at the next frame.
    auto tasks = std::move(m_frame_tasks);
    for (auto& fn : tasks)
        fn();
}

void application::apply_modeling_writes() noexcept
{
    if (m_task_writes_mutex.try_lock()) {
        for (auto& fn : m_task_writes)
            m_main_writes.emplace_back(std::move(fn));
        m_task_writes.clear();
        m_task_writes_mutex.unlock();
    }

    if (m_main_writes.empty())
        return;

    const auto applied = mod.try_write([&](auto& fs, auto& ids) noexcept {
        for (auto& fn : m_main_writes)
            fn(fs, ids);
    });

    if (applied)
        m_main_writes.clear();
}

void application::close_project_window(const project_id pj_id) noexcept
{
    if (pjs.try_to_get(pj_id)) {
        output_ed.remove_project(pj_id);
        pjs.free(pj_id);
    }
}

bool application::init() noexcept
{
    mod.write([&](auto& fs, auto&) {
        if (register_recorded_paths(fs, config.vars.rec_paths) !=
            static_cast<int>(config.vars.rec_paths.recs.size()))
            log(log_level::error, [](auto& msg) noexcept {
                format(msg, "fail to register all the recorded paths");
            });

        for (const auto r_id : fs.recorded_paths) {
            const auto& reg = fs.registred_paths.get(r_id);

            log(log_level::info, [&reg](auto& msg) noexcept {
                format(msg, "{} registred as path `{}' priority: {}",
                       reg.name.sv(), reg.path.sv(), reg.priority);
            });
        }
    });

    if (auto ret = mod.fill_components(); ret.has_error()) {
        log(log_level::warning, [&](auto& msg) noexcept {
            format(msg, "fail to read components ({})", ret.error());
        });
    }

    return true;
}

auto application::show_menu() noexcept -> show_result_t
{
    show_result_t ret = show_result_t::success;

    if (ImGui::BeginMainMenuBar()) {
        if (ImGui::BeginMenu("Irritator")) {
#if defined(__EMSCRIPTEN__)
            if (ImGui::MenuItem("Import files..."))
                web::import_files();
            if (ImGui::MenuItem("Download my files (.zip)"))
                web::download_user_files();
#else
            if (ImGui::MenuItem("Quit") and request_quit())
                ret = show_result_t::request_to_close;
#endif
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("Show Welcome window", nullptr, &show_welcome_wnd);

            ImGui::MenuItem("Show output editor", nullptr, &output_ed.is_open);

            ImGui::MenuItem("Show component hierarchy", nullptr,
                            &library_wnd.is_open);

            ImGui::MenuItem("Show memory usage", nullptr, &memory_wnd.is_open);
            ImGui::MenuItem("Show task usage", nullptr, &task_wnd.is_open);
            ImGui::EndMenu();
        }

        if (ImGui::BeginMenu("Preferences")) {
            ImGui::MenuItem("ImGui demo window", nullptr, &show_imgui_demo);
            ImGui::MenuItem("ImPlot demo window", nullptr, &show_implot_demo);
            ImGui::Separator();
            ImGui::MenuItem("Settings", nullptr, &settings_wnd.is_open);
            ImGui::EndMenu();
        }

        ImGui::EndMainMenuBar();
    }

    if (show_imgui_demo)
        ImGui::ShowDemoWindow(&show_imgui_demo);

    if (show_implot_demo)
        ImPlot::ShowDemoWindow(&show_implot_demo);

    return ret;
}

void application::show_dock() noexcept
{
    static auto first_time = true;
    constexpr ImGuiDockNodeFlags
      dockspace_flags = ImGuiDockNodeFlags_PassthruCentralNode;

    ImGuiViewport* viewport = ImGui::GetMainViewport();
    main_dock_id = ImGui::DockSpaceOverViewport(0, viewport, dockspace_flags);

    if (first_time) {
        first_time = false;

        ImGui::DockBuilderRemoveNode(main_dock_id);
        ImGui::DockBuilderAddNode(main_dock_id, dockspace_flags |
                                                  ImGuiDockNodeFlags_DockSpace);
        ImGui::DockBuilderSetNodeSize(main_dock_id, viewport->Size);

        right_dock_id = ImGui::DockBuilderSplitNode(
          main_dock_id, ImGuiDir_Right, 0.2f, nullptr, &main_dock_id);
        bottom_dock_id = ImGui::DockBuilderSplitNode(
          main_dock_id, ImGuiDir_Down, 0.2f, nullptr, &main_dock_id);

        ImGui::DockBuilderDockWindow(component_editor::name, main_dock_id);
        ImGui::DockBuilderDockWindow(output_editor::name, main_dock_id);

        ImGui::DockBuilderDockWindow(library_wnd.name, right_dock_id);

        ImGui::DockBuilderDockWindow(window_logger::name, bottom_dock_id);

        ImGui::DockBuilderFinish(main_dock_id);
    }

    if (show_welcome_wnd) {
        ImGui::SetNextWindowDockID(get_main_dock_id());

        if (not ImGui::Begin("Welcome", &show_welcome_wnd)) {
            ImGui::End();
        } else {
            ImGui::SetCursorPos(
              ImGui::GetCursorPos() +
              (ImGui::GetContentRegionAvail() - ImVec2(50.f, 15.f)) * 0.5f);
            ImGui::TextFormat("Welcome to Irritator {}.{}.{}", VERSION_MAJOR,
                              VERSION_MINOR, VERSION_PATCH);

            ImGui::End();
        }
    }

    component_ed.display();

    for (auto& ed : pjs) {
        ImGui::PushID(get_index(pjs.get_id(ed)));

        if (ed.show(*this) == project_editor::show_result_t::request_to_close)
            ed.request_close(*this);

        ed.show_close_modal(*this);
        ImGui::PopID();
    }

    {
        text_file_viewer* viewer   = nullptr;
        text_file_viewer* to_close = nullptr;
        while (file_viewers.next(viewer)) {
            if (to_close) {
                file_viewers.free(*to_close);
                to_close = nullptr;
            }

            ImGui::PushID(get_index(file_viewers.get_id(viewer)));

            const auto title = make_viewer_title(file_viewers.get_id(viewer));

            if (viewer->show(*this, title.c_str()) ==
                window_status::request_close) {
                to_close = viewer;
            }

            ImGui::PopID();
        }

        if (to_close)
            file_viewers.free(*to_close);
    }

    for_each_cond(sim_wnds, [&](const auto& v) noexcept {
        if (auto* pj = pjs.try_to_get(v.pj_id)) {
            auto* tn = pj->pj.tree_nodes.try_to_get(v.tn_id);
            auto* go = pj->pj.graph_observers.try_to_get(v.graph_obs_id);
            auto* ge = graph_eds.try_to_get(v.graph_ed_id);

            if (not(tn and go and ge)) {
                if (ge)
                    graph_eds.free(*ge);
                return true;
            }

            // The ### keeps the window when its observation is renamed.
            small_string<128> name;
            format(name, "{}###{}-graph-{}", go->name.sv(), pj->pj.name.sv(),
                   get_index(v.graph_ed_id));

            if (ge->show(name.c_str(), *this, *pj, *tn, *go) ==
                graph_editor::show_result_type::request_to_close) {
                graph_eds.free(*ge);
                return true;
            }
        } else {
            return true;
        }

        return false;
    });

    if (output_ed.is_open)
        output_ed.show();

    if (log_wnd.is_open)
        log_wnd.show();

    if (library_wnd.is_open)
        library_wnd.show();

    for (const auto id : projects_to_close)
        close_project_window(id);

    projects_to_close.clear();
}

bool application::needs_frames() const noexcept
{
    for (const auto& ed : pjs)
        if (ed.sim_player.current != player_controller::mode::paused or
            ed.sim_player.busy.test(std::memory_order_acquire) or
            ed.sim_player.has_result or
            ed.view_tasks.load(std::memory_order_acquire) != 0)
            return true;

    return false;
}

static bool is_unsaved(const component& compo) noexcept
{
    return compo.type != component_type::none and
           compo.file_status == component_file_status::modified;
}

bool application::has_unsaved_changes() const noexcept
{
    for (const auto& ed : pjs)
        if (ed.modified)
            return true;

    return mod.read([](const auto&, const auto& ids) noexcept -> bool {
        for (const auto id : ids)
            if (is_unsaved(ids.components[id]))
                return true;

        return false;
    });
}

bool application::has_pending_changes() const noexcept
{
    if (m_component_saves > 0 or not m_main_writes.empty())
        return true;

    for (const auto& ed : pjs)
        if (ed.save_in_progress.test())
            return true;

    return false;
}

bool application::request_quit() noexcept
{
    if (not has_unsaved_changes() and not has_pending_changes())
        return true;

    if (m_quit_state == quit_status::none)
        m_quit_state = quit_status::ask;

    return false;
}

bool application::show_unsaved_list() noexcept
{
    auto all_have_file = true;

    const auto show_item = [&](const std::string_view kind,
                               const std::string_view name,
                               const bool             has_file) noexcept {
        all_have_file = all_have_file and has_file;

        ImGui::Bullet();
        ImGui::TextFormat("{} {}{}", kind, name,
                          has_file ? "" : " (choose its file to save it)");
    };

    // The buttons stay visible under a long list.
    ImGui::SetNextWindowSizeConstraints(
      ImVec2(0.f, 0.f),
      ImVec2(FLT_MAX, 15.f * ImGui::GetTextLineHeightWithSpacing()));

    if (ImGui::BeginChild("##unsaved", ImVec2(0.f, 0.f),
                          ImGuiChildFlags_AutoResizeX |
                            ImGuiChildFlags_AutoResizeY |
                            ImGuiChildFlags_AlwaysAutoResize))
        mod.read([&](const auto& fs, const auto& ids) noexcept {
            for (const auto& ed : pjs)
                if (ed.modified)
                    show_item("project", ed.pj.name.sv(),
                              fs.file_paths.try_to_get(ed.pj.project_file) !=
                                nullptr);

            for (const auto id : ids)
                if (is_unsaved(ids.components[id]))
                    show_item("component", ids.components[id].name.sv(),
                              fs.file_paths.try_to_get(
                                ids.component_file_paths[id].file) != nullptr);
        });
    ImGui::EndChild();

    return all_have_file;
}

bool application::show_quit_modal() noexcept
{
    constexpr auto modal = "Changes not saved###quit";

    if (m_quit_state != quit_status::none) {
        const auto unsaved = has_unsaved_changes();
        const auto pending = has_pending_changes();

        if (m_quit_state == quit_status::ask and unsaved) {
            m_quit_state = quit_status::none;
            ImGui::OpenPopup(modal);
        } else if (not pending) {
            // After a failed save, the application stays open and the error
            // is in the log.
            m_quit_state = quit_status::none;
            return not unsaved;
        }
    }

    if (not ImGui::BeginPopupModal(modal, nullptr,
                                   ImGuiWindowFlags_AlwaysAutoResize))
        return false;

    auto quit = false;

    ImGui::TextUnformatted("These changes are not saved:");
    const auto can_save = show_unsaved_list() and not has_pending_changes();

    ImGui::BeginDisabled(not can_save);
    if (ImGui::Button("Save all and quit")) {
        for (auto& ed : pjs)
            if (ed.modified)
                ed.save(*this);

        post_modeling_write([this](auto& fs, auto& ids) noexcept {
            for (const auto id : ids)
                if (is_unsaved(ids.components[id]))
                    save_component(fs, ids, id);
        });

        m_quit_state = quit_status::after_save;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndDisabled();

    ImGui::SameLine();
    if (ImGui::Button("Quit without saving")) {
        quit = true;
        ImGui::CloseCurrentPopup();
    }

    ImGui::SameLine();
    if (ImGui::Button("Cancel"))
        ImGui::CloseCurrentPopup();
    ImGui::SetItemDefaultFocus();

    ImGui::EndPopup();

    return quit;
}

auto application::show() noexcept -> show_result_t
{
    apply_modeling_writes();
    apply_frame_tasks();

    for (auto& ed : pjs) {
        ed.sim_player.frame_lock = ed.sim_player.player.try_lock_structure();
        ed.sim_player.curves.receive();
    }

    auto ret = show_menu();
    show_dock();

    if (show_quit_modal())
        ret = show_result_t::request_to_close;

    if (memory_wnd.is_open)
        memory_wnd.show();

    if (task_wnd.is_open)
        task_wnd.show();

    if (settings_wnd.is_open)
        settings_wnd.show();

    // Released before the scheduling: simulation_init() and the next tasks
    // must never wait for the views.
    for (auto& ed : pjs)
        ed.sim_player.frame_lock = {};

    for (auto& ed : pjs)
        ed.schedule_player(*this);

    return ret;
}

static bool is_default_observation_name(std::string_view name) noexcept
{
    if (not name.starts_with("New"))
        return false;

    name.remove_prefix(3);
    if (name.empty())
        return true;

    if (name.front() != ' ')
        return false;

    name.remove_prefix(1);
    return not name.empty() and
           std::ranges::all_of(
             name, [](const char c) noexcept { return c >= '0' and c <= '9'; });
}

name_str observation_name(const component_access& ids,
                          const project&          pj,
                          const component_id      compo_id,
                          const tree_node_id      tn_id,
                          const model_id          mdl_id) noexcept
{
    name_str ret;

    if (const auto* tn = pj.tree_nodes.try_to_get(tn_id)) {
        if (const auto uid = tn->get_unique_id(mdl_id); not uid.empty()) {
            if (ids.exists(compo_id))
                format(ret, "{}/{}", ids.components[compo_id].name.sv(), uid);
            else
                ret = uid;
        }
    }

    return ret;
}

void rename_observation(name_str&              name,
                        const std::string_view previous,
                        const name_str&        next) noexcept
{
    if (next.empty())
        return;

    if (is_default_observation_name(name.sv()) or name.sv() == previous)
        name = next;
}

template<typename Observer>
bool show_select_model_box(const char*     button_label,
                           const char*     popup_label,
                           application&    app,
                           project_editor& ed,
                           tree_node&      tn,
                           Observer&       access) noexcept
{
    auto ret = false;

    if (ImGui::Button(button_label)) {
        debug::ensure(ed.pj.tree_nodes.get_id(tn) == access.parent_id);
        app.component_model_sel.update(ed.pj, access.parent_id, access.compo_id,
                                       access.tn_id, access.mdl_id);

        ImGui::OpenPopup(popup_label);
    }

    const auto center = ImGui::GetMainViewport()->GetCenter();
    ImGui::SetNextWindowPos(center, ImGuiCond_Appearing, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal(popup_label, nullptr,
                               ImGuiWindowFlags_AlwaysAutoResize)) {
        const auto r = app.component_model_sel.combobox("Component", ed.pj);

        ImGui::BeginDisabled(not r.has_value());
        if (ImGui::Button("OK", ImVec2(120, 0)) and r) {
            access.parent_id = r->parent_id;
            access.compo_id  = r->compo_id;
            access.tn_id     = r->tn_id;
            access.mdl_id    = r->mdl_id;
            ImGui::CloseCurrentPopup();
            ret = true;
        }
        ImGui::EndDisabled();

        ImGui::SameLine();
        if (ImGui::Button("Cancel", ImVec2(120, 0)))
            ImGui::CloseCurrentPopup();

        ImGui::EndPopup();
    }

    return ret;
}

template bool show_select_model_box<grid_observer>(const char*,
                                                   const char*,
                                                   application&,
                                                   project_editor&,
                                                   tree_node&,
                                                   grid_observer&) noexcept;

template bool show_select_model_box<graph_observer>(const char*,
                                                    const char*,
                                                    application&,
                                                    project_editor&,
                                                    tree_node&,
                                                    graph_observer&) noexcept;

static void post_plot(application&                  app,
                      const std::span<const double> values) noexcept
{
    auto copy = std::make_unique<vector<double>>(values.size());
    std::ranges::copy(values, copy->begin());

    app.post_to_frame(
      [&app, v = std::move(copy)]() noexcept { app.data_ed.fill_plot(*v); });
}

void application::start_init_source(const project_id  pj_id,
                                    const u64         id,
                                    const source_type type) noexcept
{
    debug::ensure(any_equal(type, source_type::constant, source_type::random));

    auto* sim_ed = pjs.try_to_get(pj_id);
    if (not sim_ed)
        return;

    sim_ed->add_view_task(*this, [this, sim_ed, id, type]() noexcept {
        {
            // The preview works on a copy: the source of the simulation, maybe
            // used by a step now, keeps its state.
            const auto structure = sim_ed->sim_player.player.lock_structure();

            if (type == source_type::constant) {
                const auto constant_id = enum_cast<constant_source_id>(id);

                if (const auto* src = sim_ed->pj.sim.srcs.constant_sources
                                        .try_to_get(constant_id)) {
                    constant_source c(*src);

                    if (c.init().has_error())
                        return;

                    post_plot(*this, std::span(c.buffer.data(), c.length));
                }
            } else {
                const auto random_id = enum_cast<random_source_id>(id);

                if (const auto* original = sim_ed->pj.sim.srcs.random_sources
                                             .try_to_get(random_id)) {
                    random_source c(*original);

                    if (c.init().has_error())
                        return;

                    source      src;
                    source_data data;

                    src.index  = 0;
                    src.buffer = std::span(data.chunk_real);

                    data.chunk_id[0] = 0x648593178264597;
                    data.chunk_id[1] = static_cast<u64>(
                      reinterpret_cast<uintptr_t>(original));
                    data.chunk_id[2] = 0;
                    data.chunk_id[3] = 0;
                    data.chunk_id[4] = 0;
                    data.chunk_id[5] = 0;

                    chunk_type buffer;

                    c.fill(std::span(buffer), src, data);

                    post_plot(*this, std::span(buffer));
                }
            }
        }
    });
}

// text_file_viewer implementation

window_status text_file_viewer::show(application& app,
                                     const char*  title) noexcept
{
    if (not is_dock_init) {
        ImGui::SetNextWindowDockID(app.get_main_dock_id());
        is_dock_init = true;
    }

    bool is_open = true;
    if (not ImGui::Begin(title, &is_open)) {
        ImGui::End();
        return is_open ? window_status::keep_open
                       : window_status::request_close;
    }

    app.mod.read([&](const auto& fs, const auto&) noexcept {
        if (const auto* f = fs.file_paths.try_to_get(file_id))
            ImGui::TextFormat("File name: {}", f->path.sv());
    });

    ImGui::TextWrapped("%.*s", static_cast<int>(content.size()),
                       content.data());

    ImGui::End();

    return is_open ? window_status::keep_open : window_status::request_close;
}

static std::unique_ptr<vector<char>> read_text_file(
  application&       app,
  const file_path_id file_id) noexcept
{
    const auto filename = app.mod.read(
      [&](const auto& fs, const auto&) noexcept {
          return make_file(fs, file_id);
      });

    if (not filename.has_value()) {
        log(log_level::error,
            [&](auto& msg) { msg = "text-file: Fail to create file name"; });
        return nullptr;
    }

    auto file_size = std::uintmax_t{};

    try {
        auto       ec = std::error_code{};
        const auto sv = filename->sv();

        file_size = std::filesystem::file_size(sv, ec);

        if (ec) {
            log(log_level::error, [&](auto& msg) {
                format(msg, "text-file: {} access error", filename->sv());
            });
            return nullptr;
        }
    } catch (...) {
    }

    auto file = file::open(
      *filename, file_mode{ file_open_options::read, file_open_options::text });

    if (file.has_error()) {
        log(log_level::error, [&](auto& msg) {
            format(msg, "text-file: fail to open file {} (part: {} {})",
                   filename->sv(), ordinal(file.error().cat()),
                   file.error().value());
        });
        return nullptr;
    }

    const auto limit = app.config.vars.text_file_viewer_max_file_size.load();

    if (std::cmp_greater(file_size, limit)) {
        log(log_level::error, [&](auto& msg) {
            format(msg, "text-file: file {} is too big to be loaded ({} bytes)",
                   filename->sv(), file_size);
        });

        return nullptr;
    }

    return std::make_unique<vector<char>>(file->read_entire_file());
}

void text_file_viewer::update(application&       app,
                              const file_path_id file_id_) noexcept
{
    file_id = file_id_;

    app.add_gui_task([&app, viewer_id = app.file_viewers.get_id(*this),
                      file_id_]() noexcept {
        app.post_to_frame([&app, viewer_id, file_id_,
                           content = read_text_file(app, file_id_)]() noexcept {
            auto* viewer = app.file_viewers.try_to_get(viewer_id);
            if (viewer and content and viewer->file_id == file_id_)
                viewer->content = std::move(*content);
        });
    });
}

} // namespace irt
