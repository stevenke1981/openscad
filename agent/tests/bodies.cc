// 3D bodies of custom footprints: mesh checks, generated package and leads, OpenSCAD source, model
// import and the OCCT check with its collisions.
#include "agent.h"
#include "component/component.h"
#include "eda/enclosure.h"
#include "eda/land.h"
#include "eda/project.h"
#include "footprints/body.h"
#include "footprints/footprints.h"
#include "footprints/mesh.h"
#include "mechanical/mechanical.h"
#include "mechanical/model.h"

#include <algorithm>
#include <array>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <numbers>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {
using scadagent::Json;
namespace body = scadagent::body;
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

bool near(double a, double b, double tolerance = 1e-6)
{
  return std::abs(a - b) <= tolerance;
}

bool has(const Json& list, const std::string& type)
{
  return std::ranges::any_of(list, [&](const Json& item) { return item.at("type") == type; });
}

// Box from (x0,y0,z0) to (x1,y1,z1), every face counterclockwise from outside.
Json box(double x0, double y0, double z0, double x1, double y1, double z1)
{
  return {{"points",
           {{x0, y0, z0},
            {x1, y0, z0},
            {x1, y1, z0},
            {x0, y1, z0},
            {x0, y0, z1},
            {x1, y0, z1},
            {x1, y1, z1},
            {x0, y1, z1}}},
          {"faces",
           {{0, 2, 1},
            {0, 3, 2},
            {4, 5, 6},
            {4, 6, 7},
            {0, 1, 5},
            {0, 5, 4},
            {1, 2, 6},
            {1, 6, 5},
            {2, 3, 7},
            {2, 7, 6},
            {3, 0, 4},
            {3, 4, 7}}}};
}

Json joined(Json mesh, const Json& other, bool inwards = false)
{
  const auto first = mesh.at("points").size();
  for (const auto& p : other.at("points")) mesh["points"].push_back(p);
  for (const auto& f : other.at("faces")) {
    Json face{f[0].get<std::size_t>() + first, f[1].get<std::size_t>() + first,
              f[2].get<std::size_t>() + first};
    if (inwards) std::swap(face[1], face[2]);
    mesh["faces"].push_back(face);
  }
  return mesh;
}

// Volume enclosed by the faces of one polyhedron statement. OpenSCAD wants them clockwise from
// outside, which gives a negative volume by the right-hand rule.
double polyhedronVolume(const std::string& scad, std::size_t from = 0)
{
  const auto start = scad.find("polyhedron(points=", from);
  assert(start != std::string::npos);
  const auto split = scad.find(",faces=", start);
  const auto end = scad.find(",convexity", split);
  const auto points = Json::parse(scad.substr(start + 18, split - start - 18));
  const auto faces = Json::parse(scad.substr(split + 7, end - split - 7));
  double volume = 0;
  for (const auto& face : faces) {
    std::array<std::array<double, 3>, 3> p{};
    for (const std::size_t i : {0uz, 1uz, 2uz}) p.at(i) = points.at(face[i].get<std::size_t>());
    volume += p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1]) +
              p[0][1] * (p[1][2] * p[2][0] - p[1][0] * p[2][2]) +
              p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0]);
  }
  return volume / 6;
}

void checkMeshes()
{
  const auto cube = box(0, 0, 0, 1, 2, 3);
  const auto parsed = body::checkMesh(cube, "cube");
  const auto parts = body::shells(parsed);
  assert(parts.size() == 1 && near(parts[0].volume, 6) && parsed.top == 3 && parsed.bottom == 0);
  // The other direction is accepted and turned outwards.
  auto inward = joined(box(0, 0, 0, 1, 2, 3), Json{{"points", Json::array()}, {"faces", Json::array()}});
  for (auto& face : inward["faces"]) std::swap(face[1], face[2]);
  assert(near(body::shells(body::checkMesh(inward, "cube"))[0].volume, 6));
  // A shell inside another one in the opposite direction stays a cavity.
  const auto hollow = joined(box(0, 0, 0, 4, 4, 4), box(1, 1, 1, 2, 2, 2), true);
  const auto shells = body::shells(body::checkMesh(hollow, "hollow"));
  assert(shells.size() == 2 && near(shells[0].volume + shells[1].volume, 63));
  // Two bodies side by side in different directions are both solid.
  const auto pair = joined(box(0, 0, 0, 1, 1, 1), box(2, 0, 0, 3, 1, 1), true);
  for (const auto& shell : body::shells(body::checkMesh(pair, "pair"))) assert(near(shell.volume, 1));

  const auto refused = [&](const std::function<void(Json&)>& change) {
    auto bad = cube;
    change(bad);
    return failure([&] { body::checkMesh(bad, "test part"); });
  };
  assert(refused([](Json& m) { m["faces"].erase(0); }).contains("is not closed"));
  assert(refused([](Json& m) {
           std::swap(m["faces"][0][1], m["faces"][0][2]);
         }).contains("different directions"));
  assert(refused([](Json& m) { m["faces"].push_back(m["faces"][0]); }).contains("belongs to 3 faces"));
  assert(refused([](Json& m) { m["faces"][0] = {0, 0, 1}; }).contains("degenerate"));
  assert(refused([](Json& m) { m["points"][2] = {2, 0, 0}; }).contains("degenerate"));
  assert(refused([](Json& m) { m["faces"][0] = {0, 1, 8}; }).contains("does not exist"));
  assert(refused([](Json& m) { m["faces"][0] = {0, 1, -1}; }).contains("does not exist"));
  assert(refused([](Json& m) { m["faces"][0] = {0, 1, 2, 3}; }).contains("triangle"));
  assert(refused([](Json& m) { m["points"][0] = {0, 0}; }).contains("[x,y,z]"));
  assert(refused([](Json& m) { m["points"][0][0] = 1e9; }).contains("within 1000 mm"));
  assert(refused([](Json& m) { m["colour"] = 1; }).contains("unknown field"));
  assert(refused([](Json& m) { m["color"] = {2, 0, 0}; }).contains("0 to 1"));
  assert(refused([](Json& m) {
           for (std::size_t i = 0; i <= body::maxMeshPoints; ++i)
             m["points"].push_back({i * 0.01, 0, 0});
         }).contains("20000 points"));
  assert(refused([](Json& m) { m = 3; }).contains("test part"));
}

