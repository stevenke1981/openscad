option(OPENSCAD_AGENT_OCCT23 "Use OCCT23Geometry for segment projections" OFF)

target_sources(openscad-agent-core PRIVATE "${CMAKE_CURRENT_LIST_DIR}/geometry.cc")

if(OPENSCAD_AGENT_OCCT23)
  find_package(OCCT23Geometry CONFIG REQUIRED)
  target_link_libraries(openscad-agent-core PRIVATE OCCT23::geometry)
  target_compile_definitions(openscad-agent-core PRIVATE OPENSCAD_AGENT_OCCT23=1)
endif()
