// Parts on the bottom side, at any angle and past the board edge: the placement transform, courtyard
// and lead collisions, SCAD bodies, enclosure, PnP, the place action and routing.
#include "agent.h"
#include "assembly/assembly.h"
#include "boardroute/boardroute.h"
#include "component/component.h"
#include "copper/copper.h"
#include "eda/enclosure.h"
#include "eda/land.h"
#include "eda/layout.h"
#include "eda/project.h"
#include "footprints/footprints.h"
#include "pads/pads.h"
#include "stackup/stackup.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <numbers>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using scadagent::Json;
namespace eda = scadagent::eda;

std::string failure(const std::function<void()>& action)
{
  try {
    action();
  } catch (const std::exception& error) {
    return error.what();
  }
  return {};
}

bool near(double a, double b, double tolerance = 1e-9)
{
  return std::abs(a - b) <= tolerance;
}

bool has(const Json& list, std::string_view type)
{
  return std::ranges::any_of(
    list, [&](const Json& item) { return item.at("type").get_ref<const std::string&>() == type; });
}

const Json& named(const Json& list, const std::string& name)
{
  const auto found =
    std::ranges::find_if(list, [&](const Json& item) { return item.at("name") == name; });
  assert(found != list.end());
  return *found;
}

// One pad of every kind, a slot and a body that is not centred.
Json probe()
{
  return {
    {"name", "Probe"},
    {"body", {{"x", 1}, {"y", 0.5}, {"width", 4}, {"height", 2}}},
    {"height", 2},
    {"inBom", true},
    {"pads",
     {{{"number", "1"},
       {"x", -2},
       {"y", 1},
       {"diameter", std::hypot(2.0, 1.0)},
       {"outline", {{"width", 2}, {"height", 1}, {"corner", 0}, {"rotation", 30}}}},
      {{"number", "2"},
       {"x", 2},
       {"y", 1},
       {"diameter", 1.6},
       {"drill", 0.8},
       {"oblong", {{"length", 1.2}, {"rotation", 20}}}},
      {{"number", "3"},
       {"x", 0},
       {"y", -1},
       {"diameter", 2.2},
       {"outline", {{"shapes", {{{"points", {{0, 0}, {1, 0}, {0, 0.5}}}, {"radius", 0.1}}}}}}},
      {{"number", "4"}, {"x", 1}, {"y", -2}, {"diameter", 1}, {"bottom", true}}}},
    {"holes", {{{"x", 3}, {"y", 0}, {"diameter", 0.5}, {"oblong", {{"length", 1}, {"rotation", 45}}}}}}};
}

Json custom(const char *name, const Json& land, double x, double y, double angle, const char *side)
{
  Json nets = Json::array();
  for (std::size_t i = 0; i < land.at("pads").size(); ++i)
    nets.push_back(std::string(name) + "_" + std::to_string(i));
  return {{"name", name},      {"footprint", "Probe"}, {"x", x},       {"y", y},
          {"rotation", angle}, {"side", side},         {"nets", nets}, {"land", land}};
}

Json catalog(const char *name, const char *footprint, double x, double y, double angle, const char *side)
{
  Json nets = Json::array();
  const auto pins = scadagent::footprints({{"id", footprint}}).at("footprints").at(0).at("pins").size();
  for (std::size_t i = 0; i < pins; ++i) nets.push_back(std::string(name) + "_" + std::to_string(i));
  return {{"name", name},      {"footprint", footprint}, {"x", x},      {"y", y},
          {"rotation", angle}, {"side", side},           {"nets", nets}};
}

Json board(int layers, const Json& placements)
{
  Json result{{"width", 40}, {"height", 30}, {"clearance", 0.2}, {"placements", placements}};
  if (layers > 1) result["layers"] = layers;
  return result;
}

Json place(int layers, const Json& placement)
{
  return scadagent::place(board(layers, Json::array({placement})));
}

bool isAt(const Json& item, double x, double y, double tolerance = 1e-9)
{
  return near(item.at("x").get<double>(), x, tolerance) &&
         near(item.at("y").get<double>(), y, tolerance);
}

