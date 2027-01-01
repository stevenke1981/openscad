// Parts of the component editor in an EDA project: library, connectivity, ERC, analysis, schematic,
// pads with any outline, DRC, CAM files with readback, enclosure and the place action.
#include "agent.h"
#include "boardroute/boardroute.h"
#include "component/component.h"
#include "eda/land.h"
#include "eda/project.h"
#include "editor/editor.h"
#include "pads/pads.h"
#include "rules/rules.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace {
using scadagent::Json;
namespace eda = scadagent::eda;
namespace pads = scadagent::pads;

std::string failure(const std::function<void()>& action)
{
  try {
    action();
  } catch (const std::exception& error) {
    return error.what();
  }
  return {};
}

bool near(double a, double b)
{
  return std::abs(a - b) < 1e-9;
}

bool has(const Json& list, std::string_view type)
{
  return std::ranges::any_of(list, [&](const Json& item) { return item.at("type").get_ref<const std::string&>() == type; });
}

Json pad(const char *number, const char *type, const char *shape, double x, double y, double width,
         double height, double drill = 0, double rotation = 0)
{
  const bool through = drill > 0;
  return {{"number", number},
          {"type", type},
          {"shape", shape},
          {"x", x},
          {"y", y},
          {"rotation", rotation},
          {"width", width},
          {"height", height},
          {"drill", drill},
          {"drillHeight", 0},
          {"roundness", 0.25},
          {"layers", through ? Json::array({"*.Cu", "*.Mask"}) : Json::array({"F.Cu", "F.Mask"})},
          {"extra", Json::array()}};
}

Json pin(const char *number, const char *name, const char *type, double x, double y, double rotation)
{
  return {{"number", number},
          {"name", name},
          {"type", type},
          {"shape", "line"},
          {"x", x},
          {"y", y},
          {"rotation", rotation},
          {"length", 2.54},
          {"hidden", false},
          {"unit", 1},
          {"style", 1},
          {"nameSize", 1.27},
          {"numberSize", 1.27},
          {"extra", Json::array()}};
}

// Four pins, one pad of every supported shape and a locating hole. Footprint Y points down.
Json sensor()
{
  auto part =
    scadagent::component::execute({{"action", "template"}, {"kind", "blank"}, {"name", "Sensor<1>"}})
      .at("component");
  part["reference"] = "U";
  part["symbol"]["pins"] = Json::array(
    {pin("1", "VCC", "power_in", -7.62, 2.54, 0), pin("2", "OUT", "output", 7.62, 2.54, 180),
     pin("3", "GND", "power_in", -7.62, -2.54, 0), pin("4", "TEST", "passive", 7.62, -2.54, 180)});
  part["symbol"]["graphics"] = Json::array({{{"kind", "rectangle"},
                                             {"x1", -5.08},
                                             {"y1", 5.08},
                                             {"x2", 5.08},
                                             {"y2", -5.08},
                                             {"strokeWidth", 0.254},
                                             {"strokeType", "default"},
                                             {"fill", "background"},
                                             {"unit", 0},
                                             {"style", 0},
                                             {"extra", Json::array()}}});
  part["land"]["name"] = "Sensor_Land";
  part["land"]["graphics"] = Json::array();
  part["land"]["pads"] = Json::array(
    {pad("1", "smd", "rect", -2.54, 0, 1, 1.6), pad("2", "smd", "roundrect", 0, 0, 1, 1.6, 0, 30),
     pad("3", "thru_hole", "oval", 2.54, 0, 1.6, 2.4, 0.8), pad("4", "smd", "circle", 0, -3, 1, 1),
     pad("", "np_thru_hole", "circle", -2.54, -3, 1.2, 1.2, 1.2)});
  return part;
}

Json load(const char *name)
{
  std::ifstream input(scadagent::fs::path(__FILE__).parent_path().parent_path() / "examples" / name);
  return Json::parse(input);
}

Json create(const Json& design)
{
  return eda::execute({{"action", "create"}, {"id", "custom"}, {"design", design}});
}

