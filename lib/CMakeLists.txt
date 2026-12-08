cmake_minimum_required(VERSION 3.15 FATAL_ERROR)
project(libirritator VERSION 0.1.0 LANGUAGES CXX)

set(public_irritator_header
    include/irritator/binary.hpp
    include/irritator/binary-containers.hpp
    include/irritator/binary-simulation.hpp
    include/irritator/container.hpp
    include/irritator/core.hpp
    include/irritator/dot-parser.hpp
    include/irritator/error.hpp
    include/irritator/ext.hpp
    include/irritator/file.hpp
    include/irritator/format.hpp
    include/irritator/global.hpp
    include/irritator/helpers.hpp
    include/irritator/io.hpp
    include/irritator/macros.hpp
    include/irritator/modeling-helpers.hpp
    include/irritator/modeling.hpp
    include/irritator/random.hpp
    include/irritator/simulation-player.hpp
    include/irritator/thread.hpp)

set(private_irritator_sources
    src/binary.cpp
    src/dot-parser.cpp
    src/embedded-simulation.cpp
    src/error.cpp
    src/external_source.cpp
    src/filesystem.cpp
    src/file.cpp
    src/global.cpp
    src/graph-observer.cpp
    src/grid-observer.cpp
    src/hsm.cpp
    src/io.cpp
    src/json.cpp
    src/memory-resource.cpp
    src/modeling.cpp
    src/modeling-helpers.cpp
    src/modeling-generic.cpp
    src/modeling-graph.cpp
    src/modeling-grid.cpp
    src/modeling-internal.cpp
    src/modeling-simulation.cpp
    src/observer.cpp
    src/parameter.cpp
    src/project.cpp
    src/project-simulation.cpp
    src/simulation.cpp
    src/simulation-player.cpp
    src/thread.cpp
    src/variable-observer.cpp
    # fmt is built once here instead of in each source with FMT_HEADER_ONLY.
    ${CMAKE_SOURCE_DIR}/external/fmt/src/format.cc)

add_library(libirritator STATIC ${public_irritator_header} ${private_irritator_sources})
add_library(libirritator::libirritator ALIAS libirritator)

target_sources(libirritator
    PRIVATE ${public_irritator_header}
	PRIVATE ${private_irritator_sources})

target_compile_options(libirritator PRIVATE
    $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:GNU>>:
        $<IF:$<BOOL:${WITH_NATIVE_ARCH}>,-pipe -march=native,-pipe>
        $<$<CONFIG:Debug>:-O0 -g -Wall -Wextra>>
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_LESS_EQUAL:${MSVC_TOOLSET_VERSION},142>>:
        /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd5030 /wd4251 /std:c++latest
        $<$<CONFIG:Debug>:/Od /W3 /Zi>>
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_GREATER:${MSVC_TOOLSET_VERSION},142>>:
        /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd5030 /wd4251 /std:c++20
        $<$<CONFIG:Debug>:/Od /W3 /Zi>>)

target_compile_definitions(libirritator PRIVATE
      $<$<BOOL:${IRRITATOR_DEBUG_COND}>:IRRITATOR_ENABLE_DEBUG>
      $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>
      $<$<CXX_COMPILER_ID:MSVC>:_SCL_SECURE_NO_WARNINGS>
      $<$<CXX_COMPILER_ID:MSVC>:BOOST_UT_DISABLE_MODULE>
      VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
      VERSION_MINOR=${PROJECT_VERSION_MINOR}
      VERSION_PATCH=${PROJECT_VERSION_PATCH}
      IRT_DATAROOTDIR="${CMAKE_INSTALL_FULL_DATAROOTDIR}")

target_include_directories(libirritator PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${CMAKE_CURRENT_BINARY_DIR}/include)

set_target_properties(libirritator PROPERTIES
OUTPUT_NAME "irritators-${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}"
    POSITION_INDEPENDENT_CODE OFF
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON)

include(CMakePackageConfigHelpers)
write_basic_package_version_file(
  ${CMAKE_CURRENT_BINARY_DIR}/IrritatorConfigVersion.cmake
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY AnyNewerVersion)

configure_package_config_file(
    ${CMAKE_CURRENT_LIST_DIR}/cmake/IrritatorConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/IrritatorConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake)

install(TARGETS libirritator
  EXPORT libirritator
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/IrritatorConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/IrritatorConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake)

configure_file(irritator.pc.in
  "${CMAKE_BINARY_DIR}/irritator-${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.pc"
  @ONLY)

install(FILES
  ${CMAKE_BINARY_DIR}/irritator-${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}.pc
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/pkgconfig)

install(DIRECTORY include/irritator
  DESTINATION
  ${CMAKE_INSTALL_INCLUDEDIR}/irritator-${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR})