void checkTransform()
{
  // Bottom, not turned: only mirrored.
  const auto flat = place(2, custom("U1", probe(), 20, 15, 0, "bottom"));
  assert(flat.at("valid") == true);
  const auto& pads = flat.at("board").at("pads");
  assert(isAt(named(pads, "U1.1"), 22, 16) && named(pads, "U1.1").at("layer") == 2);
  assert(named(pads, "U1.1").at("outline").at("rotation") == 150);
  assert(isAt(named(pads, "U1.2"), 18, 16) && !named(pads, "U1.2").contains("layer"));
  assert(near(named(pads, "U1.2").at("oblong").at("rotation").get<double>(), 160));
  assert(named(pads, "U1.3").at("outline").at("shapes")[0].at("points").dump() ==
         "[[0.0,0.0],[-1.0,0.0],[0.0,0.5]]");
  // Copper on the far side of the footprint comes to the top.
  assert(isAt(named(pads, "U1.4"), 19, 13) && !named(pads, "U1.4").contains("layer"));
  const auto& drill = flat.at("board").at("drills").at(0);
  assert(isAt(drill, 17, 15) && near(drill.at("oblong").at("rotation").get<double>(), 135));

  // Bottom, quarter turns: exact values and no -0.
  const auto turned = place(2, custom("U1", probe(), 20, 15, 90, "bottom"));
  const auto& quarter = turned.at("board").at("pads");
  assert(named(quarter, "U1.1").at("x") == 19 && named(quarter, "U1.1").at("y") == 17);
  assert(named(quarter, "U1.1").at("outline").at("rotation") == 60);
  assert(isAt(named(quarter, "U1.2"), 19, 13) && isAt(named(quarter, "U1.3"), 21, 15));
  assert(named(quarter, "U1.3").at("outline").at("shapes")[0].at("points").dump() ==
         "[[0.0,0.0],[0.0,-1.0],[-0.5,0.0]]");
  assert(isAt(named(quarter, "U1.4"), 22, 14));
  assert(isAt(turned.at("board").at("drills").at(0), 20, 12));
  assert(near(turned.at("board").at("drills").at(0).at("oblong").at("rotation").get<double>(), 45));
  assert(turned.at("bom").at(0).at("rotation").dump() == "90");
  assert(turned.at("bom").at(0).at("side") == "bottom");

  // Any angle: positions on the 0.0001 mm grid, the diameter still matches the turned shapes.
  const auto any = place(2, custom("U1", probe(), 20, 15, 30, "bottom"));
  const auto& free = any.at("board").at("pads");
  const double c = std::cos(std::numbers::pi / 6), s = std::sin(std::numbers::pi / 6);
  assert(isAt(named(free, "U1.1"), 20 + 2 * c - s, 15 + 2 * s + c, 1e-4));
  assert(isAt(named(free, "U1.2"), 20 - 2 * c - s, 15 - 2 * s + c, 1e-4));
  for (const auto& pad : free)
    for (const auto *key : {"x", "y"}) {
      const double value = pad.at(key).get<double>() * 1e4;
      assert(near(value, std::round(value), 1e-6));
    }
  assert(named(free, "U1.1").at("outline").at("rotation") == 0);
  assert(near(named(free, "U1.2").at("oblong").at("rotation").get<double>(), 10));
  const auto& points = named(free, "U1.3").at("outline").at("shapes")[0].at("points");
  assert(near(points[1][0].get<double>(), -c, 1e-6) && near(points[1][1].get<double>(), -s, 1e-6));
  (void)scadagent::pads::outline(named(free, "U1.3"));  // diameter, convexity and position agree
  assert(near(any.at("board").at("drills").at(0).at("oblong").at("rotation").get<double>(), 165));
  assert(any.at("bom").at(0).at("rotation") == 30);

  // Rounding moves the farthest point of general copper, here by more than the diameter tolerance.
  const auto skew = place(2, custom("U1", probe(), 20, 15, 28, "bottom"));
  (void)scadagent::pads::outline(named(skew.at("board").at("pads"), "U1.3"));

  // Nor does rounding bend a straight edge that has corners along it into a concave one.
  auto straight = probe();
  straight["pads"][2]["diameter"] = 2 * std::hypot(3.0, 2.0);
  straight["pads"][2]["outline"]["shapes"] = {
    {{"points", {{0, 0}, {1.5, 0}, {3, 0}, {3, 1}, {3, 2}, {1.5, 2}, {0, 2}, {0, 1}}}, {"radius", 0}}};
  for (const double angle : {12.5, 28.0, 41.0}) {
    const auto placed = place(2, custom("U1", straight, 20, 15, angle, "bottom"));
    const auto& copper = named(placed.at("board").at("pads"), "U1.3");
    assert(copper.at("outline").at("shapes")[0].at("points").size() == 4);
    (void)scadagent::pads::outline(copper);
  }

  // On top any angle works too, and explicit defaults change nothing.
  const auto top = place(2, custom("U1", probe(), 20, 15, 33.5, "top"));
  assert(top.at("bom").at(0).at("rotation") == 33.5 && !top.at("bom").at(0).contains("side"));
  assert(top.at("bodies").get<std::string>().contains("rotate([0,0,33.5])"));
  auto plain = catalog("C1", "CHIP_0805", 20, 15, 90, "top");
  plain.erase("side");
  auto explicitly = plain;
  explicitly["side"] = "top";
  explicitly["overhang"] = false;
  assert(place(1, plain).dump() == place(1, explicitly).dump());

  // Catalog footprints.
  const auto chip = place(2, catalog("C1", "CHIP_0805", 10, 10, 0, "bottom"));
  assert(isAt(chip.at("board").at("pads")[0], 11, 10) &&
         chip.at("board").at("pads")[0].at("layer") == 2);
  const auto message = failure([] { place(1, catalog("C1", "CHIP_0805", 10, 10, 0, "bottom")); });
  assert(message.contains("C1") && message.contains("bottom") && message.contains("layers"));
  assert(failure([] { place(1, custom("U1", probe(), 20, 15, 0, "bottom")); }).contains("layers"));
  // Drilled parts need no second layer.
  const auto header = place(1, catalog("J1", "HEADER_2", 10, 10, 0, "bottom"));
  assert(header.at("valid") == true && isAt(header.at("board").at("pads")[0], 11.27, 10));
  assert(!header.at("board").at("pads")[0].contains("layer"));
  const auto dip = place(1, catalog("U2", "DIP_8", 20, 15, 90, "bottom"));
  assert(dip.at("board").at("pads")[0].at("x") == 20 + 3.81);
  assert(dip.at("board").at("pads")[0].at("y") == 15 + 3.81);

  for (const auto& [key, value] : std::map<std::string, Json>{
         {"rotation", -1}, {"rotation", 360}, {"side", "left"}, {"overhang", "yes"}}) {
    auto bad = catalog("J1", "HEADER_2", 10, 10, 0, "top");
    bad[key] = value;
    assert(failure([&] { place(1, bad); }).contains("J1"));
  }
}