Json placeRequest(const Json& project, int revision)
{
  return {
    {"action", "place"},
    {"project", project},
    {"expectedRevision", revision},
    {"component", sensor()},
    {"id", "sensor"},
    {"height", 3.5},
    {"part",
     {{"id", "s1"}, {"sheet", "main"}, {"name", "U1"}, {"noConnect", {"4"}}, {"excludeFromSim", true}}},
    {"connect", {{"1", "vin"}, {"2", "mid"}, {"3", "0"}}},
    {"placement", {{"id", "ps1"}, {"x", 20}, {"y", 24}}}};
}

Json trace(const char *id, const char *net, const Json& points)
{
  return {{"collection", "traces"},
          {"id", id},
          {"after", {{"id", id}, {"net", net}, {"width", 0.6}, {"points", points}}}};
}

// The P1 divider with the sensor supplied from vin, measuring mid.
Json routed(const Json& project, int revision)
{
  auto changes = eda::execute(placeRequest(project, revision)).at("changes");
  changes.push_back(trace("s_vin", "vin", {{12, 15}, {12, 24}, {17.46, 24}}));
  changes.push_back(trace("s_mid", "mid", {{20, 24}, {20, 20}, {22, 18}, {22, 15}}));
  changes.push_back(trace("s_gnd", "0", {{22.54, 24}, {22.54, 29}}));
  return changes;
}

void checkPads()
{
  const Json rect{{"x", 0},
                  {"y", 0},
                  {"diameter", std::hypot(2, 1)},
                  {"outline", {{"width", 2}, {"height", 1}, {"corner", 0}, {"rotation", 0}}}};
  const auto core = pads::core(pads::outline(rect));
  const auto gap = [&](double x, double y) {
    return pads::coreDistance(core.edges, core.filled, {{{x, y}, {x, y}}}, false) - core.radius;
  };
  assert(near(gap(2, 0), 1) && near(gap(0, 2), 1.5) && near(gap(4, 4.5), 5) && near(gap(0.3, 0.1), 0));
  // A quarter turn swaps the sides, a half turn changes nothing.
  auto turned = rect;
  turned["outline"]["rotation"] = 270;
  const auto upright = pads::outline(turned);
  assert(near(upright.width, 1) && near(upright.height, 2) && upright.rotation == 0);
  turned["outline"]["rotation"] = 30;
  const auto reach = pads::outline(turned).extent();
  assert(near(reach[0], std::cos(std::acos(-1) / 6) + 0.25));
  // The router capsule encloses every corner.
  for (const double corner : {0.0, 0.2, 0.5}) {
    turned["outline"]["corner"] = corner;
    turned["diameter"] = std::hypot(2 - 2 * corner, 1 - 2 * corner) + 2 * corner;
    const auto shape = pads::outline(turned);
    const auto capsule = pads::capsules(turned).front();
    const auto exact = pads::core(shape);
    for (const auto& edge : exact.edges)
      assert(scadagent::segmentDistance(edge.first, edge.first, capsule.a, capsule.b) + exact.radius <=
             capsule.radius + 1e-9);
  }
  assert(pads::apertureText(10, pads::aperture(pads::outline(rect))) == "%ADD10R,2.000000X1.000000*%\n");
  assert(pads::apertureText(11, pads::roundAperture(1.8)) == "%ADD11C,1.800000*%\n");
  auto lie = rect;
  lie["diameter"] = 1;
  assert(!failure([&] { pads::outline(lie); }).empty());
}