// Pads of a component document, footprint Y down.
Json pad(const std::string& number, double x, double y, double width, double height, double drill = 0,
         const char *type = "smd")
{
  const bool through = drill > 0;
  return {{"number", number},
          {"type", through && std::string(type) == "smd" ? "thru_hole" : type},
          {"shape", through && std::abs(width - height) < 1e-9 ? "circle" : "rect"},
          {"x", x},
          {"y", y},
          {"rotation", 0},
          {"width", width},
          {"height", height},
          {"drill", drill},
          {"drillHeight", 0},
          {"roundness", 0.25},
          {"layers", through ? Json::array({"*.Cu"}) : Json::array({"F.Cu"})},
          {"extra", Json::array()}};
}

Json graphic(const char *kind, const char *layer, double x1, double y1, double x2, double y2)
{
  return {{"kind", kind},       {"x1", x1},
          {"y1", y1},           {"x2", x2},
          {"y2", y2},           {"layer", layer},
          {"strokeWidth", 0.1}, {"strokeType", "solid"},
          {"fill", false},      {"extra", Json::array()}};
}

// A library entry whose symbol has one passive pin for every pad number.
Json entry(const std::string& id, const Json& pads, const Json& graphics, double height)
{
  auto part = scadagent::component::execute({{"action", "template"}, {"kind", "blank"}, {"name", id}})
                .at("component");
  part["reference"] = "U";
  part["land"]["pads"] = pads;
  part["land"]["graphics"] = graphics;
  std::vector<std::string> numbers;
  for (const auto& item : pads) {
    const auto number = item.at("number").get<std::string>();
    if (number.empty() || std::ranges::find(numbers, number) != numbers.end()) continue;
    numbers.push_back(number);
    part["symbol"]["pins"].push_back({{"number", number},
                                      {"name", "P" + number},
                                      {"type", "passive"},
                                      {"shape", "line"},
                                      {"x", -7.62},
                                      {"y", 2.54 * static_cast<double>(numbers.size())},
                                      {"rotation", 0},
                                      {"length", 2.54},
                                      {"hidden", false},
                                      {"unit", 1},
                                      {"style", 1},
                                      {"nameSize", 1.27},
                                      {"numberSize", 1.27},
                                      {"extra", Json::array()}});
  }
  Json result{{"id", id}, {"component", part}};
  if (height > 0) result["height"] = height;
  return result;
}

// SOIC-8 as in the KiCad library: body 3.9 x 4.9, pads 1.95 x 0.6 at x = +-2.475.
Json soic()
{
  Json pads = Json::array();
  for (int i = 0; i < 4; ++i) {
    const double y = -1.905 + 1.27 * i;
    pads.push_back(pad(std::to_string(i + 1), -2.475, y, 1.95, 0.6));
    pads.push_back(pad(std::to_string(8 - i), 2.475, y, 1.95, 0.6));
  }
  return entry("soic", pads,
               Json::array({graphic("rect", "F.Fab", -1.95, -2.45, 1.95, 2.45),
                            graphic("rect", "F.CrtYd", -3.7, -2.7, 3.7, 2.7)}),
               1.75);
}

struct Bounds {
  double left, right, bottom, top, low, high;
};

Bounds boundsOf(const body::Block& b)
{
  assert(b.rotation == 0 || b.rotation == 90);
  const double w = b.rotation == 90 ? b.depth : b.width, d = b.rotation == 90 ? b.width : b.depth;
  return {.left = b.x - w / 2,
          .right = b.x + w / 2,
          .bottom = b.y - d / 2,
          .top = b.y + d / 2,
          .low = b.low,
          .high = b.high};
}

Bounds boundsOf(const body::Wing& w)
{
  // The profile is a counterclockwise polygon that stands on the board and touches the package.
  double area = 0, low = 1e9, high = 0, out = 0;
  const auto side = body::profile(w);
  for (std::size_t i = 0; i < side.size(); ++i) {
    const auto& a = side.at(i);
    const auto& b = side.at((i + 1) % side.size());
    area += a[0] * b[1] - b[0] * a[1];
    low = std::min(low, a[1]);
    high = std::max(high, a[1]);
    out = std::max(out, a[0]);
  }
  assert(area > 0 && low == 0 && near(high, w.shoulder) && near(out, w.reach));
  assert(w.rotation == 0 || w.rotation == 90 || w.rotation == 180 || w.rotation == 270);
  const double dx = std::round(std::cos(w.rotation * std::numbers::pi / 180)),
               dy = std::round(std::sin(w.rotation * std::numbers::pi / 180));
  const double endX = w.x + dx * w.reach, endY = w.y + dy * w.reach;
  const double half = w.width / 2;
  return {.left = std::min(w.x, endX) - std::abs(dy) * half,
          .right = std::max(w.x, endX) + std::abs(dy) * half,
          .bottom = std::min(w.y, endY) - std::abs(dx) * half,
          .top = std::max(w.y, endY) + std::abs(dx) * half,
          .low = low,
          .high = high};
}

bool overlap(const Bounds& a, const Bounds& b)
{
  constexpr double tolerance = 1e-9;
  return a.left < b.right - tolerance && b.left < a.right - tolerance && a.bottom < b.top - tolerance &&
         b.bottom < a.top - tolerance && a.low < b.high - tolerance && b.low < a.high - tolerance;
}