// Copper rings around unplated holes.
void checkRings()
{
  const Json land{
    {"name", "Ring"},
    {"body", {{"x", 0}, {"y", 0}, {"width", 4}, {"height", 4}}},
    {"inBom", true},
    {"pads",
     {{{"number", "5"}, {"x", 0}, {"y", 0}, {"diameter", 3}, {"ring", true}},
      {{"number", "5"}, {"x", 0}, {"y", 0}, {"diameter", 3}, {"ring", true}, {"bottom", true}}}},
    {"holes", {{{"x", 0}, {"y", 0}, {"diameter", 2}, {"number", "5"}}}}};
  auto part = custom("H1", land, 10, 10, 0, "top");
  part["nets"] = {"gnd", "gnd"};
  const auto both = place(2, part).at("board");
  assert(both.at("pads").size() == 2 && both.at("pads")[1].at("layer") == 2);
  assert(both.at("drills")[0].at("net") == "gnd");
  const auto single = place(1, part).at("board");
  assert(single.at("pads").size() == 1 && !single.at("pads")[0].contains("layer"));
  part["side"] = "bottom";
  const auto under = place(2, part).at("board");
  assert(under.at("pads")[0].at("layer") == 2 && !under.at("pads")[1].contains("layer"));
  assert(place(1, part).at("board").at("pads").size() == 1);

  // A ring without a symbol pin: its two pads share one net. Other pads without a pin do not.
  const Json shape{
    {"pads",
     {{{"number", "1"}}, {{"number", "5"}}, {{"number", "5"}}, {{"number", "6"}}, {{"number", "6"}}}},
    {"holes", {{{"number", "5"}}}}};
  Json violations = Json::array();
  const auto nets = eda::landNets("H1", {{"1", "a"}}, shape, violations);
  assert((nets == std::vector<std::string>{"a", "NC_H1_2", "NC_H1_2", "NC_H1_4", "NC_H1_5"}));
  const auto wired = eda::landNets("H1", {{"1", "a"}, {"5", "b"}}, shape, violations);
  assert(wired[1] == "b" && wired[2] == "b" && violations.empty());
}