void checkLand()
{
  const Json entry{{"id", "sensor"}, {"component", sensor()}};
  const auto land = eda::land(entry);
  assert(land.at("pads").size() == 4 && land.at("holes").size() == 1 && !land.contains("height"));
  // Footprint Y down becomes board Y up, angles keep their sense.
  assert(land.at("pads")[3].at("y") == 3 && land.at("holes")[0].at("y") == 3);
  assert(near(land.at("pads")[1].at("outline").at("rotation").get<double>(), 30));
  assert(!land.at("pads")[3].contains("outline"));
  const auto changed = [&](const Json& change) {
    auto other = entry;
    other["component"]["land"]["pads"][0].update(change);
    return eda::land(other).at("pads")[0];
  };
  // Custom and trapezoid pads, slots, offsets and rings convert too, see tests/land.cc.
  assert(!changed({{"shape", "trapezoid"}}).at("outline").contains("shapes"));
  assert(changed({{"type", "thru_hole"}, {"drill", 0.5}, {"drillHeight", 0.9}}).contains("oblong"));
  assert(changed({{"type", "thru_hole"}, {"drill", 0.5}, {"extra", {"(drill (offset 0.1 0))"}}})
           .at("outline")
           .contains("shapes"));
  assert(changed({{"type", "np_thru_hole"}, {"drill", 0.5}}).at("ring") == true);
  assert(failure([&] { changed({{"shape", "star"}}); }).contains("not supported"));
  // The courtyard is the reserved area. This arc bulges to x = 5.
  auto area = entry;
  const Json style{{"strokeWidth", 0.05},
                   {"strokeType", "solid"},
                   {"fill", false},
                   {"layer", "F.CrtYd"},
                   {"extra", Json::array()}};
  auto arc = style;
  arc.update(Json{{"kind", "arc"}, {"x1", 3}, {"y1", -4}, {"xm", 4}, {"ym", -3}, {"x2", 3}, {"y2", 4}});
  auto line = style;
  line.update(Json{{"kind", "line"}, {"x1", -5}, {"y1", -4}, {"x2", -5}, {"y2", 4}});
  area["component"]["land"]["graphics"] = Json::array({arc, line});
  const auto body = eda::land(area).at("body");
  assert(near(body.at("width").get<double>(), 10) && near(body.at("height").get<double>(), 8));
}

void checkCircuit(const Json& base)
{
  const auto preview = eda::execute(placeRequest(base, 0));
  assert(preview.at("project") == base && preview.at("valid") == false);  // pads are not routed yet
  const auto& report = preview.at("report");
  assert(report.at("violations").empty() && report.at("erc").at("valid") == true);
  assert(has(report.at("drc").at("violations"), "disconnected_net"));
  const auto& part = report.at("custom").at(0);
  assert(part.at("name") == "U1" && part.at("pins").size() == 4);
  assert(part.at("pins")[1].at("net") == "mid" && part.at("pins")[3].at("noConnect") == true);

  const auto& placed = preview.at("design");
  const auto inspect = [&](const std::function<void(Json&)>& change) {
    auto design = placed;
    design.erase("board");
    design.erase("netClasses");
    change(design);
    return eda::inspect(design);
  };
  assert(inspect([](Json&) {}).at("valid") == true);
  const auto open = inspect([](Json& d) { d["parts"].back().erase("noConnect"); });
  assert(has(open.at("violations"), "unconnected_pin") && open.at("valid") == false);
  const auto wired = inspect([](Json& d) { d["parts"].back()["noConnect"] = {"2", "4"}; });
  assert(has(wired.at("violations"), "no_connect_wired"));
  const auto second = [](Json& d) {
    auto other = d.at("parts").back();
    other["id"] = "s2";
    other["name"] = "U2";
    other["noConnect"] = {"1", "3", "4"};
    d["parts"].push_back(other);
    d["wires"].push_back({{"id", "x"}, {"sheet", "main"}, {"from", "pin:s1.2"}, {"to", "pin:s2.2"}});
  };
  assert(has(inspect(second).at("violations"), "output_conflict"));
  // R9 reaches ground only through the custom part.
  Json circuit{{"components",
                {{{"name", "V1"}, {"type", "V"}, {"a", "vin"}, {"b", "0"}, {"value", 5}},
                 {{"name", "R1"}, {"type", "R"}, {"a", "vin"}, {"b", "0"}, {"value", 1000}},
                 {{"name", "R9"}, {"type", "R"}, {"a", "a"}, {"b", "b"}, {"value", 1000}}}}};
  assert(has(scadagent::erc(circuit).at("violations"), "floating_net"));
  circuit["custom"] = Json::array({{{"name", "U9"},
                                    {"pins",
                                     {{{"net", "a"}, {"noConnect", false}},
                                      {{"net", "b"}, {"noConnect", false}},
                                      {{"net", "0"}, {"noConnect", false}}}}}});
  assert(scadagent::erc(circuit).at("valid") == true);
  // A board of connectors has no model and needs no ground.
  const auto only = inspect([](Json& d) {
    d["parts"] = Json::array({d.at("parts").back()});
    d["parts"][0]["noConnect"] = {"1", "2", "3", "4"};
    d["wires"] = Json::array();
    d["junctions"] = Json::array();
  });
  assert(only.at("valid") == true);

  const auto expectError = [&](const std::function<void(Json&)>& change, const char *text) {
    const auto message = failure([&] { inspect(change); });
    assert(message.contains(text));
  };
  expectError([](Json& d) { d["library"] = Json::array(); }, "Unknown library component");
  expectError([](Json& d) { d["parts"].back().erase("component"); }, "needs component");
  expectError([](Json& d) { d["parts"].back()["noConnect"] = {"9"}; }, "unknown");
  expectError([](Json& d) { d["parts"].back()["type"] = "R"; }, "exactly the pins 1 and 2");
  expectError([](Json& d) { d["library"][0]["height"] = -1; }, "height");
  expectError([](Json& d) { d["library"][0]["component"]["land"]["pads"][0]["width"] = 0; },
              "land.pads[0]");
}

