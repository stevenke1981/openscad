# Schematic, ERC, netlist and linear analysis without PCB, geometry, enclosure, Qt or any external
# process. Part of agent/, and configurable on its own:
#   cmake -S agent/electrical -B build/electrical -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake_minimum_required(VERSION 3.22)
project(OpenSCADElectrical LANGUAGES CXX)
if(PROJECT_IS_TOP_LEVEL)
  include(CTest)
endif()
set(AGENT_DIR "${CMAKE_CURRENT_SOURCE_DIR}/..")
include("${AGENT_DIR}/base.cmake")

if(NOT TARGET openscad-agent-component)
  add_subdirectory("${AGENT_DIR}/component" component)
endif()
# Mesh of a custom part, for library entries here and for the board bodies in agent/.
agent_library(openscad-agent-mesh "${AGENT_DIR}/footprints/mesh.cc")
agent_library(openscad-agent-vendor "${AGENT_DIR}/vendor/vendor.cc")
agent_library(openscad-agent-models "${AGENT_DIR}/models/models.cc")
target_link_libraries(openscad-agent-models PUBLIC openscad-agent-vendor)
agent_library(openscad-agent-schematic "${AGENT_DIR}/schematic/schematic.cc"
              "${AGENT_DIR}/schematic/custom.cc")
target_link_libraries(openscad-agent-schematic PUBLIC openscad-agent-models)
# SPICE deck text in and out. Running ngspice belongs to openscad-agent-spice.
agent_library(openscad-agent-netlist "${AGENT_DIR}/spice/import.cc" "${AGENT_DIR}/spice/netlist.cc"
              "${AGENT_DIR}/advanced/analysis.cc")
target_link_libraries(openscad-agent-netlist PUBLIC openscad-agent-models)
# Embed the offline viewer without a runtime assets directory or Node dependency.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  "${AGENT_DIR}/waveform/viewer.html" "${AGENT_DIR}/waveform/viewer.js")
file(READ "${AGENT_DIR}/waveform/viewer.html" VIEWER_HTML)
file(READ "${AGENT_DIR}/waveform/viewer.js" VIEWER_JS)
string(REPLACE "@VIEWER_JS@" "${VIEWER_JS}" VIEWER_HTML "${VIEWER_HTML}")
configure_file("${AGENT_DIR}/waveform/viewer.h.in" viewer_data.h @ONLY NEWLINE_STYLE LF)
agent_library(openscad-agent-waveform "${AGENT_DIR}/waveform/waveform.cc")
target_include_directories(openscad-agent-waveform PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
# SPICE .SUBCKT text to elements, for the models of custom parts and the subckt tool.
agent_library(openscad-agent-spiceexpr "${AGENT_DIR}/spiceexpr/spiceexpr.cc")
agent_library(openscad-agent-flatten "${AGENT_DIR}/subckt/flatten.cc")
target_link_libraries(openscad-agent-flatten PUBLIC openscad-agent-spiceexpr)

agent_library(openscad-agent-electrical electrical.cc project.cc library.cc model.cc devices.cc
              "${AGENT_DIR}/rules/erc.cc" "${AGENT_DIR}/eda/connectivity.cc" "${AGENT_DIR}/eda/mna.cc"
              "${AGENT_DIR}/eda/samples.cc")
add_library(OpenSCAD::Electrical ALIAS openscad-agent-electrical)
target_link_libraries(openscad-agent-electrical PUBLIC openscad-agent-netlist openscad-agent-schematic
                      openscad-agent-waveform openscad-agent-flatten openscad-agent-mesh OpenSCAD::Component)

# One JSON request on stdin, one JSON result on stdout.
add_executable(openscad-electrical main.cc)
target_link_libraries(openscad-electrical PRIVATE OpenSCAD::Electrical)
install(TARGETS openscad-electrical RUNTIME DESTINATION bin)

if(BUILD_TESTING)
  add_executable(agent-test-electrical "${AGENT_DIR}/tests/electrical.cc")
  target_link_libraries(agent-test-electrical PRIVATE OpenSCAD::Electrical)
  target_compile_options(agent-test-electrical PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
  target_compile_definitions(agent-test-electrical PRIVATE
    DIVIDER_EXAMPLE="${AGENT_DIR}/examples/eda-create.json")
  add_test(NAME agent-electrical COMMAND agent-test-electrical)

  find_program(NODE_TEST_EXECUTABLE NAMES node)
  find_program(NGSPICE_TEST_EXECUTABLE NAMES ngspice_con.exe ngspice)
  find_program(FORMA_TEST_EXECUTABLE NAMES forma-cli.exe forma-cli)
  # Three independent solvers on the P1 divider. Registered per available reference program.
  foreach(reference IN ITEMS ngspice forma)
    string(TOUPPER "${reference}" key)
    if(NODE_TEST_EXECUTABLE AND ${key}_TEST_EXECUTABLE)
      add_test(NAME agent-electrical-${reference} COMMAND "${NODE_TEST_EXECUTABLE}"
        "${AGENT_DIR}/tests/electrical-crosscheck.cjs" "$<TARGET_FILE:openscad-electrical>"
        "${AGENT_DIR}/examples/eda-create.json" ${reference} "${${key}_TEST_EXECUTABLE}")
    else()
      message(STATUS "Set ${key}_TEST_EXECUTABLE to run agent-electrical-${reference}")
    endif()
  endforeach()
  # Custom parts with subcircuit models against ngspice.
  if(NODE_TEST_EXECUTABLE AND NGSPICE_TEST_EXECUTABLE)
    add_test(NAME agent-electrical-model-ngspice COMMAND "${NODE_TEST_EXECUTABLE}"
      "${AGENT_DIR}/tests/simmodel-crosscheck.cjs" "$<TARGET_FILE:openscad-electrical>"
      "${NGSPICE_TEST_EXECUTABLE}")
  endif()
endif()