void checkGenerated()
{
  const auto land = eda::land(soic());
  const auto& fab = land.at("body").at("fab");
  assert(near(fab.at("width"), 3.9) && near(fab.at("height"), 4.9) && near(fab.at("x"), 0));
  // The reserved area stays the courtyard.
  assert(near(land.at("body").at("width"), 7.4) && near(land.at("body").at("height"), 5.4));
  const auto solids = body::generate(land, 1.6);
  assert(near(solids.package.width, 3.9) && near(solids.package.depth, 4.9));
  assert(near(solids.package.high, 1.75) && near(solids.package.low, 0.175));
  // One gull wing for each pad, mirrored left and right.
  assert(solids.wings.size() == 8 && solids.metal.empty() && solids.pins.empty());
  double reach = 0;
  std::vector<Bounds> all{boundsOf(solids.package)};
  for (const auto& item : solids.wings) {
    const auto b = boundsOf(item);
    assert(b.left >= 1.95 - 1e-9 || b.right <= -1.95 + 1e-9);
    assert(b.high < 1.75 && near(item.sheet, 0.25) && near(item.width, 0.48));
    reach = std::max(reach, b.right);
    all.push_back(b);
  }
  // The tip stays on the pad.
  assert(reach > 2.9 && reach < 3.45);
  for (std::size_t i = 0; i < all.size(); ++i)
    for (std::size_t j = i + 1; j < all.size(); ++j) assert(!overlap(all[i], all[j]));
  // Pin 1 lies top left in the file, so top left in the board frame too.
  assert(solids.mark.x < -1 && solids.mark.y > 1.5 && near(solids.mark.high, 1.75));

  // Pads under the package become terminals below it.
  const auto chip =
    eda::land(entry("chip", {pad("1", -0.9125, 0, 1.025, 1.4), pad("2", 0.9125, 0, 1.025, 1.4)},
                    Json::array({graphic("rect", "F.Fab", -1, -0.625, 1, 0.625)}), 0.5));
  const auto ends = body::generate(chip, 1.6);
  assert(ends.metal.size() == 2);
  for (const auto& item : ends.metal) {
    const auto b = boundsOf(item);
    assert(near(b.high, ends.package.low) && b.left >= -1 - 1e-9 && b.right <= 1 + 1e-9);
    assert(near(b.top, 0.625) && near(b.bottom, -0.625));
  }

  // Without a fabrication drawing the courtyard less its usual excess of 0.25 mm.
  // A list of one element needs Json::array, braces alone may copy it.
  const auto one = Json::array({pad("1", 0, 0, 1, 1)});
  const auto bare =
    eda::land(entry("bare", one, Json::array({graphic("rect", "F.CrtYd", -2, -1.5, 2, 1.5)}), 1));
  assert(near(bare.at("body").at("fab").at("width"), 3.5) &&
         near(bare.at("body").at("fab").at("height"), 2.5));
  const auto naked = eda::land(entry("naked", one, Json::array(), 1));
  assert(!naked.at("body").contains("fab") && near(body::generate(naked, 1.6).package.width, 1));
}

void checkThroughHole()
{
  // Axial resistor of the KiCad library: the lead lines on F.Fab are not part of the package.
  const auto axial =
    eda::land(entry("axial", {pad("1", 0, 0, 1.6, 1.6, 0.8), pad("2", 7.62, 0, 1.6, 1.6, 0.8)},
                    {graphic("line", "F.Fab", 0, 0, 0.66, 0), graphic("line", "F.Fab", 7.62, 0, 6.96, 0),
                     graphic("rect", "F.Fab", 0.66, -1.25, 6.96, 1.25)},
                    2.5));
  assert(near(axial.at("body").at("fab").at("width"), 6.3) &&
         near(axial.at("body").at("fab").at("x"), 3.81));
  const auto solids = body::generate(axial, 1.6);
  assert(solids.pins.size() == 2 && solids.metal.size() == 2);
  // Without surface pads the package rests on the board.
  assert(solids.package.low == 0);
  for (const auto& pin : solids.pins) {
    assert(near(pin.low, -2.6) && near(pin.diameter, 0.56) && pin.high > 0.5 && pin.high < 2);
  }
  // The bar runs from the pin to the side of the package on top of the pin.
  const auto bar = boundsOf(solids.metal[0]);
  assert(near(bar.right, 0.66) && bar.left < 0 && near(bar.low, solids.pins[0].high));

  // Pins below the package end at it. A thermal via, a ring pad and a bottom pad give no metal.
  auto pads = Json::array({pad("1", 0, 0, 1.7, 1.7, 1), pad("2", 0, 2.54, 1.7, 1.7, 1),
                           pad("3", 3, 0, 2, 2), pad("3", 3, 0, 0.6, 0.6, 0.3)});
  auto below = pad("4", -3, 0, 1, 1);
  below["layers"] = {"B.Cu"};
  pads.push_back(below);
  auto land = eda::land(entry("mixed", pads, Json::array({graphic("rect", "F.Fab", -4, -4, 4, 4)}), 3));
  // The slot and the ring pad as package land writes them.
  land["pads"].push_back(
    {{"number", "5"},
     {"x", 0},
     {"y", 2.54 * -1},
     {"diameter", 2.4},
     {"outline", {{"width", 1.4}, {"height", 2.4}, {"corner", 0.7}, {"rotation", 0}}},
     {"drill", 0.6},
     {"oblong", {{"length", 1.6}, {"rotation", 90}}}});
  land["pads"].push_back({{"number", "6"}, {"x", 2}, {"y", 2}, {"diameter", 1.5}, {"ring", true}});
  const auto mixed = body::generate(land, 1.6);
  assert(mixed.pins.size() == 2 && mixed.metal.size() == 2);
  for (const auto& pin : mixed.pins) assert(near(pin.high, mixed.package.low));
  const auto flat = boundsOf(mixed.metal[0]);  // terminal of pad 3
  assert(near(flat.low, 0) && near(flat.left, 2) && near(flat.right, 4));
  const auto& blade = mixed.metal[1];
  assert(near(blade.width, 1.42) && near(blade.depth, 0.42) && blade.rotation == 90 &&
         near(blade.low, -2.6));

  // The largest footprint stays within bounds.
  Json many = Json::array();
  for (int i = 0; i < 512; ++i)
    many.push_back(pad(std::to_string(i + 1), 0.5 * (i % 32) - 8, 0.5 * (i / 32) - 4, 0.3, 0.3));
  const auto grid = body::generate(
    eda::land(entry("bga", many, Json::array({graphic("rect", "F.Fab", -8.5, -4.5, 8, 4)}), 1.2)), 1.6);
  assert(grid.metal.size() == 512);
}