void checkAnalysis(const Json& project)
{
  // Interactive views: wire ends in layout units with Y down.
  const auto layout = eda::editor({{"action", "view"}, {"project", project}}).at("layout");
  const auto& drawn = layout.at("symbols").at("sensor");
  assert(drawn.at("pins").size() == 4 && drawn.at("strokes").size() == 1);
  assert(near(drawn.at("pins")[0].at("x").get<double>(), -30.48) &&
         near(drawn.at("pins")[0].at("y").get<double>(), -10.16));
  assert(near(drawn.at("pins")[1].at("bodyX").get<double>(), 20.32));
  const auto run = [&](const char *action) {
    return eda::execute({{"action", action}, {"project", project}});
  };
  const auto solved = run("solve");
  assert(solved.at("excluded") == Json::array({"U1"}));
  assert(near(solved.at("samples").at(0).at("voltages").at("mid").get<double>(), 2.5));
  assert(run("netlist").at("excluded").size() == 1 && run("csv").at("excluded").size() == 1);
  const auto drawing = run("schematic");
  const auto svg = drawing.at("svg").get<std::string>();
  assert(svg.contains(">VCC</text>") && svg.contains(">Sensor&lt;1&gt;</text>") &&
         svg.contains(">U1</text>"));
  assert(drawing.at("nets").at("mid").size() == 3 && !drawing.at("custom").at(0).contains("symbol"));
  // Without the flag the missing model stops the analysis.
  auto design = eda::execute({{"action", "inspect"}, {"project", project}}).at("design");
  design["parts"].back().erase("excludeFromSim");
  const auto strict = create(design).at("project");
  for (const auto *action : {"solve", "netlist", "csv", "waveform"})
    assert(failure([&] { eda::execute({{"action", action}, {"project", strict}}); }).contains("U1"));
}

