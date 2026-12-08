irritator_add_tool(leaf
  SOURCES leaf.hpp leaf.cpp components.cpp
  COMPONENTS_ARGS components
  COMPONENTS_OUTPUT leaf/leaf.pirt
  COMMENT "Writing the leaf components")

# A seed gives the same leaf with every compiler: no FMA contraction, whose
# rounding moves the cells by one bit and changes their nearest neighbours.
target_compile_options(libirritator-leaf PRIVATE
  $<$<CXX_COMPILER_ID:AppleClang,Clang,GNU>:-ffp-contract=off>)