void checkSource()
{
  const auto land = eda::land(soic());
  const auto top = body::scad(land, {.x = 10, .y = 12, .rotation = 90}, 1.6);
  assert(top.contains(
    "translate([-1.95,1.905,0]) rotate([90,0,180]) linear_extrude(height=0.48,center=true)"));
  assert(top.starts_with("translate([10,12,1.6]) rotate([0,0,90]) {\n"));
  assert(!top.contains("mirror") && top.contains("color([0.92,0.91,0.80])"));
  const auto bottom = body::scad(land, {.x = 10, .y = 12, .rotation = 30, .bottom = true}, 1.6);
  assert(
    bottom.starts_with("translate([10,12,0]) rotate([0,0,30]) mirror([1,0,0]) mirror([0,0,1]) {\n"));
  auto flat = land;
  flat.erase("height");
  assert(body::scad(flat, {}, 1.6).empty());

  // The mesh replaces the generated body, faces in OpenSCAD order.
  auto own = soic();
  own.erase("height");
  own["mesh"] = box(-1, -2, 0, 1, 2, 1.5);
  own["mesh"]["color"] = {0.5, 0.25, 0};
  const auto meshed = eda::land(own);
  assert(meshed.at("mesh") == own.at("mesh") && meshed.at("height") == 1.5);
  const auto source = body::scad(meshed, {.x = 1, .y = 2}, 1.6);
  assert(source.contains("color([0.5,0.25,0])") && !source.contains("cube(") &&
         !source.contains("union()"));
  assert(near(polyhedronVolume(source), -12));
  // Separate shells become separate polyhedra, a cavity stays with its shell.
  own["mesh"] = joined(box(0, 0, 0, 1, 1, 1), box(0.5, 0, 0, 2, 1, 1));
  const auto two = body::scad(eda::land(own), {}, 1.6);
  assert(two.contains("union()") && near(polyhedronVolume(two), -1));
  assert(near(polyhedronVolume(two, two.find("polyhedron") + 1), -1.5));
  own["mesh"] = joined(box(0, 0, 0, 4, 4, 4), box(1, 1, 1, 2, 2, 2), true);
  const auto hollow = body::scad(eda::land(own), {}, 1.6);
  assert(!hollow.contains("union()") && near(polyhedronVolume(hollow), -63));
  // A declared height must cover the mesh.
  own["height"] = 3;
  assert(failure([&] { eda::land(own); }).contains("reaches 4 mm"));
  own["height"] = 5;
  assert(eda::land(own).at("height") == 5);
  own["mesh"]["faces"].erase(0);
  assert(failure([&] { eda::land(own); }).contains("library component 'soic'"));

  // Through the board expansion into the board source.
  const Json board{{"width", 30},
                   {"height", 20},
                   {"placements", Json::array({{{"name", "U1"},
                                                {"footprint", "soic"},
                                                {"land", land},
                                                {"nets", Json(std::vector<std::string>(8, "a"))},
                                                {"x", 10},
                                                {"y", 10},
                                                {"rotation", 180}}})}};
  const auto placed = scadagent::place(board);
  assert(placed.at("bodies") == body::scad(land, {.x = 10, .y = 10, .rotation = 180}, 1.6));
}

// A resolved board with custom placements, without a schematic.
Json placement(const std::string& name, const Json& land, double x, double y, double rotation = 0,
               const char *side = nullptr)
{
  Json result{{"name", name}, {"footprint", name},   {"land", land}, {"x", x},
              {"y", y},       {"rotation", rotation}};
  if (side) result["side"] = side;
  return result;
}

Json meshLand(const Json& mesh, const Json& pads = Json::array(), const Json& holes = Json::array())
{
  double top = 0;
  for (const auto& p : mesh.at("points")) top = std::max(top, p[2].get<double>());
  return {{"name", "mesh"}, {"pads", pads},
          {"holes", holes}, {"body", {{"x", 0}, {"y", 0}, {"width", 2}, {"height", 2}}},
          {"height", top},  {"mesh", mesh}};
}

Json checkBoard(const std::vector<Json>& placements, const Json& options = Json::object())
{
  return eda::mechanicalBoard(
    {{"width", 40}, {"height", 30}, {"thickness", 1.6}, {"placements", placements}}, options);
}

void checkCollisions()
{
  const auto cube = meshLand(box(-1, -1, 0, 1, 1, 1));
  // Two squares of side 2 turned by 45 degrees are diamonds with |x|+|y| <= sqrt(2). Moved apart by
  // (d,d) they touch at d = sqrt(2), while their bounding boxes overlap up to d = 2 sqrt(2).
  const auto diamonds = [&](double d) {
    return checkBoard({placement("A", cube, 10, 10, 45), placement("B", cube, 10 + d, 10 + d, 45)});
  };
  const auto apart = diamonds(std::numbers::sqrt2 + 0.01);
  assert(apart.at("violations").empty() && apart.at("valid") == true && apart.at("solid_valid") == true);
  assert(has(diamonds(std::numbers::sqrt2 - 0.01).at("violations"), "component_interference"));

  // The board separates the sides. The mesh is mirrored first and then turned.
  const auto right = meshLand(box(2, -0.5, 0, 3, 0.5, 1));
  const auto probe = meshLand(box(-0.4, -0.4, 0, 0.4, 0.4, 0.5));
  const auto meets = [&](const char *side, double rotation, double x, double y, const char *probeSide) {
    const auto result = checkBoard(
      {placement("A", right, 20, 15, rotation, side), placement("B", probe, x, y, 0, probeSide)});
    assert(result.at("solid_valid") == true);
    assert(!has(result.at("violations"), "component_board_interference"));
    return has(result.at("violations"), "component_interference");
  };
  assert(meets("top", 0, 22.5, 15, "top") && !meets("top", 0, 22.5, 15, "bottom"));
  assert(meets("bottom", 0, 17.5, 15, "bottom") && !meets("bottom", 0, 22.5, 15, "bottom"));
  assert(!meets("bottom", 0, 17.5, 15, "top"));
  assert(meets("bottom", 90, 20, 12.5, "bottom") && !meets("bottom", 90, 20, 17.5, "bottom"));
  assert(meets("top", 30, 20 + 2.5 * std::cos(std::numbers::pi / 6), 16.25, "top"));
  // The leads are where the preview draws them, on all four sides of a package.
  const auto cross = eda::land(entry(
    "cross",
    {pad("1", -3, 0, 2, 0.6), pad("2", 0, 3, 0.6, 2), pad("3", 3, 0, 2, 0.6), pad("4", 0, -3, 0.6, 2)},
    Json::array({graphic("rect", "F.Fab", -2, -2, 2, 2)}), 1.5));
  const auto speck = meshLand(box(-0.1, -0.1, 0, 0.1, 0.1, 0.1));
  const auto touches = [&](double x, double y) {
    return has(checkBoard({placement("U1", cross, 20, 15), placement("B", speck, 20 + x, 15 + y)})
                 .at("violations"),
               "component_interference");
  };
  assert(touches(-3.2, 0) && touches(0, 3.2) && touches(3.2, 0) && touches(0, -3.2));
  assert(!touches(-3.2, 0.6) && !touches(0.6, 3.2) && !touches(4.4, 0) && !touches(0, -4.4));
  assert(failure([&] { checkBoard({placement("A", cube, 5, 5, 0, "left")}); }).contains("side"));
  auto none = cube;
  none.erase("mesh");
  none.erase("height");
  assert(failure([&] { checkBoard({placement("U7", none, 5, 5)}); }).contains("U7"));
}

