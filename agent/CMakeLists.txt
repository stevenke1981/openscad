cmake_minimum_required(VERSION 3.22)
project(OpenSCADAgent VERSION 1.15.0 LANGUAGES CXX)

if(PROJECT_IS_TOP_LEVEL)
  include(CTest)
  set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
endif()
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)

option(OPENSCAD_AGENT_QT "Build the Qt 6 EDA Studio panel, plugin and launcher" OFF)
if(OPENSCAD_AGENT_QT AND NOT WIN32)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
endif()
include(base.cmake)

agent_library(openscad-agent-drawing drawing/drawing.cc drawing/mesh.cc drawing/project.cc drawing/glb.cc)
agent_library(openscad-agent-process process.cc)
add_subdirectory(component)
add_subdirectory(electrical)
include(geometry.cmake)
agent_library(openscad-agent-pads pads/pads.cc)
target_link_libraries(openscad-agent-pads PUBLIC openscad-agent-geometry)
agent_library(openscad-agent-rules rules/drc.cc)
target_link_libraries(openscad-agent-rules PUBLIC OpenSCAD::Electrical openscad-agent-pads)
agent_library(openscad-agent-multilayer multilayer/multilayer.cc multilayer/factory.cc)
target_link_libraries(openscad-agent-multilayer PUBLIC openscad-agent-geometry openscad-agent-pads)
agent_library(openscad-agent-advanced advanced/solver.cc)
target_link_libraries(openscad-agent-advanced PUBLIC openscad-agent-netlist PRIVATE openscad-agent-process)
agent_library(openscad-agent-footprints footprints/footprints.cc footprints/body.cc)
target_link_libraries(openscad-agent-footprints PUBLIC openscad-agent-pads openscad-agent-mesh)
agent_library(openscad-agent-spice spice/engine.cc)
target_link_libraries(openscad-agent-spice PUBLIC openscad-agent-models openscad-agent-advanced PRIVATE openscad-agent-process)
# EDA model and in-memory operations. No session, Qt, renderer or GUI dependency. Schematic, ERC and
# analysis come from OpenSCAD::Electrical. This target adds the board, enclosure and manufacturing.
agent_library(openscad-agent-eda eda/board.cc eda/land.cc eda/convex.cc eda/place.cc eda/execute.cc
              eda/layout.cc eda/enclosure.cc eda/readback.cc pcb.cc fabricate.cc)
add_library(OpenSCAD::EDA ALIAS openscad-agent-eda)
target_link_libraries(openscad-agent-eda PUBLIC openscad-agent-spice openscad-agent-footprints
                      openscad-agent-multilayer openscad-agent-schematic openscad-agent-rules
                      openscad-agent-waveform)
foreach(module IN ITEMS catalog editor routing nonlinear mechanical transient layerchange shove autoroute boardroute diffpair device pairroute meander impedance reroute subckt field delay dense bsim maxwell compact pdk hdi escape zones fdtd fem boardem mos fanout planes globalroute x2 dfm foundry bga multigpu cam partition wholeboard filterboard powerboard)
  agent_library(openscad-agent-${module} ${module}/${module}.cc)
  target_link_libraries(openscad-agent-${module} PUBLIC OpenSCAD::EDA)