void checkBoard(const Json& state)
{
  const auto& project = state.at("project");
  const auto board = eda::execute({{"action", "pcb"}, {"project", project}});
  const auto& list = board.at("expanded").at("pads");
  const auto at = [&](const char *name) {
    return *std::ranges::find_if(list, [&](const Json& item) { return item.at("name") == name; });
  };
  assert(at("U1.1").at("net") == "vin" && near(at("U1.1").at("x").get<double>(), 17.46));
  assert(at("U1.3").at("drill") == 0.8 && at("U1.4").at("y") == 27);
  const auto scad = board.at("scad").get<std::string>();
  assert(scad.contains("square([1.000000,1.600000],center=true)") && scad.contains("rotate(30.000000)"));

  const auto made = eda::execute({{"action", "manufacture"}, {"project", project}});
  assert(made.at("valid") == true);
  const auto& files = made.at("artifacts");
  const auto copper = files.at("copperLayers").at(0).get<std::string>();
  assert(copper.contains("R,1.000000X1.600000*") && copper.contains("O,1.600000X2.400000*"));
  assert(copper.contains("%AMPAD") && copper.contains(",30.000000*"));
  assert(files.at("drillUnplated").get<std::string>().contains("X17.4600Y27.0000"));
  assert(!files.at("drill").get<std::string>().contains("X17.4600"));
  assert(files.at("bom").get<std::string>().contains("\"U1\",\"Sensor_Land\",\"Sensor<1>\""));

  // Readback notices every wrong size, angle and hole.
  const auto damaged = [&](const char *file, const std::string& from, const std::string& to) {
    auto changed = files;
    auto& text =
      (std::string_view(file) == "copper" ? changed.at("copperLayers").at(0) : changed.at(file))
        .get_ref<std::string&>();
    const auto where = text.find(from);
    assert(where != std::string::npos);
    text.replace(where, from.size(), to);
    return eda::execute({{"action", "verify"}, {"project", project}, {"artifacts", changed}})
             .at("valid") == false;
  };
  assert(damaged("copper", "R,1.000000X1.600000*", "R,1.600000X1.000000*"));
  assert(damaged("copper", "O,1.600000X2.400000*", "R,1.600000X2.400000*"));
  assert(damaged("copper", ",30.000000*21", ",31.000000*21"));
  assert(damaged("drillUnplated", "C1.2000", "C1.3000"));
  auto missing = files;
  missing.erase("drillUnplated");
  assert(
    eda::execute({{"action", "verify"}, {"project", project}, {"artifacts", missing}}).at("valid") ==
    false);

  // The gap to the rectangular pad is exact. Its enclosing circle would end at 24.94 mm.
  const auto probe = [&](double y) {
    const Json request{{"action", "preview"},
                       {"project", project},
                       {"expectedRevision", state.at("revision")},
                       {"changes", Json::array({trace("s_gnd", "0", {{22.54, 24}, {22.54, 29}}),
                                                trace("probe", "0", {{16.5, y}, {18.4, y}})})}};
    auto edit = request;
    edit["changes"].erase(0);
    return eda::execute(edit).at("report").at("drc").at("violations");
  };
  const auto clear = [&](const Json& found) {
    return std::ranges::none_of(found, [](const Json& item) { return item.at("type") == "clearance"; });
  };
  assert(clear(probe(25.51)) && !clear(probe(25.49)));
  assert(has(probe(26), "drill_clearance"));

  const auto inside =
    eda::execute({{"action", "case"}, {"project", project}, {"housing", Json::object()}});
  assert(inside.at("constraint_preview").at("max_component_body_z") == 4.82);
  auto design = state.at("design");
  design["library"][0]["height"] = 9;
  const auto tall = eda::execute(
    {{"action", "case"}, {"project", create(design).at("project")}, {"housing", Json::object()}});
  assert(tall.at("constraint_preview").at("max_component_body_z") == 9);
  design["library"][0].erase("height");
  const auto flat = create(design).at("project");
  assert(failure([&] {
           eda::execute({{"action", "case"}, {"project", flat}, {"housing", Json::object()}});
         }).contains("height"));
}

// Four layers with a ground plane: antipads follow the pad outline and the locating hole.
void checkPlane(const Json& state)
{
  auto design = state.at("design");
  auto& board = design.at("board");
  board["layers"] = 4;
  board["planes"] = Json::array({{{"id", "gnd"}, {"net", "0"}, {"layer", 2}, {"clearance", 0.5}},
                                 {{"id", "pwr"}, {"net", "vin"}, {"layer", 3}, {"clearance", 0.5}}});
  const auto stack = create(design);
  assert(stack.at("valid") == true);
  const auto made = eda::execute({{"action", "manufacture"}, {"project", stack.at("project")}});
  assert(made.at("valid") == true);
  const auto ground = made.at("artifacts").at("copperLayers").at(1).get<std::string>();
  const auto power = made.at("artifacts").at("copperLayers").at(2).get<std::string>();
  assert(ground.contains("C,2.200000*") && power.contains("O,2.600000X3.400000*"));
}