void checkCollisions()
{
  const auto check = [](const Json& first, const Json& second) {
    return scadagent::place(board(2, Json::array({first, second}))).at("violations");
  };
  const auto chip = [](double x, double y, const char *side) {
    return catalog("C1", "CHIP_0805", x, y, 0, side);
  };
  const auto second = [](double x, double y, const char *side) {
    return catalog("C2", "CHIP_0805", x, y, 0, side);
  };
  // Surface parts on opposite sides may lie back to back.
  assert(check(chip(10, 10, "top"), second(10, 10, "bottom")).empty());
  assert(has(check(chip(10, 10, "bottom"), second(10, 10, "bottom")), "body_collision"));

  // A through hole pad shows on the other side: radius 1 at x = 11.27 plus 0.2 clearance.
  const auto header = catalog("J1", "HEADER_2", 10, 10, 0, "top");
  const auto under = check(header, chip(13.46, 10, "bottom"));
  assert(under.size() == 1 && under[0].at("type") == "body_collision");
  assert(under[0].at("pad") == "J1.2" && under[0].at("a") == "J1" && under[0].at("b") == "C1");
  assert(check(header, chip(13.48, 10, "bottom")).empty());
  // The same seen from the other placement order, and with the drilled part below.
  assert(has(check(chip(13.46, 10, "bottom"), header), "body_collision"));
  assert(has(check(catalog("J1", "HEADER_2", 10, 10, 0, "bottom"), chip(13.46, 10, "top")),
             "body_collision"));

  // Unplated holes, and surface copper that a part has on the far side.
  const auto part = custom("U1", probe(), 20, 15, 0, "top");
  const auto hole = check(part, chip(24.6, 15, "bottom"));
  assert(hole.size() == 1 && hole[0].at("pad") == "U1.hole1");
  const auto copper = check(part, chip(21, 13, "bottom"));
  assert(copper.size() == 1 && copper[0].at("pad") == "U1.4");
  assert(check(part, chip(18, 16.9, "bottom")).empty());  // only a top pad there

  // Turned courtyards collide with their real outline, not with their bounds.
  const Json flat{{"name", "Flat"},
                  {"body", {{"x", 0}, {"y", 0}, {"width", 4}, {"height", 2}}},
                  {"inBom", true},
                  {"pads", {{{"number", "1"}, {"x", 0}, {"y", 0}, {"diameter", 0.5}}}},
                  {"holes", Json::array()}};
  const auto pair = [&](double apart) {
    const double step = apart / std::sqrt(2.0);
    return check(custom("A", flat, 15, 15, 45, "top"),
                 custom("B", flat, 15 - step, 15 + step, 45, "top"));
  };
  assert(pair(2.25).empty() && has(pair(2.15), "body_collision"));
}

void checkOverhang()
{
  auto part = catalog("C1", "CHIP_0805", 0.5, 10, 0, "top");
  const auto out = place(1, part);
  assert(out.at("violations").at(0).at("type") == "body_out_of_bounds");
  part["overhang"] = true;
  const auto allowed = place(1, part);
  assert(allowed.at("valid") == true && allowed.at("bom").at(0).at("overhang") == true);
  // Copper still has to stay inside.
  part["x"] = -0.5;
  const auto copper = scadagent::pcb(board(1, Json::array({part}))).at("violations");
  assert(has(copper, "out_of_bounds") && !has(copper, "body_out_of_bounds"));
  // Overhanging bodies still collide.
  auto other = catalog("C2", "CHIP_0805", 0.6, 10, 0, "top");
  other["overhang"] = true;
  assert(has(scadagent::place(board(1, Json::array({part, other}))).at("violations"), "body_collision"));
}