endforeach()
agent_library(openscad-agent-corners process/process.cc)
target_link_libraries(openscad-agent-corners PRIVATE OpenSCAD::EDA openscad-agent-pdk openscad-agent-bsim openscad-agent-spiceexpr)
target_link_libraries(openscad-agent-wholeboard PRIVATE openscad-agent-globalroute)
target_sources(openscad-agent-boardroute PRIVATE boardroute/place.cc)
target_sources(openscad-agent-powerboard PRIVATE powerboard/input.cc powerboard/protection.cc powerboard/slots.cc powerboard/audit.cc powerboard/library.cc powerboard/simulation.cc powerboard/fabrication.cc)
target_sources(openscad-agent-mechanical PRIVATE powerboard/enclosure.cc powerboard/assembly.cc)
target_link_libraries(openscad-agent-powerboard PRIVATE openscad-agent-wholeboard openscad-agent-catalog openscad-agent-mechanical openscad-agent-x2 openscad-agent-dfm)
target_link_libraries(openscad-agent-filterboard PRIVATE openscad-agent-x2 openscad-agent-dfm openscad-agent-cam)
target_sources(openscad-agent-mos PRIVATE bsimdc/bsimdc.cc bsimphysics/bsimphysics.cc)
target_sources(openscad-agent-corners PRIVATE pdkdeck/pdkdeck.cc)
target_link_libraries(openscad-agent-multigpu PRIVATE openscad-agent-fem openscad-agent-fdtd)
target_link_libraries(openscad-agent-x2 PRIVATE openscad-agent-cam)
target_sources(openscad-agent-fem PRIVATE sparsefem/sparsefem.cc gpufem/gpufem.cc)
target_sources(openscad-agent-fdtd PRIVATE gpufdtd/gpufdtd.cc absorber/absorber.cc cpml/cpml.cc)
target_link_libraries(openscad-agent-foundry PRIVATE openscad-agent-corners openscad-agent-mos openscad-agent-spiceexpr openscad-agent-pdk openscad-agent-bsim)
target_link_libraries(openscad-agent-x2 PRIVATE openscad-agent-planes openscad-agent-dfm)
target_link_libraries(openscad-agent-planes PRIVATE openscad-agent-zones)
target_link_libraries(openscad-agent-mechanical PRIVATE openscad-agent-planes)
target_link_libraries(openscad-agent-compact PRIVATE openscad-agent-mos)
target_link_libraries(openscad-agent-boardem PRIVATE openscad-agent-fdtd openscad-agent-fem)
target_link_libraries(openscad-agent-subckt PRIVATE openscad-agent-flatten)
target_link_libraries(openscad-agent-delay PUBLIC openscad-agent-meander)
target_link_libraries(openscad-agent-bsim PRIVATE openscad-agent-advanced)
target_link_libraries(openscad-agent-pdk PRIVATE openscad-agent-spiceexpr openscad-agent-bsim)
target_link_libraries(openscad-agent-hdi PRIVATE openscad-agent-boardroute)
target_link_libraries(openscad-agent-shove PUBLIC openscad-agent-routing)
target_link_libraries(openscad-agent-device PUBLIC openscad-agent-transient openscad-agent-vendor)
target_link_libraries(openscad-agent-pairroute PUBLIC openscad-agent-diffpair openscad-agent-impedance)
target_link_libraries(openscad-agent-reroute PUBLIC openscad-agent-boardroute)
target_link_libraries(openscad-agent-subckt PUBLIC openscad-agent-transient)
target_sources(openscad-agent-mechanical PRIVATE mechanical/detail.cc precision/precision.cc assembly/assembly.cc copper/copper.cc stackup/stackup.cc finish/finish.cc ecadfit/ecadfit.cc motion/motion.cc tolerance/tolerance.cc)
include(mechanical/backend.cmake)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
  studio/index.html studio/studio.css studio/parts.js studio/studio.js studio/place.js
  examples/eda-create.json examples/diffpair.json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/studio/index.html" STUDIO_HTML)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/studio/studio.css" STUDIO_CSS)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/studio/parts.js" STUDIO_PARTS_JS)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/studio/studio.js" STUDIO_JS)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/studio/place.js" STUDIO_PLACE_JS)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/examples/eda-create.json" STUDIO_EXAMPLE)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/examples/diffpair.json" PAIR_EXAMPLE)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS examples/board-assembly.json)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/examples/board-assembly.json" EXAMPLE_assembly)
foreach(tool IN ITEMS powerboard filterboard wholeboard partition cam bga multigpu motion gpufdtd sparsefem bsimdc foundry globalroute x2 dfm ecadfit fdtd fem boardem mos process fanout planes finish maxwell compact pdk hdi escape zones stackup field delay dense vias bsim copper pairroute meander impedance reroute subckt)
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS examples/${tool}.json)
  file(READ "${CMAKE_CURRENT_SOURCE_DIR}/examples/${tool}.json" EXAMPLE_${tool})
