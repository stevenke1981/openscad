# KiCad-compatible component library core. Also configurable on its own:
#   cmake -S agent/component -B build/component -G Ninja && ctest --test-dir build/component
cmake_minimum_required(VERSION 3.22)
project(OpenSCADComponent LANGUAGES CXX)
if(PROJECT_IS_TOP_LEVEL)
  include(CTest)
endif()
include("${CMAKE_CURRENT_SOURCE_DIR}/../base.cmake")

agent_library(openscad-agent-component component.cc check.cc sexpr.cc detail.cc symbol_read.cc symbol_write.cc
              footprint.cc)
add_library(OpenSCAD::Component ALIAS openscad-agent-component)

if(BUILD_TESTING)
  add_executable(agent-test-component "${CMAKE_CURRENT_SOURCE_DIR}/../tests/component.cc")
  target_link_libraries(agent-test-component PRIVATE OpenSCAD::Component)
  target_compile_options(agent-test-component PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
  add_test(NAME agent-component COMMAND agent-test-component)
endif()
