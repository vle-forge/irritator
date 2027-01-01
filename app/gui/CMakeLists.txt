cmake_minimum_required(VERSION 3.15 FATAL_ERROR)
project(irritator-gui VERSION 0.1.0.0 LANGUAGES CXX)

set(gui_sources application.cpp application.hpp component-editor.cpp
    component-io.cpp component-io.hpp component-io-editor.cpp
    component-io-editor.hpp component-list.cpp component-list.hpp component-model-selector.cpp
    component-selector.cpp dialog.cpp dialog.hpp
    editor.cpp editor.hpp flat-simulation-editor.cpp icon-fonts.cpp
    node-editor.cpp node-editor.hpp node-editor-geometry.hpp projection-3d.hpp
    implot.cpp implot.h implot_demo.cpp
    implot_internal.h implot_items.cpp internal.cpp internal.hpp
    library-window.cpp memory-window.cpp output-editor.cpp plot-copy-widget.cpp
    plot-observation-widget.cpp project-external-source-editor.cpp
    project-settings-editor.cpp settings-window.cpp simulation-component.cpp
    project-editor.cpp task-window.cpp window-logger.cpp

    generic/modeling.cpp
    generic/simulation.cpp
    graph/modeling.cpp
    graph/random-graph.cpp
    graph/random-graph.hpp
    graph/observation.cpp
    graph/simulation.cpp
    grid/modeling.cpp
    grid/observation.cpp
    grid/simulation.cpp
    hsm/modeling.cpp
    hsm/simulation.cpp
    simulation/modeling.cpp

    ${PROJECT_SOURCE_DIR}/../../external/imgui/imgui.cpp
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imgui.h
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imgui_demo.cpp
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imgui_draw.cpp
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imgui_tables.cpp
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imgui_widgets.cpp
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imgui_internal.h
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imconfig.h
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imstb_rectpack.h
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imstb_textedit.h
    ${PROJECT_SOURCE_DIR}/../../external/imgui/imstb_truetype.h)

if (WIN32)
    list(APPEND gui_sources
        main-windows.cpp
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_win32.cpp
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_win32.h
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_dx12.h
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_dx12.cpp)
elseif (EMSCRIPTEN)
    list(APPEND gui_sources
        web/main-emscripten.cpp
        web/web.hpp
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_glfw.cpp
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_glfw.h
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_opengl3.cpp
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_opengl3.h)
else ()
    set(OpenGL_GL_PREFERENCE GLVND)
    find_package(OpenGL REQUIRED)
    find_package(glfw3 REQUIRED)
    find_package(GLEW REQUIRED)
    find_package(X11 REQUIRED)
    list(APPEND gui_sources
        main-unix.cpp
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_glfw.cpp
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_glfw.h
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_opengl3.cpp
        ${PROJECT_SOURCE_DIR}/../../external/imgui/backends/imgui_impl_opengl3.h)
endif ()

add_executable(irritator-gui ${gui_sources})

option(USE_TTF "Use true type font" TRUE)

target_include_directories(irritator-gui
    PUBLIC
    $<BUILD_INTERFACE:${CMAKE_SOURCE_DIR}/lib/include>
    $<BUILD_INTERFACE:${CMAKE_BINARY_DIR}/lib/include>
    $<INSTALL_INTERFACE:include>
    PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${PROJECT_SOURCE_DIR}/../../external/imgui/backends
    ${PROJECT_SOURCE_DIR}/../../external/imgui
    ${PROJECT_SOURCE_DIR}/../../external/imgui/examples/libs/gl3w
    $<$<AND:$<PLATFORM_ID:Linux>,$<BOOL:${USE_TTF}>,$<BOOL:${Fontconfig_FOUND}>>:${Fontconfig_INCLUDE_DIRS}>)

target_link_libraries(irritator-gui
    PRIVATE
    $<$<PLATFORM_ID:Linux>:GLEW::GLEW>
    $<$<PLATFORM_ID:Linux>:X11::X11>
    $<$<PLATFORM_ID:Darwin>:GLEW::glew>
    $<$<AND:$<PLATFORM_ID:Linux>,$<CXX_COMPILER_ID:GNU>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,9.0>>:stdc++fs>
    $<$<AND:$<PLATFORM_ID:Linux>,$<CXX_COMPILER_ID:Clang>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,9.0>>:c++fs>
    $<$<AND:$<PLATFORM_ID:Darwin>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,9.0>>:c++fs>
    $<$<AND:$<PLATFORM_ID:Linux>,$<BOOL:${USE_TTF}>,$<BOOL:${Fontconfig_FOUND}>>:${Fontconfig_LIBRARIES}>
    threads
    $<$<PLATFORM_ID:Linux>:dl>
    $<$<PLATFORM_ID:Linux>:OpenGL::GL>
    $<$<PLATFORM_ID:Linux>:glfw>
    $<$<PLATFORM_ID:Darwin>:OpenGL::GL>
    $<$<PLATFORM_ID:Darwin>:glfw>
    $<$<PLATFORM_ID:Windows>:d3d12>
    $<$<PLATFORM_ID:Windows>:dxguid>
    $<$<PLATFORM_ID:Windows>:dxgi>
    $<$<PLATFORM_ID:Windows>:d3dcompiler>
    libirritator)