void checkBodies()
{
  const std::string flip = "rotate([0,0,90]) rotate([0,180,0]) translate([0,0,-1.600000])";
  const auto bodies = [](int layers, const Json& placement) {
    return place(layers, placement).at("bodies").get<std::string>();
  };
  const auto dip = bodies(1, catalog("U2", "DIP_8", 20, 15, 90, "bottom"));
  assert(dip.starts_with("translate([20.000000,15.000000,0]) " + flip + " {"));
  assert(!dip.contains("explode_layers"));
  // pcb() lifts all bodies to exploded layer 1, bottom bodies go back down to the last layer.
  assert(bodies(2, catalog("U2", "DIP_8", 20, 15, 90, "bottom"))
           .contains("translate([0,0,-1*explode_layers]) " + flip));
  assert(bodies(4, catalog("U2", "DIP_8", 20, 15, 90, "bottom"))
           .contains("translate([0,0,-3*explode_layers]) " + flip));
  assert(!bodies(2, catalog("U2", "DIP_8", 20, 15, 90, "top")).contains("rotate([0,180,0])"));
  const auto block = bodies(2, custom("U1", probe(), 20, 15, 90, "bottom"));
  assert(block.contains(flip) && block.contains("cube(["));
}

void checkEnclosure()
{
  const auto run = [](const Json& placements, const Json& housing, const Json& holes = {}) {
    Json pcb{{"width", 40}, {"height", 30}, {"placements", placements}};
    if (!holes.is_null()) pcb["holes"] = holes;
    return eda::enclosure({{"board", pcb}, {"housing", housing}});
  };
  const Json diode{{"name", "D1"}, {"footprint", "AXIAL_10"}, {"x", 20}, {"y", 15}, {"side", "bottom"}};
  // The standoff grows to hold the part below the board: 4.82 mm body and 1 mm clearance.
  const auto below = run(Json::array({diode}), Json::object());
  assert(below.at("valid") == true);
  const auto& preview = below.at("constraint_preview");
  assert(near(preview.at("max_bottom_component_body_z").get<double>(), 4.82));
  assert(preview.at("max_component_body_z") == 0);
  assert(near(below.at("board_offset").at("z").get<double>(), 2 + 5.82));
  assert(preview.at("placements")[0].at("side") == "bottom");
  assert(below.at("scad").get<std::string>().contains("max_bottom_body_z+case_clearance"));
  const auto low = run(Json::array({diode}), {{"standoff_height", 3}});
  assert(has(low.at("violations"), "component_standoff_clearance"));
  auto above = diode;
  above.erase("side");
  assert(near(run(Json::array({above}), Json::object()).at("board_offset").at("z").get<double>(), 5));

  // A turned part is checked against the posts with its real outline.
  const auto turned = [&](double apart) {
    const double step = apart / std::sqrt(2.0);
    const Json part{
      {"name", "J1"}, {"footprint", "HEADER_2"}, {"x", 10 + step}, {"y", 10 - step}, {"rotation", 45}};
    return run(Json::array({part}), Json::object(),
               Json::array({{{"x", 10}, {"y", 10}, {"diameter", 3.2}}}))
      .at("violations");
  };
  // Along the short side: half the depth is 1.27 mm and the post radius 3 mm.
  assert(!has(turned(4.4), "mounting_post_component_interference"));
  assert(has(turned(4.2), "mounting_post_component_interference"));

  // Custom lands mirror their body offset. Without pads, whose leads would widen the part.
  auto bare = probe();
  bare["pads"] = Json::array();
  const Json connector{{"name", "J2"}, {"footprint", "Probe"}, {"x", -0.5}, {"y", 15}, {"land", bare}};
  const auto outside = run(Json::array({connector}), Json::object()).at("violations");
  assert(has(outside, "component_outside_board"));
  auto mirrored = connector;
  mirrored["side"] = "bottom";
  mirrored["x"] = 20;
  assert(near(run(Json::array({mirrored}), Json::object())
                .at("constraint_preview")
                .at("placements")[0]
                .at("center")[0]
                .get<double>(),
              19));
  // Past the edge: allowed, and the wall gets an opening where the part reaches it.
  auto edge = connector;
  edge["overhang"] = true;
  const auto open = run(Json::array({edge}), Json::object());
  assert(open.at("valid") == true);
  const auto& openings = open.at("constraint_preview").at("openings");
  assert(openings.size() == 1 && openings[0].at("walls") == Json::array({"left"}));
  assert(open.at("scad").get<std::string>().contains("translate([-0.01,board_offset[1]+"));
  edge["x"] = 0.5;  // 0.5 mm past the edge ends inside the 1 mm gap to the wall
  const auto inside = run(Json::array({edge}), Json::object());
  assert(inside.at("valid") == true && !inside.at("constraint_preview").contains("openings"));
}

