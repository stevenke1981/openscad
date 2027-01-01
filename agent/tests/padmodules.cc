// Every pad and hole of the expanded board in copper, stackup, finish, zones, planes, DFM and boardem.
#include <cassert>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include "agent.h"
#include "boardem/boardem.h"
#include "boardroute/boardroute.h"
#include "component/component.h"
#include "copper/artwork.h"
#include "copper/copper.h"
#include "dfm/dfm.h"
#include "eda/land.h"
#include "eda/project.h"
#include "finish/finish.h"
#include "pads/pads.h"
#include "planes/planes.h"
#include "stackup/stackup.h"
#include "x2/x2.h"
#include "zones/zones.h"

namespace {
using scadagent::Json;
namespace eda = scadagent::eda;
namespace pads = scadagent::pads;

constexpr double pi = std::numbers::pi;

bool near(double a, double b, double tolerance = 1e-6)
{
  return std::abs(a - b) <= tolerance;
}

template <typename Call>
bool refused(Call call, const std::string& part)
{
  try {
    call();
  } catch (const std::invalid_argument& error) {
    return std::string(error.what()).find(part) != std::string::npos;
  }
  return false;
}

Json outline(double width, double height, double corner, double rotation)
{
  return {{"width", width}, {"height", height}, {"corner", corner}, {"rotation", rotation}};
}

Json pad(const std::string& name, const std::string& net, double x, double y, double diameter)
{
  return {{"name", name}, {"net", net}, {"x", x}, {"y", y}, {"diameter", diameter}};
}

// Copper from 0.5 mm left to 2.5 mm right of the position.
Json offsetPad(const std::string& name, const std::string& net, double x, double y)
{
  auto result = pad(name, net, x, y, 2 * std::hypot(2.5, 0.5));
  result["outline"] = {
    {"shapes", {{{"points", {{-0.5, -0.5}, {2.5, -0.5}, {2.5, 0.5}, {-0.5, 0.5}}}, {"radius", 0}}}}};
  return result;
}

// Two rectangles that form an L. Only a pad with several shapes can describe it.
Json anglePad(const std::string& name, const std::string& net, double x, double y)
{
  auto result = pad(name, net, x, y, 2 * std::hypot(2.5, 2.5));
  result["outline"] = {
    {"shapes",
     {{{"points", {{-0.5, -0.5}, {2.5, -0.5}, {2.5, 0.5}, {-0.5, 0.5}}}, {"radius", 0}},
      {{"points", {{1.5, 0.5}, {2.5, 0.5}, {2.5, 2.5}, {1.5, 2.5}}}, {"radius", 0}}}}};
  return result;
}

// Rectangle, turned oval, rounded rectangle, offset copper, plated slot, square through-hole pad,
// a netted unplated hole with a ring on both sides, a bare unplated hole and an unplated slot.
Json allKinds()
{
  Json list = Json::array();
  auto item = pad("R1", "A", 5, 5, std::hypot(2, 1));
  item["outline"] = outline(2, 1, 0, 0);
  list.push_back(item);
  item = pad("O1", "B", 11, 5, 3);
  item["outline"] = outline(3, 1, 0.5, 90);
  list.push_back(item);
  item = pad("RR", "C", 17, 5, 1 + std::numbers::sqrt2);
  item["outline"] = outline(2, 2, 0.5, 0);
  list.push_back(item);
  list.push_back(offsetPad("S1", "D", 23, 5));
  item = pad("T1", "E", 31, 6, 3.2);
  item["outline"] = outline(1.6, 3.2, 0.8, 0);
  item["drill"] = 0.8;
  item["oblong"] = {{"length", 2.4}, {"rotation", 90}};
  list.push_back(item);
  item = pad("T2", "G", 5, 13, 2 * std::numbers::sqrt2);
  item["outline"] = outline(2, 2, 0, 0);
  item["drill"] = 1.0;
  list.push_back(item);
  list.push_back(pad("F1", "F", 11, 13, 2.4));
  item = pad("F1@2", "F", 11, 13, 2.4);
  item["layer"] = 2;
  list.push_back(item);
  return {{"width", 40},
          {"height", 30},
          {"layers", 2},
          {"thickness", 1.6},
          {"clearance", 0.2},
          {"pads", list},
          {"drills",
           {{{"name", "H1"}, {"x", 17}, {"y", 13}, {"diameter", 1.0}},
            {{"name", "H2"},
             {"x", 23},
             {"y", 13},
             {"diameter", 1.0},
             {"oblong", {{"length", 3.0}, {"rotation", 0}}}},
            {{"name", "H3"}, {"x", 11}, {"y", 13}, {"diameter", 1.2}, {"net", "F"}}}}};
}

Json without(Json board, const std::string& name)
{
  auto& list = board["pads"];
  for (std::size_t i = list.size(); i-- > 0;)
    if (list[i].at("name") == name) list.erase(i);
  return board;
}

// The assembled board that copper, stackup and finish work on, with these pads and no parts.
Json assembled(Json expanded)
{
  expanded["placements"] = Json::array();
  return expanded;
}

Json landPad(const char *number, const char *type, const char *shape, double x, double y, double width,
             double height, double drill = 0)
{
  const bool through = drill > 0;
  return {{"number", number},
          {"type", type},
          {"shape", shape},
          {"x", x},
          {"y", y},
          {"rotation", 0},
          {"width", width},
          {"height", height},
          {"drill", drill},
          {"drillHeight", 0},
          {"roundness", 0.25},
          {"layers", through ? Json::array({"*.Cu", "*.Mask"}) : Json::array({"F.Cu", "F.Mask"})},
          {"extra", Json::array()}};
}

// A placed library component: the way a user brings these pads into copper, stackup and finish.
Json customProject()
{
  auto part =
    scadagent::component::execute({{"action", "template"}, {"kind", "blank"}, {"name", "Kinds"}})
      .at("component");
  part["reference"] = "U";
  auto pins = Json::array();
  for (const char *number : {"1", "2", "3", "4", "5"})
    pins.push_back({{"number", number},
                    {"name", std::string("P") + number},
                    {"type", "passive"},
                    {"shape", "line"},
                    {"x", -7.62},
                    {"y", 2.54 * static_cast<double>(pins.size())},
                    {"rotation", 0},
                    {"length", 2.54},
                    {"hidden", false},
                    {"unit", 1},
                    {"style", 1},
                    {"nameSize", 1.27},
                    {"numberSize", 1.27},
                    {"extra", Json::array()}});
  part["symbol"]["pins"] = pins;
  part["land"]["name"] = "Kinds_Land";
  part["land"]["graphics"] = Json::array();
  part["land"]["pads"] = Json::array(
    {landPad("1", "smd", "rect", -6, 0, 2, 1), landPad("2", "smd", "roundrect", -2, 0, 1, 1.6),
     landPad("3", "thru_hole", "oval", 3, 0, 1.6, 3.2, 0.8),
     landPad("4", "thru_hole", "rect", 3, 6, 2, 2, 1), landPad("5", "smd", "oval", -4, 6, 3, 1),
     landPad("", "np_thru_hole", "circle", 0, 6, 1, 1, 1)});
  const Json design{{"sheets", Json::array({{{"id", "main"}}})},
                    {"parts", Json::array()},
                    {"junctions", Json::array()},
                    {"wires", Json::array()},
                    {"board",
                     {{"width", 40},
                      {"height", 30},
                      {"layers", 2},
                      {"thickness", 1.6},
                      {"clearance", 0.2},
                      {"placements", Json::array()}}}};
  const auto base =
    eda::project({{"action", "create"}, {"id", "pad-kinds"}, {"design", design}}).at("project");
  const auto change = eda::placeComponent(
    {{"action", "place"},
     {"project", base},
     {"expectedRevision", 0},
     {"component", part},
     {"id", "kinds"},
     {"part", {{"id", "u1"}, {"sheet", "main"}, {"name", "U1"}, {"excludeFromSim", true}}},
     {"connect", {{"1", "n1"}, {"2", "n2"}, {"3", "n3"}, {"4", "n4"}, {"5", "n5"}}},
     {"placement", {{"id", "pu1"}, {"x", 20}, {"y", 15}}}});
  return eda::execute({{"action", "apply"},
                       {"project", base},
                       {"expectedRevision", 0},
                       {"changes", change.at("changes")}})
    .at("project");
}

// Other work packages teach the shared DRC and the Gerber writer the new pads. The checks of this
// package that need them run as soon as those are present.
bool drcTakesSeveralShapes()
{
  auto board = allKinds();
  board["pads"].push_back(anglePad("M1", "H", 31, 13));
  try {
    (void)scadagent::pcb(board);
    return true;
  } catch (const std::invalid_argument&) {
    return false;
  }
}

bool gerberTakesShapes()
{
  try {
    (void)pads::aperture(pads::outline(offsetPad("S1", "D", 23, 5)));
    return true;
  } catch (const std::invalid_argument&) {
    return false;
  }
}

// --- zones ------------------------------------------------------------------------------------

Json zoneRequest(const Json& board, const std::string& net)
{
  return {
    {"board", board}, {"layer", 1}, {"net", net}, {"points", {{0, 0}, {40, 0}, {40, 30}, {0, 30}}}};
}

// Area of a convex polygon (area, perimeter) widened by r, with arcs of 32 segments per turn outside.
double widened(double area, double perimeter, double r)
{
  return area + perimeter * r + 32 * std::tan(pi / 32) * r * r;
}

void checkZones()
{
  auto board = allKinds();
  board["pads"].push_back(anglePad("M1", "H", 31, 13));
  constexpr double c = 0.2 + 2e-6;
  const double r1 = widened(2, 6, c), o1 = widened(0, 4, 0.5 + c), rr = widened(1, 4, 0.5 + c),
               s1 = widened(3, 8, c), t1 = widened(0, 3.2, 0.8 + c), t2 = widened(4, 8, c),
               f1 = widened(0, 0, 1.2 + c), h1 = widened(0, 0, 0.5 + c), h2 = widened(0, 4, 0.5 + c),
               // The L has five outer corners and one inner corner.
    m1 = 5 + 12 * c + 1.25 * 32 * std::tan(pi / 32) * c * c - c * c;
  const double others = o1 + rr + s1 + t1 + t2 + h1 + h2 + m1;

  // A net of its own: every pad and hole is cleared. H3 lies inside the clearance of its ring.
  auto filled = eda::zoneRegions(zoneRequest(board, "Z"), nullptr);
  assert(near(filled.at("areaMm2"), 1200 - others - r1 - f1, 1e-3));
  assert(filled.at("islandCount") == 1 && filled.at("thermalCount") == 0);

  // Thermal relief of the rectangle: the grown outline without the cross of the spokes.
  auto request = zoneRequest(board, "A");
  request["thermalGap"] = 0.3;
  request["spokeWidth"] = 0.5;
  request["removeIslands"] = true;
  const double relief = widened(2, 6, 0.3) - 0.5 * (3 + 4 * 0.3) + 0.25;
  filled = eda::zoneRegions(request, nullptr);
  assert(filled.at("valid") == true && filled.at("thermalCount") == 1);
  assert(near(filled.at("areaMm2"), 1200 - others - f1 - relief, 1e-3));

  // The ring pad sits on a hole of its own net: the copper stops at the hole, not at a clearance,
  // and the ring anchors the fill although the pad position is drilled away.
  request = zoneRequest(board, "F");
  request["removeIslands"] = true;
  request["thermalGap"] = 0;
  filled = eda::zoneRegions(request, nullptr);
  assert(filled.at("valid") == true && filled.at("removedCount") == 0);
  assert(near(filled.at("areaMm2"), 1200 - others - r1 - widened(0, 0, 0.6 + 2e-6), 1e-3));
  request["thermalGap"] = 0.3;
  request["spokeWidth"] = 0.5;
  filled = eda::zoneRegions(request, nullptr);
  assert(filled.at("valid") == true && filled.at("removedCount") == 0 && filled.at("thermalCount") == 1);

  request = zoneRequest(board, "A");
  request["spokeWidth"] = 1.0;
  assert(refused([&] { (void)eda::zoneRegions(request, nullptr); }, "narrower than the pad"));

  // The Gerber output of the simple outlines.
  const auto simple = without(without(allKinds(), "S1"), "F1@2");
  const auto gerber = eda::zones(zoneRequest(simple, "Z"));
  assert(gerber.at("valid") == true && gerber.at("gerber").get<std::string>().ends_with("M02*\n"));
  if (gerberTakesShapes() && drcTakesSeveralShapes())
    assert(eda::zones(zoneRequest(board, "Z")).at("valid") == true);
  else std::cout << "padmodules: zones Gerber of shapes pads not checked, needs the Gerber package\n";
}

// A thin long pad: its enclosing circle reaches an island that its copper does not touch.
void checkPlanes()
{
  auto thin = pad("P1", "GND", 4, 6, std::hypot(4, 0.2));
  thin["outline"] = outline(4, 0.2, 0, 0);
  Json board{{"width", 12}, {"height", 12}, {"layers", 2}, {"pads", Json::array({thin})}};
  const auto box = [](double x0, double y0, double x1, double y1) {
    return Json{{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
  };
  Json zone{{"id", "g"},
            {"layer", 1},
            {"net", "GND"},
            {"thermalGap", 0},
            {"points", box(0, 0, 12, 12)},
            {"keepouts",
             {box(3.4, 6.8, 4.6, 7.0), box(3.4, 7.8, 4.6, 8.0), box(3.4, 7.0, 3.6, 7.8),
              box(4.4, 7.0, 4.6, 7.8)}}};
  const auto result = eda::planes({{"board", board}, {"zones", Json::array({zone})}});
  assert(result.at("removedCount") == 1);
  assert(near(result.at("areaMm2"), 144 - 0.8 - 0.64, 1e-5));
}

// --- DFM --------------------------------------------------------------------------------------

const Json *issue(const Json& result, const std::string& code, const std::string& id)
{
  for (const auto& item : result.at("issues"))
    if (item.at("code") == code && item.value("id", "") == id) return &item;
  return nullptr;
}

void checkDfm()
{
  auto board = allKinds();
  board["pads"].push_back(anglePad("M1", "H", 31, 13));
  const auto run = [&](const Json& input, const Json& rules, const Json& strokes = Json::array()) {
    return eda::dfmGeometry(input, {{"rules", rules}, {"silk", {{"strokes", strokes}}}});
  };
  const auto clean = run(board, Json::object());
  assert(clean.at("issues").empty() && clean.at("holeCount") == 5);

  // Rings: slot 0.4, square pad 0.5, copper around the netted hole 0.6 on both sides.
  auto result = run(board, {{"minRingMm", 0.45}});
  assert(result.at("issues").size() == 1 && near(issue(result, "minRingMm", "T1")->at("actualMm"), 0.4));
  result = run(board, {{"minRingMm", 0.65}});
  assert(result.at("issues").size() == 4);
  assert(near(issue(result, "minRingMm", "T2")->at("actualMm"), 0.5));
  assert(near(issue(result, "minRingMm", "F1/H3")->at("actualMm"), 0.6));
  assert(near(issue(result, "minRingMm", "F1@2/H3")->at("actualMm"), 0.6));

  // Slot width counts as drill size and aspect.
  result = run(board, {{"minDrillMm", 0.9}});
  assert(result.at("issues").size() == 1 && issue(result, "minDrillMm", "T1"));
  result = run(board, {{"maxAspect", 1.9}});
  assert(result.at("issues").size() == 1 &&
         near(issue(result, "maxAspect", "T1")->at("actualRatio"), 2));

  // A drill that leaves the copper of a rectangle: 0.5 - 0.6.
  auto bad = board;
  bad["pads"][0]["drill"] = 1.2;
  assert(near(issue(run(bad, Json::object()), "minRingMm", "R1")->at("actualMm"), -0.1));

  // Mask web between the corners of two rectangles, widened by 0.05 each.
  bad = board;
  auto corner = pad("B1", "Z", 7.3, 6.5, std::numbers::sqrt2);
  corner["outline"] = outline(1, 1, 0, 0);
  bad["pads"].push_back(corner);
  assert(run(bad, {{"minMaskWebMm", 0.84}}).at("issues").empty());
  result = run(bad, {{"minMaskWebMm", 0.85}});
  assert(result.at("issues").size() == 1 &&
         near(issue(result, "minMaskWebMm", "B1/R1")->at("actualMm"), std::hypot(0.8, 0.5) - 0.1));

  // Edge distance of the real outline, and a hole that touches the end of the slot.
  bad = board;
  auto atEdge = pad("E1", "Z", 1.05, 20, std::hypot(2, 1));
  atEdge["outline"] = outline(2, 1, 0, 0);
  bad["pads"].push_back(atEdge);
  bad["drills"].push_back({{"name", "H4"}, {"x", 25}, {"y", 13}, {"diameter", 1.0}});
  result = run(bad, Json::object());
  assert(near(issue(result, "minEdgeMm", "E1")->at("actualMm"), 0.05));
  assert(near(issue(result, "minHoleGapMm", "H4/H2")->at("actualMm"), 0));
  assert(issue(result, "minMaskWebMm", "H4/H2"));
  assert(result.at("issues").size() == 3);

  // Silk keeps clear of the opening of the rectangle, not of its enclosing circle.
  const auto line = [](double x0, double y0, double x1, double y1) {
    return Json::array({{{"layer", "top"}, {"widthMm", 0.1}, {"points", {{x0, y0}, {x1, y1}}}}});
  };
  assert(run(board, Json::object(), line(4, 5.61, 6, 5.61)).at("issues").empty());
  result = run(board, Json::object(), line(4, 5.59, 6, 5.59));
  assert(result.at("issues").size() == 1 && result.at("issues")[0].at("pad") == "R1");
  result = run(board, Json::object(), line(16, 13, 18, 13));
  assert(result.at("issues").size() == 1 && result.at("issues")[0].at("pad") == "H1");

  // Through the shared DRC and the Gerber check with the pads they know.
  auto simple = without(without(without(allKinds(), "S1"), "F1"), "F1@2");
  simple["drills"].erase(2);
  const auto whole = eda::dfm({{"board", simple}});
  assert(whole.at("valid") == true && whole.at("holeCount") == 4);
  assert(refused([&] { (void)eda::x2({{"board", simple}}); }, "x2 supports round pads only"));
  if (gerberTakesShapes() && drcTakesSeveralShapes())
    assert(eda::dfm({{"board", board}}).at("valid") == true);
  else std::cout << "padmodules: dfm DRC of shapes pads and rings not checked, needs other packages\n";
}

// --- copper, stackup, finish ------------------------------------------------------------------

constexpr double foil = 0.035;

double conductor(const Json& result, int layer, const std::string& net)
{
  for (const auto& item : result.at("conductorsByLayer"))
    if (item.at("layer") == layer && item.at("net") == net) return item.at("volumeMm3");
  return 0;
}

double stadium(double straight, double width)
{
  return straight * width + pi * width * width / 4;
}

bool checkCopper()
{
  const auto board = assembled(allKinds());
  const auto copper = [](const Json& input, const Json& args = Json::object()) {
    return eda::copper_detail::build(args, nullptr, &input);
  };
  const auto result = copper(board);
  if (!result.at("backendAvailable").get<bool>()) {
    std::cout << "padmodules: copper, stackup and finish need OpenCASCADE\n";
    return false;
  }
  assert(result.at("valid") == true && result.at("physicalDrillCount") == 5);
  assert(near(conductor(result, 1, "A"), 2 * foil));
  assert(near(conductor(result, 1, "B"), stadium(2, 1) * foil));
  assert(near(conductor(result, 1, "C"), (4 - (4 - pi) * 0.25) * foil));
  assert(near(conductor(result, 1, "D"), 3 * foil));
  for (const int layer : {1, 2}) {
    assert(near(conductor(result, layer, "E"), (stadium(1.6, 1.6) - stadium(1.6, 0.8)) * foil));
    assert(near(conductor(result, layer, "G"), (4 - pi / 4) * foil));
    assert(near(conductor(result, layer, "F"), pi * (1.44 - 0.36) * foil));
  }
  const auto barrel = [&](const std::string& net) {
    for (const auto& item : result.at("platedBarrels"))
      if (item.at("net") == net) return item.at("volumeMm3").get<double>();
    return 0.0;
  };
  assert(near(barrel("E"), (stadium(1.6, 0.87) - stadium(1.6, 0.8)) * 1.6));
  assert(near(barrel("G"), pi * (0.535 * 0.535 - 0.25) * 1.6));

  // A pour of another net keeps the clearance from the outline and from the unplated hole.
  const auto poured = [&](double x0, double y0, double x1, double y1) {
    const Json points = {{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}};
    const auto out =
      copper(board, {{"pours", {{{"id", "p"}, {"layer", 1}, {"net", "B"}, {"points", points}}}}});
    assert(out.at("valid") == true);
    // Net B already holds the oval pad.
    return conductor(out, 1, "B") - stadium(2, 1) * foil;
  };
  assert(near(poured(3, 3, 8, 8), (25 - (2 + 6 * 0.2 + pi * 0.04)) * foil));
  assert(near(poured(15, 11, 19, 15), (16 - pi * 0.49) * foil));

  // Too close to the rectangle and to the unplated hole.
  auto close = board;
  close["traces"] = {
    {{"id", "t1"}, {"net", "sense"}, {"width", 0.2}, {"points", {{4, 5.85}, {6, 5.85}}}},
    {{"id", "t2"}, {"net", "sense"}, {"width", 0.4}, {"points", {{16, 13.8}, {18, 13.8}}}}};
  auto checked = copper(close);
  assert(checked.at("clearanceConflicts").empty() && checked.at("violations").size() == 1);
  const auto& violation = checked.at("violations")[0];
  assert(violation.at("type") == "hole_clearance" && violation.at("hole") == "H1" &&
         near(violation.at("actualMm"), 0.1));
  close["traces"][0]["points"] = {{4, 5.75}, {6, 5.75}};
  checked = copper(close);
  assert(checked.at("clearanceConflicts").size() == 1 && checked.at("valid") == false);

  // A slot longer than its oval pad.
  auto broken = board;
  broken["pads"][4]["oblong"]["length"] = 3.4;
  assert(refused([&] { (void)copper(broken); }, "breaks out"));

  auto more = board;
  more["pads"].push_back(anglePad("M1", "H", 31, 13));
  assert(near(conductor(copper(more), 1, "H"), 5 * foil));
  return true;
}

Json layer(const std::string& name, const std::string& kind, double thickness)
{
  return {{"name", name}, {"kind", kind}, {"thicknessMm", thickness}};
}

double volume(const Json& result, const std::string& name)
{
  for (const auto& item : result.at("layers"))
    if (item.at("name") == name) return item.at("solidVolumeMm3");
  throw std::runtime_error("missing layer " + name);
}

void checkStackup()
{
  const auto board = assembled(allKinds());
  const auto result = eda::copper_detail::buildStackup(
    {{"layers",
      {layer("bm", "soldermask", 0.01), layer("L2", "copper", foil), layer("core", "dielectric", 1.5),
       layer("L1", "copper", foil), layer("tm", "soldermask", 0.01)}},
     {"action", "inspect"}},
    &board);
  assert(result.at("valid") == true && result.at("drillCount") == 5);
  const double round = pi / 4, slot = stadium(1.6, 0.8),
               holes = round * 1 + stadium(2, 1) + round * 1.44;
  // The laminate gives room for the plating, the mask only for the holes.
  assert(
    near(volume(result, "core"), (1200 - stadium(1.6, 0.87) - round * 1.07 * 1.07 - holes) * 1.5, 1e-5));
  assert(near(volume(result, "tm"), (1200 - slot - round - holes) * 0.01));
  assert(near(volume(result, "bm"), (1200 - slot - round - holes) * 0.01));
}

void checkFinish()
{
  const auto board = assembled(allKinds());
  const auto result = eda::copper_detail::buildFinish(
    {{"layers",
      {layer("bs", "silkscreen", 0.012), layer("bm", "soldermask", 0.01), layer("L2", "copper", foil),
       layer("core", "dielectric", 1.5), layer("L1", "copper", foil), layer("tm", "soldermask", 0.01),
       layer("ts", "silkscreen", 0.012)}},
     {"mask", {{"clearanceMm", 0.1}}},
     {"silk", {{"strokes", {{{"layer", "top"}, {"widthMm", 0.2}, {"points", {{15, 13}, {19, 13}}}}}}}}},
    &board);
  assert(result.at("valid") == true);
  // Exact outline widened by 0.1.
  const auto open = [](double area, double perimeter, double r) {
    return area + perimeter * r + pi * r * r;
  };
  const double through = open(0, 3.2, 0.9) + open(4, 8, 0.1), ring = pi * 1.3 * 1.3,
               bare = pi * 0.36 + open(0, 4, 0.6),
               smd = open(2, 6, 0.1) + open(0, 4, 0.6) + open(1, 4, 0.6) + open(3, 8, 0.1);
  assert(near(volume(result, "tm"), (1200 - smd - through - ring - bare) * 0.01));
  assert(near(volume(result, "bm"), (1200 - through - ring - bare) * 0.01));
  assert(result.at("maskOpeningCount") == 16);
  // The legend stops at the opening of the unplated hole.
  const double cut = 2 * (0.1 * std::sqrt(0.36 - 0.01) + 0.36 * std::asin(0.1 / 0.6));
  assert(near(volume(result, "ts"), (4 * 0.2 + pi * 0.01 - cut) * 0.012));
}

// The same three with a library component on the board, through their public entry points.
void checkCustomFootprint()
{
  const Json request{{"project", customProject()}};
  const auto copper = eda::copper(request);
  assert(copper.at("valid") == true && copper.at("componentsWithoutSolid") == Json::array({"U1"}));
  assert(near(conductor(copper, 1, "n1"), 2 * foil));
  assert(near(conductor(copper, 1, "n2"), (1.6 - (4 - pi) * 0.0625) * foil));
  assert(near(conductor(copper, 2, "n3"), (stadium(1.6, 1.6) - pi * 0.16) * foil));
  assert(near(conductor(copper, 2, "n4"), (4 - pi / 4) * foil));
  assert(near(conductor(copper, 1, "n5"), stadium(2, 1) * foil));
  // A housing check needs the solid that is not there.
  auto housed = request;
  housed["housing"] = Json::object();
  assert(eda::copper(housed).at("valid") == false);

  const Json layers{layer("bm", "soldermask", 0.01), layer("L2", "copper", foil),
                    layer("core", "dielectric", 1.5), layer("L1", "copper", foil),
                    layer("tm", "soldermask", 0.01)};
  auto stack = request;
  stack["layers"] = layers;
  const auto stacked = eda::stackup(stack);
  assert(stacked.at("valid") == true && stacked.at("drillCount") == 3);
  assert(stacked.at("packageCoverage").at(0).at("precision") == "none");
  assert(near(volume(stacked, "core"), (1200 - pi / 4 * (0.87 * 0.87 + 1.07 * 1.07 + 1)) * 1.5, 1e-5));
  auto fit = stack;
  fit["housingStep"] = "ISO-10303-21;";
  assert(refused([&] { (void)eda::stackup(fit); }, "no package solid"));

  auto masked = stack;
  masked["mask"] = {{"clearanceMm", 0.1}};
  const auto finished = eda::finish(masked);
  assert(finished.at("valid") == true && finished.at("maskOpeningCount") == 9);
  const auto open = [](double area, double perimeter, double r) {
    return area + perimeter * r + pi * r * r;
  };
  const double through = open(0, 3.2, 0.9) + open(4, 8, 0.1) + pi * 0.36;
  const double smd = open(2, 6, 0.1) + open(0.55, 3.2, 0.35) + open(0, 4, 0.6);
  assert(near(volume(finished, "tm"), (1200 - through - smd) * 0.01));
  assert(near(volume(finished, "bm"), (1200 - through) * 0.01));
}

// --- boardem ----------------------------------------------------------------------------------

void checkBoardem()
{
  auto list = Json::array();
  // Far enough from the edge for a DRC that takes the enclosing circle.
  list.push_back(offsetPad("S1", "D", 3, 3));
  auto item = pad("R1", "A", 8, 2, std::hypot(2, 1));
  item["outline"] = outline(2, 1, 0, 0);
  list.push_back(item);
  item = pad("O1", "B", 2, 6, 2);
  item["outline"] = outline(2, 1, 0.5, 90);
  list.push_back(item);
  item = pad("T1", "E", 5.5, 5.5, 2.5);
  item["outline"] = outline(1.5, 2.5, 0.75, 0);
  item["drill"] = 0.7;
  item["oblong"] = {{"length", 1.7}, {"rotation", 90}};
  list.push_back(item);
  list.push_back(pad("F1", "F", 9, 6, 2));
  const Json board{{"width", 12},
                   {"height", 12},
                   {"layers", 2},
                   {"thickness", 1.0},
                   {"clearance", 0.2},
                   {"pads", list},
                   {"drills",
                    {{{"name", "H1"}, {"x", 2}, {"y", 9}, {"diameter", 1.0}},
                     {{"name", "H3"}, {"x", 9}, {"y", 6}, {"diameter", 1.0}, {"net", "F"}}}}};
  const Json simulation{{"nx", 24},
                        {"ny", 24},
                        {"nz", 4},
                        {"steps", 8},
                        {"sampleStride", 4},
                        {"cflSafety", 0.9},
                        {"source",
                         {{"component", "ex"},
                          {"index", {3, 3, 2}},
                          {"frequencyHz", 1e9},
                          {"amplitudeVPerM", 1.0},
                          {"pulseWidthCycles", 2}}},
                        {"probe", {{"component", "ex"}, {"index", {13, 13, 2}}}},
                        {"frequenciesHz", {1e9}},
                        {"slice", {{"component", "ex"}, {"axis", "z"}, {"index", 2}}}};
  const auto run = [&](const Json& input) {
    return eda::boardem({{"method", "fdtd"}, {"board", input}, {"simulation", simulation}})
      .at("voxelization");
  };
  // Without the ring. S1 12, R1 8, O1 8, slot pad (12 - 4) on both cells, H1 4 on both cells.
  auto simple = without(board, "F1");
  simple["drills"].erase(1);
  auto voxels = run(simple);
  assert(voxels.at("metalCells") == 44);
  assert(voxels.at("holeCells") == 8);
  assert(voxels.at("substrateCells") == 24 * 24 * 2 - 44 - 8);
  // The ring adds 12 - 4 cells, and its hole another 8 cells without laminate.
  if (scadagent::pcb(board).at("valid") == true) {
    voxels = run(board);
    assert(voxels.at("metalCells") == 52);
    assert(voxels.at("holeCells") == 16);
  } else
    std::cout << "padmodules: boardem ring around a netted hole not checked, needs the DRC package\n";

  auto overlap = simple;
  overlap["pads"][1]["x"] = 4.5;
  assert(refused([&] { (void)run(overlap); }, "requires a valid PCB"));
}
}  // namespace

int main()
{
  checkZones();
  checkPlanes();
  checkDfm();
  if (checkCopper()) {
    checkStackup();
    checkFinish();
    checkCustomFootprint();
  }
  checkBoardem();
}