void checkHoles()
{
  const Json pads =
    Json::array({{{"number", "1"}, {"x", -3}, {"y", 0}, {"diameter", 2}, {"drill", 1.0}},
                 {{"number", "2"},
                  {"x", 3},
                  {"y", 0},
                  {"diameter", 3},
                  {"outline", {{"width", 3}, {"height", 2}, {"corner", 1}, {"rotation", 0}}},
                  {"drill", 1.0},
                  {"oblong", {{"length", 2.0}, {"rotation", 0}}}}});
  const Json holes = Json::array({{{"x", 0}, {"y", 3}, {"diameter", 2.0}}});
  // A part above the board with no pins: the volume is board - holes + part.
  const auto land = meshLand(box(-1, -1, 0.5, 1, 1, 1.5), pads, holes);
  const auto result = checkBoard({placement("J1", land, 20, 15)}, {{"stepRoundtrip", true}});
  assert(result.at("valid") == true && result.at("step_roundtrip").at("imported_valid") == true);
  assert(result.at("components_checked") == 1 && result.at("drills").size() == 3);
  const double pi = std::numbers::pi;
  const double removed = 1.6 * (pi * 0.25 + (pi * 0.25 + 1.0) + pi);
  assert(near(result.at("step_roundtrip").at("volume_mm3"), 40 * 30 * 1.6 - removed + 4, 1e-5));
  assert(result.at("drills")[0].at("owner") == "J1.pin1" && !result.at("drills")[0].contains("oblong"));
  assert(result.at("drills")[1].at("oblong").at("length") == 2.0);
  assert(result.at("drills")[2].at("owner") == "J1.hole1");
  assert(result.at("geometry_scope").get<std::string>().contains("custom"));

  // On the bottom the holes are mirrored, the slot keeps its place under its pad.
  const auto turned = checkBoard({placement("J1", land, 20, 15, 90, "bottom")});
  const auto& drills = turned.at("drills");
  assert(near(drills[0].at("x"), 20) && near(drills[0].at("y"), 18));
  assert(near(drills[1].at("x"), 20) && near(drills[1].at("y"), 12));
  assert(near(drills[2].at("x"), 17) && near(drills[2].at("y"), 15));
  assert(turned.at("violations").empty());

  // A via or mounting hole under a part is a conflict, its own holes are not.
  const auto covered = checkBoard({placement("J1", land, 20, 15)},
                                  {{"mountingHoles", {{{"x", 20.5}, {"y", 15}, {"diameter", 0.5}}}}});
  assert(covered.at("violations").empty());  // the mesh leaves 0.5 mm below it
  const auto low = meshLand(box(-1, -1, 0, 1, 1, 1), pads, holes);
  const auto hit = checkBoard({placement("J1", low, 20, 15)},
                              {{"mountingHoles", {{{"x", 20.5}, {"y", 15}, {"diameter", 0.5}}}}});
  assert(hit.at("violations").size() == 1 && has(hit.at("violations"), "drill_component_interference"));
  // A generated package keeps that area free although it stands on a small gap.
  const auto generated = eda::land(soic());
  const auto under = checkBoard({placement("U1", generated, 20, 15)},
                                {{"mountingHoles", {{{"x", 20}, {"y", 15}, {"diameter", 1}}}}});
  assert(has(under.at("violations"), "drill_component_interference"));

  // A pin in a hole is free, a mesh that reaches into the laminate is not.
  const auto pin = meshLand(box(-3.3, -0.3, -3, -2.7, 0.3, 1), pads, holes);
  assert(checkBoard({placement("J1", pin, 20, 15)}).at("violations").empty());
  const auto wide = meshLand(box(-3.8, -0.8, -3, -2.2, 0.8, 1), pads, holes);
  assert(
    has(checkBoard({placement("J1", wide, 20, 15)}).at("violations"), "component_board_interference"));
  // The pin stands 1.4 mm below the board and meets a part there, also from the other side.
  const auto deep =
    checkBoard({placement("J1", pin, 20, 15),
                placement("U2", meshLand(box(-0.5, -0.5, 0, 0.5, 0.5, 2)), 17, 15, 0, "bottom")});
  assert(has(deep.at("violations"), "component_interference"));

  // Catalog footprints on the bottom are mirrored and hang below the board.
  const Json dip{{"name", "IC1"}, {"footprint", "DIP_8"}, {"x", 20}, {"y", 15}, {"side", "bottom"}};
  const auto below = checkBoard({dip});
  assert(below.at("valid") == true && near(below.at("drills")[0].at("x"), 23.81) &&
         near(below.at("drills")[0].at("y"), 11.19));
  const Json above{{"name", "IC2"}, {"footprint", "CHIP_0805"}, {"x", 20}, {"y", 15}};
  assert(checkBoard({dip, above}).at("violations").empty());
  auto same = above;
  same["side"] = "bottom";
  assert(has(checkBoard({dip, same}).at("violations"), "component_interference"));
}

void checkProject()
{
  const auto input = [] {
    std::ifstream file(scadagent::fs::path(__FILE__).parent_path().parent_path() / "examples" /
                       "eda-create.json");
    return Json::parse(file);
  }();
  auto design = input.at("design");
  design["library"] = Json::array({soic()});
  design["parts"].push_back({{"id", "u1"},
                             {"sheet", "main"},
                             {"name", "U1"},
                             {"type", "U"},
                             {"component", "soic"},
                             {"excludeFromSim", true},
                             {"noConnect", {"1", "2", "3", "4", "5", "6", "7", "8"}}});
  design["board"]["placements"].push_back({{"id", "pu"}, {"part", "u1"}, {"x", 20}, {"y", 24}});
  const auto project =
    eda::project({{"action", "create"}, {"id", "bodies"}, {"design", design}}).at("project");
  const auto result = eda::mechanical({{"project", project}, {"stepRoundtrip", true}});
  assert(result.at("valid") == true && result.at("components_checked") == 4);
  assert(result.at("step_roundtrip").at("imported_valid") == true);
  // Package and eight leads, three catalog parts and the board.
  assert(result.at("step_roundtrip").at("solid_count") == 13);
  const auto inside = eda::mechanical({{"project", project}, {"housing", Json::object()}});
  assert(inside.at("valid") == true);
  const auto scad =
    eda::execute({{"action", "pcb"}, {"project", project}}).at("scad").get<std::string>();
  assert(scad.contains("translate([20,24,1.6]) rotate([0,0,0]) {"));
}

// A body with a nose that hangs under the board surface, past the board edge when placed at x = 4.
Json midMount()
{
  return joined(box(-8, -2, 0, 3, 2, 1), box(-8, -2, -2.5, -4.5, 2, 0));
}