endforeach()
configure_file(studio/assets.h.in studio_assets.h @ONLY NEWLINE_STYLE LF)
agent_library(openscad-agent-studio studio/studio.cc live/live.cc live/scope.cc)
add_library(OpenSCAD::Studio ALIAS openscad-agent-studio)
target_include_directories(openscad-agent-studio PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(openscad-agent-studio PUBLIC openscad-agent-catalog openscad-agent-editor
  openscad-agent-routing openscad-agent-nonlinear openscad-agent-mechanical
  openscad-agent-transient openscad-agent-shove openscad-agent-layerchange openscad-agent-autoroute
  openscad-agent-boardroute openscad-agent-diffpair openscad-agent-device
  openscad-agent-pairroute openscad-agent-meander openscad-agent-impedance openscad-agent-reroute openscad-agent-subckt
  openscad-agent-delay openscad-agent-dense openscad-agent-field
  openscad-agent-fdtd openscad-agent-fem openscad-agent-boardem openscad-agent-mos
  openscad-agent-powerboard openscad-agent-wholeboard openscad-agent-filterboard openscad-agent-partition
  openscad-agent-bga openscad-agent-multigpu openscad-agent-cam
  openscad-agent-globalroute openscad-agent-x2 openscad-agent-dfm openscad-agent-foundry
  openscad-agent-corners openscad-agent-fanout openscad-agent-planes
  openscad-agent-maxwell openscad-agent-compact openscad-agent-pdk openscad-agent-hdi openscad-agent-escape openscad-agent-zones
  OpenSCAD::Component)
add_executable(openscad-eda-studio studio/server.cc)
target_link_libraries(openscad-eda-studio PRIVATE OpenSCAD::Studio)
if(WIN32)
  target_link_libraries(openscad-eda-studio PRIVATE ws2_32)
endif()
if(OPENSCAD_AGENT_QT)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets)
  add_subdirectory(rescue-c)
  agent_library(openscad-agent-panel qt/panel.cc qt/waves.cc qt/route_controls.cc qt/workbench.cc qt/engineering_plot.cc
                qt/component_model.cc qt/component_items.cc qt/component_fields.cc qt/component_canvas.cc qt/component_panels.cc qt/component_editor.cc qt/component_files.cc qt/component_place.cc)
  add_library(OpenSCAD::EDAPanel ALIAS openscad-agent-panel)
  target_link_libraries(openscad-agent-panel PUBLIC Qt6::Widgets OpenSCAD::Studio OpenSCAD::Component)
  add_library(openscad-eda-panel MODULE qt/plugin.cc)
  set_target_properties(openscad-eda-panel PROPERTIES AGENT_QT_RUNTIME ON AUTOMOC ON PREFIX "")
  target_link_libraries(openscad-eda-panel PRIVATE OpenSCAD::EDAPanel)
  install(TARGETS openscad-eda-panel LIBRARY DESTINATION bin RUNTIME DESTINATION bin)
  add_executable(openscad-eda-qt qt/main.cc)
  add_dependencies(openscad-eda-qt openscad-rescue)
  target_link_libraries(openscad-eda-qt PRIVATE OpenSCAD::EDAPanel)
  set_property(TARGET openscad-eda-qt PROPERTY AGENT_QT_RUNTIME ON)
  install(TARGETS openscad-eda-qt RUNTIME DESTINATION bin)
  if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(agent-test-qt-host tests/qt_host.cc qt/host.cc)
    set_target_properties(agent-test-qt-host PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
    target_link_libraries(agent-test-qt-host PRIVATE Qt6::Widgets Qt6::Test)
    add_dependencies(agent-test-qt-host openscad-eda-panel)
    foreach(view IN ITEMS route waves host workbench component)
      set(test_target agent-test-qt-${view})
      if(NOT view STREQUAL "host")
        add_executable(${test_target} tests/qt_${view}.cc)
        target_link_libraries(${test_target} PRIVATE OpenSCAD::EDAPanel Qt6::Test)
      endif()
      target_compile_options(${test_target} PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
      set_property(TARGET ${test_target} PROPERTY AGENT_QT_RUNTIME ON)
      add_test(NAME agent-qt-${view} COMMAND ${test_target})
      set_tests_properties(agent-qt-${view} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT 120)
    endforeach()
    add_executable(agent-test-qt tests/qt.cc)
    target_compile_options(agent-test-qt PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    target_link_libraries(agent-test-qt PRIVATE OpenSCAD::EDAPanel Qt6::Test)
    add_test(NAME agent-qt COMMAND agent-test-qt)
    add_executable(agent-test-qt-sync tests/qt_sync.cc)
    target_compile_options(agent-test-qt-sync PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    target_link_libraries(agent-test-qt-sync PRIVATE OpenSCAD::EDAPanel Qt6::Test)
    target_compile_definitions(agent-test-qt-sync PRIVATE DEVICE_EXAMPLE="${CMAKE_CURRENT_SOURCE_DIR}/examples/device.json")
    add_test(NAME agent-qt-sync COMMAND agent-test-qt-sync $<TARGET_FILE:openscad-agent>)
    set_property(TARGET agent-test-qt agent-test-qt-sync PROPERTY AGENT_QT_RUNTIME ON)
    set_tests_properties(agent-qt agent-qt-sync PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  endif()
endif()
agent_library(openscad-agent-core session.cc diagnostics.cc schema.cc mcp.cc simulate.cc render.cc batch/batch.cc batch/stream.cc)
if(OPENSCAD_AGENT_QT)
  target_compile_definitions(openscad-agent-core PRIVATE SCADAGENT_QT_BUILT=1)
endif()
target_link_libraries(openscad-agent-core PUBLIC OpenSCAD::Component OpenSCAD::Studio openscad-agent-eda openscad-agent-drawing PRIVATE openscad-agent-process openscad-agent-bsim)
if(OPENSCAD_AGENT_QT)
  target_link_libraries(openscad-agent-panel PRIVATE openscad-agent-core)
endif()

add_executable(openscad-agent main.cc)
if(MINGW)
  target_link_options(openscad-agent PRIVATE -municode)
endif()
target_link_libraries(openscad-agent PRIVATE openscad-agent-core)
install(TARGETS openscad-agent openscad-eda-studio RUNTIME DESTINATION bin)
install(FILES README.md P0.md P1.md EDA.md STUDIO.md LIVE.md NATIVE.md ENGINEERING.md FRONTIER.md ADVANCED.md PHYSICS.md FABRICATION.md VALIDATION.md FILTER.md POWERBOARD.md DESTINATION share/openscad-agent)
install(FILES vendor/SOURCES.md DESTINATION share/openscad-agent/vendor)
install(DIRECTORY skills examples
        DESTINATION share/openscad-agent)
install(FILES COMPONENT.md DESTINATION share/openscad-agent)

if(BUILD_TESTING)
  find_program(OPENSCAD_TEST_EXECUTABLE NAMES openscad.exe openscad)
  find_program(NGSPICE_TEST_EXECUTABLE NAMES ngspice_con.exe ngspice)
  find_program(NODE_TEST_EXECUTABLE NAMES node)
  if(NODE_TEST_EXECUTABLE)
    add_test(NAME agent-power-revb-project COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/build-power.cjs" "$<TARGET_FILE:openscad-agent>" --test
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/powerboard-b.json")
    add_test(NAME agent-power-project COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/build-power.cjs" "$<TARGET_FILE:openscad-agent>" --test)
    if(NGSPICE_TEST_EXECUTABLE)
      add_test(NAME agent-power-revb-spice COMMAND "${NODE_TEST_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/build-power.cjs" "$<TARGET_FILE:openscad-agent>" --test
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/powerboard-b.json" "${NGSPICE_TEST_EXECUTABLE}")
      add_test(NAME agent-power-spice COMMAND "${NODE_TEST_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/build-power.cjs" "$<TARGET_FILE:openscad-agent>" --test
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/powerboard.json" "${NGSPICE_TEST_EXECUTABLE}")
    endif()
    add_test(NAME agent-filter-project COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/build-filter.cjs" "$<TARGET_FILE:openscad-agent>" --test)
    if(NGSPICE_TEST_EXECUTABLE)
      add_test(NAME agent-filter-ac COMMAND "${NODE_TEST_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/build-filter.cjs" "$<TARGET_FILE:openscad-agent>" --test
        "${CMAKE_CURRENT_SOURCE_DIR}/examples/filterboard.json" "${NGSPICE_TEST_EXECUTABLE}")
    endif()
    add_test(NAME agent-production COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/production.cjs" "$<TARGET_FILE:openscad-agent>"
      "${CMAKE_CURRENT_BINARY_DIR}/production-check")
    add_test(NAME agent-physics COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/physics.cjs" "$<TARGET_FILE:openscad-agent>"
      "${CMAKE_CURRENT_BINARY_DIR}/physics-check")
    add_test(NAME agent-advanced COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/advanced.cjs" "$<TARGET_FILE:openscad-agent>"
      "${CMAKE_CURRENT_BINARY_DIR}/advanced-check")
    add_test(NAME agent-frontier COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/frontier.cjs" "$<TARGET_FILE:openscad-agent>"
      "${CMAKE_CURRENT_BINARY_DIR}/frontier-check")
  endif()
  if(NGSPICE_TEST_EXECUTABLE AND NODE_TEST_EXECUTABLE)
    add_test(NAME agent-subckt-reference COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/subckt-reference.cjs" "$<TARGET_FILE:openscad-agent>"
      "${NGSPICE_TEST_EXECUTABLE}" "${CMAKE_CURRENT_BINARY_DIR}/subckt-reference")
  endif()
  foreach(test IN ITEMS powerboard filterboard wholeboard partition cam bga multigpu motion gpufdtd sparsefem bsimdc foundry globalroute x2 dfm ecadfit fdtd fem boardem mos process fanout planes finish maxwell compact pdk hdi escape zones stackup stream field delay dense vias bsim copper batch pairroute meander impedance reroute subckt assembly scope boardroute diffpair device device_crosscheck precision live shove shove_integration autoroute layerchange transient transient_crosscheck studio editor catalog routing nonlinear nonlinear_crosscheck mechanical project connectivity layout enclosure mna samples readback crosscheck drawing erc drc schematic solver vendor analysis multilayer factory waveform p1 models footprints netlist import electronics geometry pcb simulate fabricate session mcp render)
    if(test MATCHES "^(bsim|solver|crosscheck|nonlinear_crosscheck|transient_crosscheck|device_crosscheck)$" AND NOT NGSPICE_TEST_EXECUTABLE)
      message(STATUS "Set NGSPICE_TEST_EXECUTABLE to run real sweep tests")
      continue()
    endif()
    if(test STREQUAL "render" AND NOT OPENSCAD_TEST_EXECUTABLE)
      message(STATUS "Set OPENSCAD_TEST_EXECUTABLE to run real renderer tests")
      continue()
    endif()
    add_executable(agent-test-${test} tests/${test}.cc)
    if(test MATCHES "^(connectivity|layout|enclosure|mna|samples|readback|crosscheck)$")
      target_link_libraries(agent-test-${test} PRIVATE OpenSCAD::EDA)
    elseif(test MATCHES "^(models|footprints|schematic|waveform|vendor|multilayer|geometry)$")
      target_link_libraries(agent-test-${test} PRIVATE openscad-agent-${test})
    elseif(test STREQUAL "erc" OR test STREQUAL "drc")
      target_link_libraries(agent-test-${test} PRIVATE openscad-agent-rules)
    elseif(test STREQUAL "factory")
      target_link_libraries(agent-test-${test} PRIVATE openscad-agent-multilayer)
    elseif(test MATCHES "^(analysis|solver|netlist|import)$")
      target_link_libraries(agent-test-${test} PRIVATE openscad-agent-spice)
    else()
      target_link_libraries(agent-test-${test} PRIVATE openscad-agent-core)
    endif()
    target_compile_options(agent-test-${test} PRIVATE $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    if(test MATCHES "^(electronics|bsimdc|mos|bsim|solver|p1|crosscheck|nonlinear_crosscheck|transient_crosscheck|device_crosscheck)$" AND NGSPICE_TEST_EXECUTABLE)
      add_test(NAME agent-${test} COMMAND agent-test-${test} "${NGSPICE_TEST_EXECUTABLE}")
    elseif(test STREQUAL "render")
      add_test(NAME agent-${test} COMMAND agent-test-${test} "${OPENSCAD_TEST_EXECUTABLE}")
    else()
      add_test(NAME agent-${test} COMMAND agent-test-${test})
    endif()
  endforeach()
  # Library parts and their footprints.
  foreach(test custom pads land boardshapes fabshapes sides bodies simmodel padmodules)
    add_executable(agent-test-${test} tests/${test}.cc)
    target_link_libraries(agent-test-${test} PRIVATE openscad-agent-core)
    target_compile_options(agent-test-${test} PRIVATE
      $<IF:$<CXX_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
    add_test(NAME agent-${test} COMMAND agent-test-${test})
  endforeach()
  # Firmware and host tool of the TSOP48 board against simulated flash chips.
  find_package(Python3 3.9 COMPONENTS Interpreter QUIET)
  if(Python3_Interpreter_FOUND)
    add_executable(agent-tsop48-sim examples/tsop48/test/sim.cpp)
    add_test(NAME agent-tsop48 COMMAND "${Python3_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/tsop48/test/test.py" "$<TARGET_FILE:agent-tsop48-sim>")
  endif()
  add_executable(agent-motor-test examples/motor/test/test.cpp)
  add_test(NAME agent-motor COMMAND agent-motor-test)
  if(NODE_TEST_EXECUTABLE)
    add_test(NAME agent-tsop48-pins COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/tsop48/test/pins.cjs" --check)
    add_test(NAME agent-motor-pins COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/examples/motor/test/pins.cjs" --check)
  endif()
  if(NODE_TEST_EXECUTABLE)
    add_test(NAME agent-component-files COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/component-files.cjs" "$<TARGET_FILE:openscad-agent>")
    find_program(KICAD_TEST_EXECUTABLE NAMES kicad-cli.exe kicad-cli)
    if(KICAD_TEST_EXECUTABLE)
      add_test(NAME agent-component-kicad COMMAND "${NODE_TEST_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/component-files.cjs" "$<TARGET_FILE:openscad-agent>"
        "${KICAD_TEST_EXECUTABLE}")
    else()
      message(STATUS "Set KICAD_TEST_EXECUTABLE to let KiCad read the exported component files")
    endif()
  endif()
  if(NODE_TEST_EXECUTABLE)
    add_test(NAME agent-studio-component COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/studio-component.cjs" "$<TARGET_FILE:openscad-eda-studio>"
      "${CMAKE_CURRENT_BINARY_DIR}/studio-component")
    add_test(NAME agent-studio-place COMMAND "${NODE_TEST_EXECUTABLE}"
      "${CMAKE_CURRENT_SOURCE_DIR}/tests/studio-place.cjs" "$<TARGET_FILE:openscad-eda-studio>"
      "${CMAKE_CURRENT_BINARY_DIR}/studio-place")
  endif()
  add_test(NAME agent-p0 COMMAND "${CMAKE_COMMAND}" "-DCLI=$<TARGET_FILE:openscad-agent>"
    "-DRENDERER=${OPENSCAD_TEST_EXECUTABLE}" "-DNGSPICE=${NGSPICE_TEST_EXECUTABLE}"
    -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/p0.cmake")
  add_test(NAME agent-cli COMMAND "${CMAKE_COMMAND}" "-DCLI=$<TARGET_FILE:openscad-agent>"
    "-DRENDERER=${OPENSCAD_TEST_EXECUTABLE}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli.cmake")
endif()