Json symbolPin(int number, const char *name, const char *type)
{
  const bool left = number <= 4;
  const double y = left ? 7.62 - 2.54 * number : -15.24 + 2.54 * (number - 2);
  return {{"number", std::to_string(number)},
          {"name", name},
          {"type", type},
          {"shape", "line"},
          {"x", left ? -10.16 : 10.16},
          {"y", y},
          {"rotation", left ? 0 : 180},
          {"length", 2.54},
          {"hidden", false},
          {"unit", 1},
          {"style", 1},
          {"nameSize", 1.27},
          {"numberSize", 1.27},
          {"extra", Json::array()}};
}

// An NE555 in SOIC-8. Footprint Y points down.
Json timer()
{
  auto part =
    scadagent::component::execute({{"action", "template"}, {"kind", "blank"}, {"name", "NE555"}})
      .at("component");
  part["reference"] = "U";
  part["symbol"]["pins"] = Json::array(
    {symbolPin(1, "GND", "power_in"), symbolPin(2, "TRIG", "input"), symbolPin(3, "OUT", "output"),
     symbolPin(4, "RESET", "input"), symbolPin(5, "CTRL", "passive"), symbolPin(6, "THR", "input"),
     symbolPin(7, "DIS", "passive"), symbolPin(8, "VCC", "power_in")});
  part["land"]["name"] = "SOIC-8_3.9x4.9mm";
  part["land"]["graphics"] = Json::array();
  part["land"]["pads"] = Json::array();
  for (int number = 1; number <= 8; ++number)
    part["land"]["pads"].push_back(
      {{"number", std::to_string(number)},
       {"type", "smd"},
       {"shape", "rect"},
       {"x", number <= 4 ? -2.475 : 2.475},
       {"y", number <= 4 ? -1.905 + 1.27 * (number - 1) : 1.905 - 1.27 * (number - 5)},
       {"rotation", 0},
       {"width", 1.95},
       {"height", 0.6},
       {"drill", 0},
       {"drillHeight", 0},
       {"roundness", 0.25},
       {"layers", {"F.Cu", "F.Mask"}},
       {"extra", Json::array()}});
  return part;
}

// The divider on two layers with chip resistors, a header at an odd angle and no traces yet.
Json divider()
{
  std::ifstream input(scadagent::fs::path(__FILE__).parent_path().parent_path() / "examples" /
                      "eda-create.json");
  auto design = Json::parse(input).at("design");
  design.erase("netClasses");
  auto& pcb = design["board"];
  pcb.erase("traces");
  pcb["layers"] = 2;
  pcb["clearance"] = 0.2;
  pcb["placements"][0]["rotation"] = 33.33333333;
  pcb["placements"][1]["footprint"] = "CHIP_0805";
  pcb["placements"][2]["footprint"] = "CHIP_0805";
  return design;
}

Json create(const Json& design)
{
  return eda::execute({{"action", "create"}, {"id", "sides"}, {"design", design}});
}

void checkJournal()
{
  auto design = divider();
  const auto refusal = [&](const char *key, const Json& value) {
    auto changed = design;
    changed["board"]["placements"][1][key] = value;
    return failure([&] { create(changed); });
  };
  assert(refusal("rotation", 360).contains("[0,360)"));
  assert(refusal("rotation", -0.5).contains("[0,360)"));
  assert(refusal("rotation", "90").contains("rotation"));
  assert(refusal("side", "left").contains("side"));
  assert(refusal("overhang", 1).contains("overhang"));

  const auto base = create(design);
  auto moved = design["board"]["placements"][1];
  moved["side"] = "bottom";
  moved["rotation"] = 12.5;
  moved["overhang"] = true;
  const auto preview =
    eda::execute({{"action", "preview"},
                  {"project", base.at("project")},
                  {"expectedRevision", 0},
                  {"changes", {{{"collection", "placements"}, {"id", "p1"}, {"after", moved}}}}});
  const auto& placed = named(preview.at("report").at("assembly").at("placements"), "R1");
  assert(placed.at("side") == "bottom" && placed.at("rotation") == 12.5 &&
         placed.at("overhang") == true);
}