void checkPlacement(const Json& base)
{
  // Rotated by 90 degrees about the placement origin.
  auto request = placeRequest(base, 0);
  request["placement"]["rotation"] = 90;
  const auto list =
    scadagent::pcb(eda::execute(request).at("report").at("assembly")).at("expanded").at("pads");
  const auto first = std::ranges::find_if(list, [](const Json& p) { return p.at("name") == "U1.1"; });
  assert(near(first->at("x").get<double>(), 20) && near(first->at("y").get<double>(), 21.46));
  assert(near(first->at("outline").at("width").get<double>(), 1.6) &&
         first->at("outline").at("rotation") == 0);
  // A pin with a net needs a pad.
  request = placeRequest(base, 0);
  request["component"]["land"]["pads"].erase(1);
  assert(has(eda::execute(request).at("report").at("drc").at("violations"), "pin_without_pad"));
  // Bottom pads need a second layer.
  request = placeRequest(base, 0);
  request["component"]["land"]["pads"][0]["layers"] = {"B.Cu"};
  assert(failure([&] { eda::execute(request); }).contains("bottom"));
  request = placeRequest(base, 0);
  request["connect"]["9"] = "vin";
  assert(failure([&] { eda::execute(request); }).contains("no pin 9"));
  // A new name becomes a named junction.
  request = placeRequest(base, 0);
  request["part"].erase("noConnect");
  request["connect"]["4"] = "TEST";
  const auto named = eda::execute(request);
  assert(named.at("report").at("custom").at(0).at("pins")[3].at("net") == "TEST");
  request["connect"]["4"] = "GND";
  assert(!failure([&] { eda::execute(request); }).empty());
}

// A resistor keeps its model and takes symbol and footprint from the editor.
void checkModelled(const Json& divider)
{
  auto design = divider;
  auto part =
    scadagent::component::execute({{"action", "template"}, {"kind", "resistor"}}).at("component");
  design["library"] = Json::array({{{"id", "r0805"}, {"component", part}, {"height", 0.6}}});
  design["parts"][2]["component"] = "r0805";
  auto& placement = design["board"]["placements"][2];
  placement.erase("footprint");
  const auto preview = create(design);
  assert(preview.at("report").at("components").size() == 3 && !preview.at("report").contains("custom"));
  design["board"]["traces"][1]["points"] = {{22, 15}, {31.0875, 15}};
  design["board"]["traces"][2]["points"] = {{32.9125, 15}, {37, 15}, {37, 29}, {6.27, 29}, {6.27, 15}};
  const auto state = create(design);
  assert(state.at("valid") == true);
  assert(eda::execute({{"action", "manufacture"}, {"project", state.at("project")}}).at("valid") ==
         true);
  const auto solved = eda::execute({{"action", "solve"}, {"project", state.at("project")}});
  assert(near(solved.at("samples").at(0).at("voltages").at("mid").get<double>(), 2.5));
  assert(!solved.contains("excluded"));
  placement["footprint"] = "AXIAL_10";
  assert(failure([&] { create(design); }).contains("takes the footprint"));
}

void checkRouting(const Json& base)
{
  // The router treats the pads as obstacles and ends with a clean exact DRC.
  auto request = placeRequest(base, 0);
  auto design = eda::execute(request).at("design");
  design["board"]["layers"] = 2;
  const auto project = create(design).at("project");
  // place can route the new part in the same step. The result applies as it is.
  request["route"] = {{"grid", 0.5}, {"width", 0.4}};
  const auto routed = eda::placeComponent(request);
  assert(routed.at("valid") == true && routed.at("changes").size() > 6);
  for (const auto& change : routed.at("changes"))
    if (change.at("collection") == "traces") assert(change.at("after").value("layer", 1) == 1);
  assert(eda::execute({{"action", "apply"},
                       {"project", base},
                       {"expectedRevision", 0},
                       {"changes", routed.at("changes")}})
           .at("valid") == true);
  request["route"]["nets"] = {"mid"};
  assert(failure([&] { eda::placeComponent(request); }).contains("nets"));
  scadagent::Session session(scadagent::fs::current_path(), {});
  const auto result = session.call("boardroute", {{"action", "preview"},
                                                  {"project", project},
                                                  {"expectedRevision", 0},
                                                  {"grid", 0.5},
                                                  {"width", 0.4}});
  assert(result.at("valid") == true);
  const auto refused = [&](const char *tool, const Json& args) {
    return failure([&] { session.call(tool, args); });
  };
  // The direct way between these two pads leads through the locating hole.
  auto across = placeRequest(base, 0);
  across["component"]["symbol"]["pins"] = Json::array({pin("1", "A", "passive", -7.62, 0, 0)});
  across["component"]["land"]["pads"] =
    Json::array({pad("1", "smd", "rect", -3, 0, 1, 1), pad("1", "smd", "rect", 3, 0, 1, 1),
                 pad("", "np_thru_hole", "circle", 0, 0, 1.2, 1.2, 1.2)});
  across["part"].erase("noConnect");
  across["connect"] = {{"1", "mid"}};
  across["route"] = {{"grid", 0.5}, {"width", 0.4}};
  assert(eda::placeComponent(across).at("valid") == true);
  // dfm takes the pads of the custom footprint: six resistor and source holes, one pin and the locating
  // hole.
  assert(session.call("dfm", {{"project", project}}).at("holeCount") == 8);
}

