# irritator_add_tool(<name> SOURCES <files>... [COMPONENTS_OUTPUT <file>
#                    [COMPONENTS_ARGS <args>...] COMMENT <text>])
#
# Builds the library libirritator-<name> from SOURCES and the executable
# irritator-<name> from main.cpp. With COMPONENTS_OUTPUT, the executable
# writes the system components of the graphical interface at build time with
# `irritator-<name> COMPONENTS_ARGS <components directory>`: the target
# <name>-components waits for COMPONENTS_OUTPUT, the last file written,
# relative to the components directory.
function(irritator_add_tool name)
  cmake_parse_arguments(PARSE_ARGV 1 tool "" "COMPONENTS_OUTPUT;COMMENT"
    "SOURCES;COMPONENTS_ARGS")

  add_library(libirritator-${name} STATIC ${tool_SOURCES})
  target_include_directories(libirritator-${name} PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR})
  target_link_libraries(libirritator-${name} PUBLIC libirritator)
  set_target_properties(libirritator-${name} PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON)

  target_compile_options(libirritator-${name} PRIVATE
    $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:GNU>>:
        $<IF:$<BOOL:${WITH_NATIVE_ARCH}>,-pipe -march=native,-pipe>
        $<$<CONFIG:Debug>:-O0 -g -Wall -Wextra>>
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_LESS_EQUAL:${MSVC_TOOLSET_VERSION},142>>:
        /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd5030 /wd4251 /std:c++latest
        $<$<CONFIG:Debug>:/Od /W3 /Zi>>
    $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_GREATER:${MSVC_TOOLSET_VERSION},142>>:
        /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd5030 /wd4251 /std:c++20
        $<$<CONFIG:Debug>:/Od /W3 /Zi>>)

  target_compile_definitions(libirritator-${name} PRIVATE
    $<$<BOOL:${IRRITATOR_DEBUG_COND}>:IRRITATOR_ENABLE_DEBUG>
    $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>
    $<$<CXX_COMPILER_ID:MSVC>:_SCL_SECURE_NO_WARNINGS>)

  add_executable(irritator-${name} main.cpp)
  target_link_libraries(irritator-${name} PRIVATE libirritator-${name})
  set_target_properties(irritator-${name} PROPERTIES CXX_STANDARD 20)
  target_compile_options(irritator-${name} PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /EHsc /Zc:__cplusplus>)

  # The tools run at build time with node on the real file system.
  if (EMSCRIPTEN)
    target_link_options(irritator-${name} PRIVATE
      -sNODERAWFS=1 -sALLOW_MEMORY_GROWTH=1 -sSTACK_SIZE=8MB
      -Wno-pthreads-mem-growth)
  endif ()

  if (NOT tool_COMPONENTS_OUTPUT)
    return()
  endif ()

  set(components
    ${CMAKE_BINARY_DIR}/app/gui/share/irritator-${irritator_VERSION_MAJOR}.${irritator_VERSION_MINOR}/components)

  add_custom_command(
    OUTPUT ${components}/${tool_COMPONENTS_OUTPUT}
    COMMAND irritator-${name} ${tool_COMPONENTS_ARGS} ${components}
    DEPENDS irritator-${name}
    COMMENT "${tool_COMMENT} in ${components}"
    VERBATIM)

  add_custom_target(${name}-components ALL
    DEPENDS ${components}/${tool_COMPONENTS_OUTPUT})
endfunction()

add_subdirectory(digital)
add_subdirectory(dama)
add_subdirectory(leaf)