void checkRouting()
{
  // Route the board without the timer first, then add it on the bottom at 30 degrees.
  const auto start = create(divider());
  const auto ready = eda::boardroute({{"action", "apply"},
                                      {"project", start.at("project")},
                                      {"expectedRevision", 0},
                                      {"grid", 0.5},
                                      {"width", 0.4},
                                      {"diameter", 0.8},
                                      {"drill", 0.4}});
  assert(ready.at("valid") == true);
  const auto& base = ready.at("project");
  Json request{
    {"action", "place"},
    {"project", base},
    {"expectedRevision", 1},
    {"component", timer()},
    {"id", "ne555"},
    {"height", 1.75},
    {"part",
     {{"id", "u1"},
      {"sheet", "main"},
      {"name", "U1"},
      {"noConnect", {"5", "7"}},
      {"excludeFromSim", true}}},
    {"connect", {{"1", "0"}, {"2", "trig"}, {"3", "mid"}, {"4", "vin"}, {"6", "trig"}, {"8", "vin"}}},
    {"placement", {{"id", "pu1"}, {"x", 24}, {"y", 25}, {"rotation", 30}, {"side", "bottom"}}},
    {"route", {{"grid", 0.25}, {"width", 0.25}, {"diameter", 0.6}, {"drill", 0.3}}}};
  const auto placed = eda::placeComponent(request);
  assert(placed.at("valid") == true);
  const auto applied = eda::execute({{"action", "apply"},
                                     {"project", base},
                                     {"expectedRevision", 1},
                                     {"changes", placed.at("changes")}});
  assert(applied.at("valid") == true && applied.at("revision") == 2);
  const auto& project = applied.at("project");
  const auto& part = named(applied.at("report").at("assembly").at("placements"), "U1");
  assert(part.at("side") == "bottom" && part.at("rotation") == 30);
  const auto count = [&](const char *collection, const auto& match) {
    return std::ranges::count_if(placed.at("changes"), [&](const Json& change) {
      return change.at("collection") == collection && match(change.at("after"));
    });
  };
  // Surface pads on the bottom are reached there, through vias from the top side resistors.
  assert(count("traces", [](const Json& trace) { return trace.at("layer") == 2; }) > 0);
  assert(count("vias", [](const Json&) { return true; }) > 0);

  const auto made = eda::execute({{"action", "manufacture"}, {"project", project}});
  assert(made.at("valid") == true);  // Gerber, Excellon and PnP read back at both odd angles
  const auto& files = made.at("artifacts");
  const auto pnp = files.at("pnp").get<std::string>();
  assert(pnp.starts_with("Reference,Footprint,Value,X_mm,Y_mm,Rotation_deg,Side\r\n"));
  assert(pnp.contains(",30.000000,bottom\r\n") && pnp.contains(",33.333333,top\r\n"));
  auto wrong = files;
  auto& text = wrong.at("pnp").get_ref<std::string&>();
  text.replace(text.find(",bottom"), 7, ",top");
  assert(eda::execute({{"action", "verify"}, {"project", project}, {"artifacts", wrong}}).at("valid") ==
         false);
  // A board without bottom parts keeps the old columns.
  const auto before = eda::execute({{"action", "pnp"}, {"project", base}}).at("csv");
  assert(before.get<std::string>().starts_with("Reference,Footprint,Value,X_mm,Y_mm,Rotation_deg\r\n"));

  // The case holds the part below the board, and its own numbers fit it.
  const auto inside =
    eda::execute({{"action", "case"}, {"project", project}, {"housing", Json::object()}});
  assert(inside.at("valid") == true);
  assert(inside.at("scad").get<std::string>().contains("rotate([0,180,0])"));
  assert(inside.at("constraint_preview").at("max_bottom_component_body_z") == 1.75);
  const auto fit =
    eda::execute({{"action", "fit"}, {"project", project}, {"caseSource", inside.at("scad")}});
  assert(fit.at("valid") == true);

  // Modules with package solids take a part on the bottom, see padmodules.
  auto flipped = divider();
  flipped["board"]["placements"][1]["side"] = "bottom";
  const auto resistor = create(flipped).at("project");
  const Json stack{{"project", resistor}, {"layers", Json::array()}};
  assert(eda::assembly({{"project", resistor}}).at("placements").at(0).at("side") == "bottom");
  assert(failure([&] { eda::copper({{"project", resistor}}); }).empty());
  assert(failure([&] { eda::stackup(stack); }).contains("layers must be"));

  // Library fields of a new component travel with it, and an existing entry is compared with them.
  auto again = request;
  again["project"] = project;
  again["expectedRevision"] = 2;
  again.erase("route");
  again.erase("connect");
  again["part"] = {{"id", "u2"},
                   {"sheet", "main"},
                   {"name", "U2"},
                   {"excludeFromSim", true},
                   {"noConnect", {"1", "2", "3", "4", "5", "6", "7", "8"}}};
  again["placement"] = {{"id", "pu2"}, {"x", 38}, {"y", 8}};
  Json pins = Json::object();
  for (int number = 1; number <= 8; ++number) pins[std::to_string(number)] = std::to_string(number);
  const Json model{
    {"spice", ".SUBCKT T 1 2 3 4 5 6 7 8\nR1 1 8 1k\n.ENDS"}, {"name", "T"}, {"pins", pins}};
  const Json mesh{{"points", {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}},
                  {"faces", {{0, 2, 1}, {0, 1, 3}, {1, 2, 3}, {0, 3, 2}}}};
  for (const auto& [key, value] : std::map<std::string, Json>{{"model", model}, {"mesh", mesh}}) {
    auto known = again;
    known[key] = value;
    assert(failure([&] { eda::execute(known); }).contains("already holds another component"));
    auto fresh = known;
    fresh["id"] = "other";
    Json result;
    const auto message = failure([&] { result = eda::execute(fresh); });
    // The library check of the field belongs to its own package.
    if (message.empty())
      assert(std::ranges::any_of(result.at("design").at("library"), [&](const Json& entry) {
        return entry.at("id") == "other" && entry.value(key, Json()) == value;
      }));
    else assert(message.contains(key) && !message.contains("Unexpected field for place"));
    auto existing = known;
    existing.erase("component");
    existing.erase("id");
    existing.erase("height");
    existing["library"] = "ne555";
    assert(failure([&] { eda::execute(existing); }).contains("belong to a new component"));
  }
}

