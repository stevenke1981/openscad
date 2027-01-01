# This adapter is optional. OpenCASCADE supplies the BRep booleans and STEP
# reader/writer used by mechanical.cc; the curve-only OCCT23Geometry package
# does not provide those operations.
target_sources(openscad-agent-mechanical PRIVATE mechanical/custom.cc mechanical/model.cc)
find_package(OpenCASCADE CONFIG QUIET COMPONENTS ModelingAlgorithms DataExchange)
if(OpenCASCADE_FOUND AND TARGET TKDESTEP AND TARGET TKPrim AND TARGET TKBO AND TARGET TKBool AND TARGET TKMesh)
  target_compile_definitions(openscad-agent-mechanical PRIVATE SCADAGENT_OCCT_AVAILABLE=1 _USE_MATH_DEFINES=1)
  target_include_directories(openscad-agent-mechanical SYSTEM PRIVATE "${OpenCASCADE_INCLUDE_DIR}")
  target_link_libraries(openscad-agent-mechanical PRIVATE TKDESTEP TKPrim TKBO TKBool TKMesh)
endif()