target_compile_options(irritator-gui
  PRIVATE
    $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:GNU>>:
        $<IF:$<BOOL:${WITH_NATIVE_ARCH}>,-pipe -march=native,-pipe>
        $<$<CONFIG:Debug>:-O0 -g -Wall -Wextra>>
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_LESS_EQUAL:${MSVC_TOOLSET_VERSION},142>>:
        /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd5030 /std:c++latest
        $<$<CONFIG:Debug>:/Od /W3 /Zi>>
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_GREATER:${MSVC_TOOLSET_VERSION},142>>:
        /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd5030 /std:c++20
        $<$<CONFIG:Debug>:/Od /W3 /Zi>>
    $<$<AND:$<PLATFORM_ID:Linux>,$<BOOL:${USE_TTF}>,$<BOOL:${Fontconfig_FOUND}>>:${Fontconfig_COMPILE_OPTIONS}>)

target_compile_definitions(irritator-gui
    PRIVATE
    $<$<AND:$<PLATFORM_ID:Linux>,$<BOOL:${USE_TTF}>,$<BOOL:${Fontconfig_FOUND}>>:IRRITATOR_USE_TTF>
    $<$<AND:$<PLATFORM_ID:Windows>,$<BOOL:${USE_TTF}>>:IRRITATOR_USE_TTF>
    $<$<BOOL:${IRRITATOR_DEBUG_COND}>:IRRITATOR_ENABLE_DEBUG>
    $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>
    $<$<CXX_COMPILER_ID:MSVC>:_SCL_SECURE_NO_WARNINGS>
    IMGUI_USER_CONFIG="${PROJECT_SOURCE_DIR}/imconfig.h"
    VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    VERSION_MINOR=${PROJECT_VERSION_MINOR}
    VERSION_PATCH=${PROJECT_VERSION_PATCH}
    IRT_DATAROOTDIR="${CMAKE_INSTALL_FULL_DATAROOTDIR}")

set_target_properties(irritator-gui PROPERTIES
    OUTPUT_NAME "irritator-${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}"
    CXX_STANDARD 20)

if (EMSCRIPTEN)
    set(web_share share/irritator-${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}/components)

    set_target_properties(irritator-gui PROPERTIES
        OUTPUT_NAME index
        SUFFIX .html
        LINK_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/web/shell.html)
    target_compile_definitions(irritator-gui PRIVATE IMGUI_IMPL_OPENGL_ES3)

    # The pool must hold every thread of the task_manager: a Worker only
    # starts when the main thread returns to the browser, and
    # task_manager::start() waits for the threads without returning.
    target_link_options(irritator-gui PRIVATE
        -sUSE_GLFW=3
        -sMIN_WEBGL_VERSION=2
        -sMAX_WEBGL_VERSION=2
        -sPTHREAD_POOL_SIZE=8
        -sSTACK_SIZE=4MB
        -sDEFAULT_PTHREAD_STACK_SIZE=2MB
        -sINITIAL_MEMORY=256MB
        -sALLOW_MEMORY_GROWTH=1
        -sMAXIMUM_MEMORY=4GB
        -sEXPORTED_RUNTIME_METHODS=ENV,FS,IDBFS,addRunDependency,removeRunDependency
        -lidbfs.js
        -Wno-pthreads-mem-growth
        "SHELL:--shell-file ${CMAKE_CURRENT_SOURCE_DIR}/web/shell.html"
        "SHELL:--preload-file ${CMAKE_CURRENT_BINARY_DIR}/${web_share}@/irritator/${web_share}"
        "SHELL:--preload-file ${CMAKE_SOURCE_DIR}/external/imgui/misc/fonts/Roboto-Medium.ttf@/irritator/fonts/Roboto-Medium.ttf")

    # The components written by the tools must exist before the link.
    add_dependencies(irritator-gui digital-components dama-components
        leaf-components)

    configure_file(web/irritator-web.js irritator-web.js COPYONLY)
    configure_file(web/coi-serviceworker.min.js coi-serviceworker.min.js COPYONLY)
    configure_file(web/coi-serviceworker.LICENSE coi-serviceworker.LICENSE COPYONLY)
endif ()

install(TARGETS irritator-gui
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