void checkSession(const Json& base)
{
  using scadagent::fs::path;
  const path root =
    scadagent::fs::temp_directory_path() /
    ("agent-custom-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(scadagent::fs::create_directory(root));
  scadagent::Session session(root, {});
  std::ofstream(root / "sensor.json") << sensor().dump();
  std::ofstream(root / "base.json") << base.dump();
  auto request = placeRequest(base, 0);
  request.erase("component");
  request.erase("project");
  request["componentPath"] = "sensor.json";
  request["path"] = "base.json";
  const auto preview = session.call("eda", request);
  assert(preview.at("changes").size() == 6);
  request["output"] = "no.json";
  assert(!failure([&] { session.call("eda", request); }).empty());
  session.call("eda", {{"action", "apply"},
                       {"path", "base.json"},
                       {"expectedRevision", 0},
                       {"changes", routed(base, 0)},
                       {"output", "done.json"}});
  // The live workspace proposes the placement and publishes it with apply.
  session.call("live", {{"action", "init"}, {"project", base}});
  auto live = placeRequest(base, 0);
  live.erase("project");
  live["route"] = {{"grid", 0.5}, {"width", 0.4}};
  const auto proposed = session.call("live", live);
  assert(session.call("live", {{"action", "read"}}).at("revision") == 0);
  const auto applied = session.call(
    "live", {{"action", "apply"}, {"expectedRevision", 0}, {"changes", proposed.at("changes")}});
  assert(applied.at("revision") == 1 && applied.at("valid") == true);
  const auto files =
    session.call("eda", {{"action", "manufacture"}, {"path", "done.json"}, {"output", "board"}})
      .at("files");
  assert(std::ranges::find(files, "board-NPTH.drl") != files.end());
  assert(scadagent::fs::exists(root / "board-NPTH.drl"));
  scadagent::fs::remove_all(root);
}
}  // namespace

int main()
{
  checkPads();
  checkLand();
  const auto divider = load("eda-create.json").at("design");
  const auto base = create(divider).at("project");
  checkCircuit(base);

  const auto state = eda::execute(
    {{"action", "apply"}, {"project", base}, {"expectedRevision", 0}, {"changes", routed(base, 0)}});
  assert(state.at("valid") == true && state.at("revision") == 1);
  checkAnalysis(state.at("project"));
  checkBoard(state);
  checkPlane(state);
  checkPlacement(base);
  checkModelled(divider);
  checkRouting(base);
  checkSession(base);

  // The journal covers the library. An entry in use cannot be removed.
  const auto undone =
    eda::execute({{"action", "undo"}, {"project", state.at("project")}, {"expectedRevision", 1}});
  assert(undone.at("design") == eda::execute({{"action", "inspect"}, {"project", base}}).at("design"));
  const Json removal{{"collection", "library"}, {"id", "sensor"}, {"after", nullptr}};
  assert(failure([&] {
           eda::execute({{"action", "apply"},
                         {"project", state.at("project")},
                         {"expectedRevision", 1},
                         {"changes", Json::array({removal})}});
         }).contains("Unknown library component"));
  // A second part uses the stored entry.
  auto again = placeRequest(state.at("project"), 1);
  again["part"] = {{"id", "s2"}, {"sheet", "main"}, {"name", "U2"}, {"excludeFromSim", true}};
  again["placement"] = {{"x", 40}, {"y", 8}};
  again["connect"] = Json::object();
  assert(eda::execute(again).at("changes").size() == 2);
  auto byId = again;
  for (const auto *key : {"component", "id", "height"}) byId.erase(key);
  byId["library"] = "sensor";
  assert(eda::execute(byId).at("changes") == eda::execute(again).at("changes"));
  again["component"]["value"] = "other";
  assert(failure([&] { eda::execute(again); }).contains("another component"));
  return 0;
}