// A library part without a courtyard: two pads at +-2 mm and a mesh.
Json meshPart(const Json& mesh, Json pads = {})
{
  if (pads.is_null()) pads = Json::array({pad("1", -2, 0, 1, 1), pad("2", 2, 0, 1, 1)});
  auto own = entry("part", pads, Json::array(), 1);
  own.erase("height");
  own["mesh"] = mesh;
  return eda::land(own);
}

Json overhanging(Json part)
{
  part["overhang"] = true;
  return part;
}

// A 40 x 30 board with these parts, each pad on a net of its own.
Json roomBoard(const std::vector<Json>& parts)
{
  Json list = Json::array();
  for (auto part : parts) {
    Json nets = Json::array();
    for (std::size_t i = 0; i < part.at("land").at("pads").size(); ++i)
      nets.push_back(part.at("name").get<std::string>() + std::to_string(i));
    part["nets"] = std::move(nets);
    list.push_back(std::move(part));
  }
  return {{"width", 40}, {"height", 30}, {"layers", 2}, {"placements", std::move(list)}};
}

Json drc(const std::vector<Json>& parts)
{
  return scadagent::place(roomBoard(parts));
}

Json caseCheck(const std::vector<Json>& parts, const Json& housing = Json::object())
{
  return eda::enclosure({{"board", roomBoard(parts)}, {"housing", housing}});
}

// The part is the courtyard together with its body, also where that is larger.
void checkRoom()
{
  // Wider than the board.
  const auto wide = meshPart(box(-25, -1, 0, 25, 1, 1));
  assert(has(drc({placement("J1", wide, 20, 15)}).at("violations"), "body_out_of_bounds"));
  assert(has(caseCheck({placement("J1", wide, 20, 15)}).at("violations"), "component_outside_board"));
  const auto both = caseCheck({overhanging(placement("J1", wide, 20, 15))});
  assert(both.at("valid") == true &&
         both.at("constraint_preview").at("openings")[0].at("walls") == Json({"left", "right"}));

  // One sided: past the left edge at x = 4.
  const auto side = meshPart(box(-8, -2, 0, 3, 2, 2));
  assert(has(drc({placement("J1", side, 4, 15)}).at("violations"), "body_out_of_bounds"));
  assert(has(caseCheck({placement("J1", side, 4, 15)}).at("violations"), "component_outside_board"));
  assert(drc({overhanging(placement("J1", side, 4, 15))}).at("valid") == true);
  const auto opened = caseCheck({overhanging(placement("J1", side, 4, 15))});
  assert(opened.at("valid") == true);
  const auto& opening = opened.at("constraint_preview").at("openings")[0];
  assert(opening.at("walls") == Json::array({"left"}));
  // Housing coordinates: the board starts 3 mm inside and lies on 5 mm of floor and standoff.
  assert(near(opening.at("x")[0], -0.01) && near(opening.at("x")[1], 3 + 7 + 1));
  assert(near(opening.at("y")[0], 3 + 13 - 1) && near(opening.at("y")[1], 3 + 17 + 1));
  assert(near(opening.at("z")[0], 5 + 1.6 - 1) && near(opening.at("z")[1], 5 + 1.6 + 2 + 1));
  // Turned and on the bottom the same material is somewhere else.
  assert(has(drc({placement("J1", side, 20, 4, 90)}).at("violations"), "body_out_of_bounds"));
  assert(drc({placement("J1", side, 4, 15, 0, "bottom")}).at("valid") == true);

  // Two parts 10 mm wide, 5 mm apart.
  const auto broad = meshPart(box(-5, -1, 0, 5, 1, 1));
  const std::vector<Json> pair{placement("A", broad, 15, 15), placement("B", broad, 20, 15)};
  assert(has(drc(pair).at("violations"), "body_collision"));
  assert(drc({pair[0], placement("B", broad, 26, 15)}).at("valid") == true);

  // A 1 mm peg through an unplated hole of 2 mm reaches 4.4 mm below the board.
  const auto peg = meshPart(
    joined(box(-1, -1, 0, 1, 1, 1), box(-0.5, -0.5, -6, 0.5, 0.5, 0)),
    Json::array({pad("1", -3, 0, 1, 1), pad("2", 3, 0, 1, 1), pad("", 0, 0, 2, 2, 2, "np_thru_hole")}));
  assert(near(body::occupied(peg, 1.6).below, 4.4));
  const auto low = caseCheck({placement("J1", peg, 20, 15)}, {{"standoff_height", 3}});
  assert(low.at("violations").size() == 1 &&
         low.at("violations")[0].at("type") == "component_standoff_clearance" &&
         near(low.at("violations")[0].at("required"), 5.4));
  const auto fits = caseCheck({placement("J1", peg, 20, 15)});
  assert(fits.at("valid") == true && near(fits.at("board_offset").at("z"), 2 + 5.4));
  // On the bottom the peg stands above the board, and the case grows there.
  const auto above = caseCheck({placement("J1", peg, 20, 15, 0, "bottom")});
  assert(above.at("valid") == true &&
         near(above.at("constraint_preview").at("max_component_body_z"), 4.4));
  const auto shallow =
    caseCheck({placement("J1", peg, 20, 15, 0, "bottom")}, {{"depth", 13}, {"standoff_height", 3}});
  assert(has(shallow.at("violations"), "component_height_clearance"));

  // Past the edge the opening follows material that reaches under the board surface, not pins on it.
  const auto mid = meshPart(midMount());
  const auto sunk = caseCheck({overhanging(placement("J1", mid, 4, 15))});
  const auto offset = sunk.at("board_offset").at("z").get<double>();
  assert(near(sunk.at("constraint_preview").at("openings")[0].at("z")[0], offset + 1.6 - 2.5 - 1));
  const auto flipped = caseCheck({overhanging(placement("J1", mid, 4, 15, 180, "bottom"))});
  assert(near(flipped.at("constraint_preview").at("openings")[0].at("z")[1],
              flipped.at("board_offset").at("z").get<double>() + 2.5 + 1));
  const auto pinned = meshPart(joined(box(-8, -2, 0, 3, 2, 2), box(1, -0.2, -3, 1.4, 0.2, 0)));
  const auto kept = caseCheck({overhanging(placement("J1", pinned, 4, 15))});
  assert(near(kept.at("constraint_preview").at("openings")[0].at("z")[0],
              kept.at("board_offset").at("z").get<double>() + 1.6 - 1));

  // A generated body counts too: a package drawing or leads past the courtyard.
  const auto small = graphic("rect", "F.CrtYd", -2, -2, 2, 2);
  const Json ends = Json::array({pad("1", -1, 0, 1, 1), pad("2", 1, 0, 1, 1)});
  const auto long_ =
    eda::land(entry("long", ends, Json::array({small, graphic("rect", "F.Fab", -6, -1, 6, 1)}), 2));
  assert(has(drc({placement("J1", long_, 4, 15)}).at("violations"), "body_out_of_bounds"));
  const auto legs =
    eda::land(entry("legs", Json::array({pad("1", -4, 0, 2, 1), pad("2", 4, 0, 2, 1)}),
                    Json::array({small, graphic("rect", "F.Fab", -1.5, -1.5, 1.5, 1.5)}), 2));
  assert(has(drc({placement("A", legs, 10, 15), placement("B", legs, 17, 15)}).at("violations"),
             "body_collision"));
  assert(drc({placement("A", legs, 10, 15), placement("B", legs, 21, 15)}).at("valid") == true);
  // A courtyard around everything keeps its numbers.
  const auto usual = eda::land(soic());
  const auto room = body::occupied(usual, 1.6);
  assert(room.x == usual.at("body").at("x") && room.width == usual.at("body").at("width") &&
         room.height == usual.at("body").at("height") && room.below == 0);

  // Generated pins reach 1 mm below the board.
  const auto pins =
    eda::land(entry("pins", Json::array({pad("1", -2, 0, 1.6, 1.6, 0.8), pad("2", 2, 0, 1.6, 1.6, 0.8)}),
                    Json::array({graphic("rect", "F.CrtYd", -4, -2, 4, 2)}), 2));
  const auto tight = caseCheck({placement("J1", pins, 20, 15)}, {{"standoff_height", 1.5}});
  assert(tight.at("violations").size() == 1 && near(tight.at("violations")[0].at("required"), 2));
  assert(caseCheck({placement("J1", pins, 20, 15)}, {{"standoff_height", 2}}).at("valid") == true);
  assert(near(caseCheck({placement("J1", pins, 20, 15)}).at("board_offset").at("z"), 5));
}

