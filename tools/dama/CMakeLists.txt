# The project of dama-halving-with-c is the last file written.
irritator_add_tool(dama
  SOURCES dama.hpp dama.cpp campaigns.cpp components.cpp stats.hpp stats.cpp
  COMPONENTS_ARGS components
  COMPONENTS_OUTPUT dama-halving-with-c/closed-loop.pirt
  COMMENT "Writing the DEVS-DAMA components")