// Copper rings without a symbol pin are not routed. Runs once eda::land accepts rings.
void checkRingRoute()
{
  auto component = timer();
  auto& pads = component["land"]["pads"];
  auto hole = pads[0];
  hole.update(Json{{"number", "MP"},
                   {"type", "np_thru_hole"},
                   {"shape", "circle"},
                   {"x", 0},
                   {"y", 5},
                   {"width", 2},
                   {"height", 2},
                   {"drill", 1.2},
                   {"drillHeight", 1.2},
                   {"layers", {"*.Cu", "*.Mask"}}});
  pads.push_back(hole);
  if (!failure([&] { eda::land({{"id", "ne555"}, {"component", component}}); }).empty()) return;
  auto design = divider();
  design["board"]["placements"] = Json::array();
  design["parts"] = Json::array();
  design["wires"] = Json::array();
  design["junctions"] = Json::array();
  const auto empty = create(design);
  const auto placed = eda::placeComponent({{"action", "place"},
                                           {"project", empty.at("project")},
                                           {"expectedRevision", 0},
                                           {"component", component},
                                           {"part",
                                            {{"id", "u1"},
                                             {"sheet", "main"},
                                             {"name", "U1"},
                                             {"noConnect", {"1", "2", "3", "4", "5", "6", "7", "8"}}}},
                                           {"placement", {{"x", 24}, {"y", 18}}},
                                           {"route", Json::object()}});
  assert(placed.contains("changes"));
}
}  // namespace

int main()
{
  checkTransform();
  checkRings();
  checkCollisions();
  checkOverhang();
  checkBodies();
  checkEnclosure();
  checkJournal();
  checkRouting();
  checkRingRoute();
}
