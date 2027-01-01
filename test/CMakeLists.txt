cmake_minimum_required(VERSION 3.15 FATAL_ERROR)
project(irritator-test VERSION 0.1.0.0 LANGUAGES CXX)

function(irritator_add_test test_name)
  add_executable(${test_name} utils.hpp;${ARGN})

  set_target_properties(${test_name} PROPERTIES
    COMPILE_DEFINITIONS EXAMPLES_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}\"
    CXX_STANDARD 20)

  target_compile_options(${test_name} BEFORE
    PRIVATE
    $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:GNU>>:
        $<IF:$<BOOL:${WITH_NATIVE_ARCH}>,-pipe -march=native,-pipe>
        $<$<CONFIG:Debug>:-O0 -g -Wall -Wextra>>
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_LESS_EQUAL:${MSVC_TOOLSET_VERSION},142>>:
        /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd4251 /wd5030 /std:c++latest
        $<$<CONFIG:Debug>:/Od /W3 /Zi>>
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_GREATER:${MSVC_TOOLSET_VERSION},142>>:
        /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd4251 /wd5030 /std:c++20
        $<$<CONFIG:Debug>:/Od /W3 /Zi>>)

  target_compile_definitions(${test_name}
    PRIVATE
    $<$<BOOL:${IRRITATOR_DEBUG_COND}>:IRRITATOR_ENABLE_DEBUG>
    $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>
    $<$<CXX_COMPILER_ID:MSVC>:_SCL_SECURE_NO_WARNINGS>
    $<$<CXX_COMPILER_ID:MSVC>:BOOST_UT_DISABLE_MODULE>
    IRT_DATAROOTDIR="${CMAKE_INSTALL_FULL_DATAROOTDIR}")

  target_include_directories(${test_name} PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    $<INSTALL_INTERFACE:include>
    PRIVATE
    src
    ${CMAKE_CURRENT_BINARY_DIR})

  target_link_libraries(${test_name}
    $<$<AND:$<PLATFORM_ID:Linux>,$<CXX_COMPILER_ID:GNU>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,9.0>>:stdc++fs>
    $<$<AND:$<PLATFORM_ID:Linux>,$<CXX_COMPILER_ID:Clang>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,9.0>>:c++fs>
    $<$<AND:$<PLATFORM_ID:Darwin>,$<VERSION_LESS:$<CXX_COMPILER_VERSION>,9.0>>:c++fs>
    threads
    libirritator)

  # The tests run with node on the real file system. main() runs in a pthread
  # to be allowed to wait for the other threads.
  if (EMSCRIPTEN)
    target_link_options(${test_name} PRIVATE
      -sNODERAWFS=1 -sPROXY_TO_PTHREAD=1 -sEXIT_RUNTIME=1
      -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=128MB -sMAXIMUM_MEMORY=4GB
      -sSTACK_SIZE=8MB -sDEFAULT_PTHREAD_STACK_SIZE=8MB
      -Wno-pthreads-mem-growth)
  endif ()

  add_test(NAME ${test_name} COMMAND ${test_name})
endfunction()

irritator_add_test(test-api public-api.cpp)
irritator_add_test(test-binary-containers binary-containers-tests.cpp)
irritator_add_test(test-binary binary-tests.cpp)
irritator_add_test(test-container containers.cpp)
irritator_add_test(test-dama dama.cpp)
target_link_libraries(test-dama libirritator-dama)
irritator_add_test(test-dama-stats dama-stats.cpp)
target_link_libraries(test-dama-stats libirritator-dama)
irritator_add_test(test-digital-circuits digital-circuits.cpp)
target_link_libraries(test-digital-circuits libirritator-digital)
irritator_add_test(test-leaf leaf.cpp)
target_link_libraries(test-leaf libirritator-leaf)

# The random graphs of the graph editor: the generators alone, without the
# graphical interface.
irritator_add_test(test-random-graph random-graph.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../app/gui/graph/random-graph.cpp)
target_include_directories(test-random-graph PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../app/gui/graph)

# The lists of the component selectors of the graphical interface.
irritator_add_test(test-component-list component-list.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../app/gui/component-list.cpp)
target_include_directories(test-component-list PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../app/gui)

# The connections of the ports of a component in the graphical interface.
irritator_add_test(test-component-io component-io.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../app/gui/component-io.cpp
  ${CMAKE_CURRENT_SOURCE_DIR}/../app/gui/component-list.cpp)
target_include_directories(test-component-io PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../app/gui)

# The placement of the cells of a grid in the graphical interface.
irritator_add_test(test-grid-layout grid-layout.cpp)
target_include_directories(test-grid-layout PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../app/gui/grid)

# The functional test of Klaus Dormann, GPL-3.0, is not distributed: its image
# assembled with the default configuration enables a long test of the 6502.
set(IRRITATOR_6502_FUNCTIONAL_TEST "" CACHE FILEPATH
  "The 6502_functional_test.bin of Klaus Dormann to test the 6502")
if (IRRITATOR_6502_FUNCTIONAL_TEST)
  add_test(NAME test-6502-functional
    COMMAND test-digital-circuits
      "cpu-passes-the-functional-test-of-klaus-dormann")
  set_tests_properties(test-6502-functional PROPERTIES
    ENVIRONMENT "IRRITATOR_6502_FUNCTIONAL_TEST=${IRRITATOR_6502_FUNCTIONAL_TEST}"
    LABELS long
    TIMEOUT 14400)
endif ()
irritator_add_test(test-dot-parser dot-parser-test.cpp)
irritator_add_test(test-expected expected-tests.cpp)
irritator_add_test(test-external-sources external-sources.cpp)
irritator_add_test(test-memory-resource memory-resource.cpp)
irritator_add_test(test-model-store model-store.cpp)
irritator_add_test(test-mod-to-sim mod-to-sim.cpp)
irritator_add_test(test-node-editor node-editor.cpp
  ${PROJECT_SOURCE_DIR}/../app/gui/node-editor.cpp
  ${PROJECT_SOURCE_DIR}/../external/imgui/imgui.cpp
  ${PROJECT_SOURCE_DIR}/../external/imgui/imgui_draw.cpp
  ${PROJECT_SOURCE_DIR}/../external/imgui/imgui_tables.cpp
  ${PROJECT_SOURCE_DIR}/../external/imgui/imgui_widgets.cpp)
target_include_directories(test-node-editor PRIVATE
  ${PROJECT_SOURCE_DIR}/../app/gui
  ${PROJECT_SOURCE_DIR}/../external/imgui)
target_compile_definitions(test-node-editor PRIVATE
  IMGUI_USER_CONFIG="${PROJECT_SOURCE_DIR}/../app/gui/imconfig.h")
irritator_add_test(test-qss qss.cpp)
irritator_add_test(test-relative-paths relative-paths.cpp)
irritator_add_test(test-simulations simulations.cpp)
irritator_add_test(test-binary-sims sim-tests.cpp)
irritator_add_test(test-task-manager task-manager.cpp)
irritator_add_test(test-sim-player sim-player.cpp)