// `mechanical` cuts the same wall openings as the case, so both agree.
void checkOpenings()
{
  const auto check = [](const Json& part, const Json& housing = Json::object()) {
    return eda::mechanicalBoard(roomBoard({part}), {{"housing", housing}});
  };
  const auto agree = [&](const Json& part) {
    assert(caseCheck({part}).at("valid") == true);
    const auto result = check(part);
    assert(result.at("violations").empty() && result.at("valid") == true &&
           result.at("solid_valid") == true);
  };
  const auto side = meshPart(box(-8, -2, 0, 3, 2, 2));
  agree(overhanging(placement("J1", side, 4, 15)));
  agree(overhanging(placement("J1", side, 4, 15, 180, "bottom")));
  assert(caseCheck({overhanging(placement("J1", side, 4, 15, 180, "bottom"))})
           .at("constraint_preview")
           .at("openings")
           .size() == 1);
  agree(overhanging(placement("J1", side, 36, 15, 180)));
  agree(overhanging(placement("J1", meshPart(box(-25, -1, 0, 25, 1, 1)), 20, 15)));
  agree(overhanging(placement("J1", meshPart(midMount()), 4, 15)));
  agree(overhanging(placement("J1", meshPart(midMount()), 4, 15, 180, "bottom")));
  // A catalog part past the edge.
  auto header = placement("H1", {{"pads", Json::array({1, 2})}}, 1, 15);
  header["footprint"] = "HEADER_2";
  header.erase("land");
  header["overhang"] = true;
  const Json headers{{"width", 40}, {"height", 30}, {"placements", Json::array({header})}};
  const auto cut = eda::enclosure({{"board", headers}, {"housing", Json::object()}});
  assert(cut.at("valid") == true && cut.at("constraint_preview").at("openings").size() == 1);
  assert(eda::mechanicalBoard(headers, {{"housing", Json::object()}}).at("violations").empty());

  // The openings end at the floor and at the lid.
  const auto tall = overhanging(placement("J1", meshPart(box(-8, -2, 0, 3, 2, 8)), 4, 15));
  assert(check(tall).at("violations").empty());
  assert(has(caseCheck({tall}, {{"depth", 14}}).at("violations"), "component_height_clearance"));
  assert(has(check(tall, {{"depth", 14}}).at("violations"), "component_housing_interference"));
  const auto hanging =
    overhanging(placement("J1", meshPart(box(-8, -2, 0, 3, 2, 4)), 4, 15, 180, "bottom"));
  assert(check(hanging).at("violations").empty());
  assert(
    has(check(hanging, {{"standoff_height", 3}}).at("violations"), "component_housing_interference"));
}

std::string asciiStl(const Json& mesh)
{
  std::ostringstream out;
  out << "solid part\n";
  for (const auto& face : mesh.at("faces")) {
    out << "facet normal 0 0 0\n outer loop\n";
    for (const auto& index : face) {
      const auto& p = mesh.at("points").at(index.get<std::size_t>());
      out << "  vertex " << p[0] << " " << p[1] << " " << p[2] << "\n";
    }
    out << " endloop\nendfacet\n";
  }
  out << "endsolid part\n";
  return out.str();
}

std::string binaryStl(const Json& mesh)
{
  std::string out(80, ' ');
  const auto count = static_cast<std::uint32_t>(mesh.at("faces").size());
  out.append(reinterpret_cast<const char *>(&count), 4);
  for (const auto& face : mesh.at("faces")) {
    out.append(12, '\0');
    for (const auto& index : face)
      for (const auto& value : mesh.at("points").at(index.get<std::size_t>())) {
        const auto single = value.get<float>();
        out.append(reinterpret_cast<const char *>(&single), 4);
      }
    out.append(2, '\0');
  }
  return out;
}

