option(OPENSCAD_AGENT_OCCT23 "Use OCCT23Geometry for segment projections" OFF)

agent_library(openscad-agent-geometry geometry.cc)

if(OPENSCAD_AGENT_OCCT23)
  find_package(OCCT23Geometry CONFIG REQUIRED)
  target_link_libraries(openscad-agent-geometry PRIVATE OCCT23::geometry)
  target_compile_definitions(openscad-agent-geometry PRIVATE OPENSCAD_AGENT_OCCT23=1)
endif()
