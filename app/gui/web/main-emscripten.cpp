// Copyright (c) 2026 INRAE Distributed under the Boost Software License,
// Version 1.0. (See accompanying file LICENSE_1_0.txt or copy at
// http://www.boost.org/LICENSE_1_0.txt)

#include "application.hpp"
#include "web/web.hpp"

#include <irritator/modeling-helpers.hpp>

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"

#include <GLES3/gl3.h>
#include <GLFW/glfw3.h>

#include <emscripten.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <cstdio>
#include <string_view>

// The functions of irritator-web.js.
// clang-format off
EM_JS(void, irt_js_set_user_dir, (const char* ptr, int len), {
    Module.irtUserDir = UTF8ToString(ptr, len);
});
EM_JS(void, irt_js_download_file, (const char* ptr, int len), {
    Module.irtDownloadFile(UTF8ToString(ptr, len));
});
EM_JS(void, irt_js_download_user_files, (), { Module.irtDownloadUserFiles(); });
EM_JS(void, irt_js_pick_files, (), { Module.irtPickFiles(); });
EM_JS(void, irt_js_started, (), { Module.irtStarted(); });
EM_JS(void, irt_js_failed, (const char* ptr, int len), {
    Module.irtFailed(UTF8ToString(ptr, len));
});
// clang-format on

namespace irt::web {

void download_file(application& app, const file_path_id id) noexcept
{
    app.post_to_frame([&app, id]() noexcept {
        app.mod.read([&](const auto& fs, const auto&) noexcept {
            if (const auto p = make_file(fs, id); p.has_value())
                irt_js_download_file(p->c_str(),
                                     static_cast<int>(p->sv().size()));
        });
    });
}

void download_user_files() noexcept { irt_js_download_user_files(); }

void import_files() noexcept { irt_js_pick_files(); }

} // namespace irt::web

namespace {

struct web_state {
    irt::log_history jn;
    irt::application app{ jn };
    GLFWwindow*      window = nullptr;
};

/// The page shows the @a reason. Returns the exit code of main().
int fail(const std::string_view reason) noexcept
{
    irt_js_failed(reason.data(), static_cast<int>(reason.size()));
    return 1;
}

constexpr std::string_view
  no_webgl = "it needs WebGL 2, which this browser does not provide";

// Set once the application runs: the page calls the functions below between
// two frames, in the main thread.
web_state* g_state = nullptr;

void frame(void* user_data)
{
    auto& state = *static_cast<web_state*>(user_data);

    glfwPollEvents();
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    // A page can not quit: the result is ignored.
    (void)state.app.show();

    ImGui::Render();
    int width = 0, height = 0;
    glfwGetFramebufferSize(state.window, &width, &height);
    glViewport(0, 0, width, height);
    glClearColor(0.45f, 0.55f, 0.60f, 1.00f);
    glClear(GL_COLOR_BUFFER_BIT);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

} // namespace

extern "C" EMSCRIPTEN_KEEPALIVE void irt_web_resize(int width, int height)
{
    if (auto* window = glfwGetCurrentContext())
        glfwSetWindowSize(window, width, height);
}

/// The page wrote new files in the directory of the user: reads them, and
/// opens the project if there is only one.
extern "C" EMSCRIPTEN_KEEPALIVE void irt_web_files_added()
{
    if (not g_state)
        return;

    auto&      app      = g_state->app;
    const auto projects = [&]() noexcept {
        return app.mod.read([](const auto& fs, const auto&) noexcept {
            irt::vector<irt::file_path_id> ret;
            for (const auto& f : fs.file_paths)
                if (f.type == irt::file_type::project_file)
                    ret.emplace_back(fs.file_paths.get_id(f));
            return ret;
        });
    };

    const auto before = projects();
    if (const auto ret = app.mod.fill_components(); ret.has_error())
        irt::log(irt::log_level::error, [&](auto& msg) noexcept {
            irt::format(msg, "fail to read the imported files ({})",
                        ret.error());
        });

    auto id = irt::undefined<irt::file_path_id>();
    int  nb = 0;
    for (const auto p : projects()) {
        if (std::ranges::find(before, p) == before.end()) {
            id = p;
            ++nb;
        }
    }

    if (nb == 1)
        app.post_to_frame([&app, id]() noexcept {
            app.mod.read([&](const auto& fs, const auto& ids) noexcept {
                app.try_open_project_window(fs, ids, id);
            });
        });
}

/// The page asks before it closes if a project or a component is not saved.
extern "C" EMSCRIPTEN_KEEPALIVE int irt_web_have_unsaved()
{
    return g_state and g_state->app.has_unsaved_changes();
}

int main()
{
    glfwSetErrorCallback([](int error, const char* description) {
        std::fprintf(stderr, "Glfw Error %d: %s\n", error, description);
    });

    if (!glfwInit())
        return fail("GLFW does not start");

    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 0);
    glfwWindowHint(GLFW_CLIENT_API, GLFW_OPENGL_ES_API);

    auto* window = glfwCreateWindow(1280, 800, "irritator", nullptr, nullptr);
    if (window == nullptr)
        return fail(no_webgl);
    glfwMakeContextCurrent(window);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    // No ImGuiConfigFlags_ViewportsEnable: a page has a single canvas.

    static const auto init_filename = irt::get_imgui_filename();
    io.IniFilename                  = init_filename.c_str();

    ImGui::StyleColorsDark();

    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplGlfw_InstallEmscriptenCallbacks(window, "#canvas");
    if (not ImGui_ImplOpenGL3_Init("#version 300 es"))
        return fail(no_webgl);

    ImFontConfig font_cfg;
    font_cfg.MergeMode  = false;
    font_cfg.SizePixels = 15.0f;
    if (not io.Fonts->AddFontFromFileTTF("/irritator/fonts/Roboto-Medium.ttf",
                                         0.f, &font_cfg))
        io.Fonts->AddFontDefault(&font_cfg);

    // Never destroyed: the frames run after the end of main().
    auto* state   = new web_state;
    state->window = window;

    if (const auto dir = irt::get_default_user_component_dir(); dir)
        irt_js_set_user_dir(dir->c_str(), static_cast<int>(dir->sv().size()));

    if (not state->app.init())
        return fail("the application does not start");

    const auto icons_fonts = irt::get_font_icons();
    state->app.icons       = io.Fonts->AddFontFromMemoryCompressedTTF(
      icons_fonts.first, icons_fonts.second, 0.f, &font_cfg);

    g_state = state;
    irt_js_started();
    emscripten_set_main_loop_arg(frame, state, 0, false);
    return 0;
}