void checkImport()
{
  const auto cube = box(1, 0, 0, 3, 1, 1);
  const auto read = [&](const Json& extra, const std::string& file, const char *name = "part.stl") {
    Json request{{"action", "body"}, {"modelPath", name}};
    if (!extra.is_null()) request.update(extra);
    return eda::modelMesh(request, file);
  };
  const auto bounds = [](const Json& result, const std::array<double, 6>& expected) {
    const auto& b = result.at("bounds");
    for (const std::size_t i : {0uz, 1uz, 2uz})
      assert(near(b.at("min")[i], expected.at(i), 1e-5) &&
             near(b.at("max")[i], expected.at(i + 3), 1e-5));
  };
  for (const auto& file : {asciiStl(cube), binaryStl(cube)}) {
    const auto plain = read(Json::object(), file);
    assert(plain.at("points") == 8 && plain.at("faces") == 12 && plain.at("height") == 1);
    bounds(plain, {1, 0, 0, 3, 1, 1});
    body::checkMesh(plain.at("mesh"), "imported");
  }
  // KiCad turns clockwise about each axis, after scaling and before the offset.
  bounds(read({{"rotation", {0, 0, 90}}}, asciiStl(cube)), {0, -3, 0, 1, -1, 1});
  bounds(read({{"rotation", {90, 0, 0}}}, asciiStl(cube)), {1, 0, -1, 3, 1, 0});
  bounds(read({{"rotation", {0, 90, 0}}}, asciiStl(cube)), {-1, 0, 1, 0, 1, 3});
  bounds(read({{"rotation", {90, 0, 90}}}, asciiStl(cube)), {0, -3, -1, 1, -1, 0});
  bounds(
    read({{"scale", {2, 3, 4}}, {"offset", {10, 20, 30}}, {"rotation", {0, 0, 90}}}, asciiStl(cube)),
    {10, 14, 30, 13, 18, 34});
  // A negative scale mirrors, the faces still point outwards.
  const auto mirrored = read({{"scale", {-1, 1, 1}}, {"color", {1, 0, 0}}}, asciiStl(cube));
  bounds(mirrored, {-3, 0, 0, -1, 1, 1});
  double signedVolume = 0;
  for (const auto& face : mirrored.at("mesh").at("faces")) {
    std::array<std::array<double, 3>, 3> p{};
    for (const std::size_t i : {0uz, 1uz, 2uz})
      p.at(i) = mirrored.at("mesh").at("points").at(face[i].get<std::size_t>());
    signedVolume += p[0][0] * (p[1][1] * p[2][2] - p[1][2] * p[2][1]) +
                    p[0][1] * (p[1][2] * p[2][0] - p[1][0] * p[2][2]) +
                    p[0][2] * (p[1][0] * p[2][1] - p[1][1] * p[2][0]);
  }
  assert(near(signedVolume / 6, 2));
  assert(mirrored.at("mesh").at("color") == Json({1, 0, 0}));

  // The footprint names its model. The entry with the same file name wins.
  auto part = soic().at("component");
  part["land"]["extra"] = Json::array(
    {"(model \"${KICAD9_3DMODEL_DIR}/a.3dshapes/other.step\" (offset (xyz 7 7 7)))",
     "(model \"${KICAD9_3DMODEL_DIR}/a.3dshapes/Part.step\" (offset (xyz 0 0 2)) (scale (xyz 1 1 2)) "
     "(rotate (xyz 0 0 -90)))"});
  bounds(read({{"component", part}}, asciiStl(cube)), {-1, 1, 2, 0, 3, 4});
  bounds(read({{"component", part}, {"offset", {0, 0, 0}}}, asciiStl(cube)), {-1, 1, 0, 0, 3, 2});

  const auto refused = [&](const Json& extra, const std::string& file, const char *name = "part.stl") {
    return failure([&] { read(extra, file, name); });
  };
  auto open = cube;
  open["faces"].erase(0);
  assert(refused({}, asciiStl(open)).contains("not closed"));
  assert(refused({}, "solid x\nendsolid").contains("triangle"));
  // A huge coordinate is refused before it is turned into an integer.
  auto huge = cube;
  huge["points"][0][0] = 1e38;
  for (const auto& file : {asciiStl(huge), binaryStl(huge)})
    assert(refused({}, file).contains("from its origin"));
  assert(refused({}, "garbage").contains("neither"));
  assert(refused({}, "x", "part.wrl").contains(".step"));
  assert(refused({}, "x", "part.obj").contains(".stl"));
  assert(refused({{"tolerance", 5}}, asciiStl(cube)).contains("tolerance"));
  assert(refused({{"scale", {0, 1, 1}}}, asciiStl(cube)).contains("scale"));
  assert(refused({{"angle", 1}}, asciiStl(cube)).contains("angle"));

  if (!eda::mechanical({{"action", "status"}}).at("available").get<bool>()) {
    assert(refused({}, "ISO-10303-21;", "part.step").contains("OpenCASCADE"));
    return;
  }
  assert(refused({}, "not a step file", "part.step").contains("STEP"));
  // STEP of our own exporter: a drilled board and a mesh part come back closed, with the same size.
  const Json pads = Json::array({{{"number", "1"}, {"x", 0}, {"y", 0}, {"diameter", 3}, {"drill", 2}}});
  const auto exported = checkBoard({placement("J1", meshLand(box(2, 2, 0, 4, 4, 5), pads), 20, 15)},
                                   {{"stepRoundtrip", true}});
  const auto step = read(Json::object(), exported.at("step").get<std::string>(), "board.step");
  bounds(step, {0, 0, 0, 40, 30, 6.6});
  assert(step.at("warnings").empty() && step.at("faces").get<int>() > 30);
  const auto mesh = body::checkMesh(step.at("mesh"), "step");
  const auto shells = body::shells(mesh);
  assert(shells.size() == 2);
  const double board = 40 * 30 * 1.6 - std::numbers::pi * 1.6;
  assert(near(shells[0].volume + shells[1].volume, board + 20, 0.3));
}

void checkSession()
{
  using scadagent::fs::path;
  const path root =
    scadagent::fs::temp_directory_path() /
    ("agent-bodies-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  assert(scadagent::fs::create_directory(root));
  scadagent::Session session(root, {});
  std::ofstream(root / "part.STL", std::ios::binary) << binaryStl(box(0, 0, 0, 1, 1, 1));
  const auto result =
    session.call("component", {{"action", "body"}, {"modelPath", "part.STL"}, {"output", "part.json"}});
  assert(result.at("faces") == 12 && result.at("output") == "part.json" && !result.contains("mesh"));
  std::ifstream saved(root / "part.json");
  assert(body::checkMesh(Json::parse(saved), "saved").faces.size() == 12);
  for (const auto *outside : {"../part.STL", "sub/part.STL", "part.json"})
    assert(!failure([&] {
              session.call("component", {{"action", "body"}, {"modelPath", outside}});
            }).empty());
  saved.close();
  scadagent::fs::remove_all(root);
}
}  // namespace

int main()
{
  checkMeshes();
  checkGenerated();
  checkThroughHole();
  checkSource();
  checkRoom();
  checkImport();
  checkSession();
  if (eda::mechanical({{"action", "status"}}).at("available").get<bool>()) {
    checkCollisions();
    checkHoles();
    checkProject();
    checkOpenings();
  }
  return 0;
}
