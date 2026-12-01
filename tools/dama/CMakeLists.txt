cmake_minimum_required(VERSION 3.15 FATAL_ERROR)
project(irritator-dama VERSION 0.1.0 LANGUAGES CXX)

add_library(libirritator-dama STATIC dama.hpp dama.cpp campaigns.cpp components.cpp stats.hpp stats.cpp)

target_include_directories(libirritator-dama PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(libirritator-dama PUBLIC libirritator)

set_target_properties(libirritator-dama PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON)

target_compile_options(libirritator-dama PRIVATE
  $<$<OR:$<CXX_COMPILER_ID:Clang>,$<CXX_COMPILER_ID:GNU>>:
      $<IF:$<BOOL:${WITH_NATIVE_ARCH}>,-pipe -march=native,-pipe>
      $<$<CONFIG:Debug>:-O0 -g -Wall -Wextra>>
  $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_LESS_EQUAL:${MSVC_TOOLSET_VERSION},142>>:
      /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd5030 /wd4251 /std:c++latest
      $<$<CONFIG:Debug>:/Od /W3 /Zi>>
  $<$<AND:$<CXX_COMPILER_ID:MSVC>,$<VERSION_GREATER:${MSVC_TOOLSET_VERSION},142>>:
      /utf-8 /EHsc /bigobj /Zc:__cplusplus /wd5030 /wd4251 /std:c++20
      $<$<CONFIG:Debug>:/Od /W3 /Zi>>)

target_compile_definitions(libirritator-dama PRIVATE
  $<$<BOOL:${IRRITATOR_DEBUG_COND}>:IRRITATOR_ENABLE_DEBUG>
  $<$<CXX_COMPILER_ID:MSVC>:_CRT_SECURE_NO_WARNINGS>
  $<$<CXX_COMPILER_ID:MSVC>:_SCL_SECURE_NO_WARNINGS>)

add_executable(irritator-dama main.cpp)
target_link_libraries(irritator-dama PRIVATE libirritator-dama)
set_target_properties(irritator-dama PROPERTIES CXX_STANDARD 20)
target_compile_options(irritator-dama PRIVATE
  $<$<CXX_COMPILER_ID:MSVC>:/utf-8 /EHsc /Zc:__cplusplus>)

# The components of the experiments for the graphical interface, written
# again when the tool changes. The project of dama-halving-with-c is the last
# file written.
set(irritator_dama_components
  ${CMAKE_BINARY_DIR}/app/gui/share/irritator-${irritator_VERSION_MAJOR}.${irritator_VERSION_MINOR}/components)

add_custom_command(
  OUTPUT ${irritator_dama_components}/dama-halving-with-c/closed-loop.pirt
  COMMAND irritator-dama components ${irritator_dama_components}
  DEPENDS irritator-dama
  COMMENT "Writing the DEVS-DAMA components in ${irritator_dama_components}"
  VERBATIM)

add_custom_target(dama-components ALL
  DEPENDS ${irritator_dama_components}/dama-halving-with-c/closed-loop.pirt)
