// KiCad pads of every kind as board copper. The expected geometry of the probes was read from KiCad 10
// (pcbnew TransformShapeToPolygon and GetEffectiveHoleShape).
#include "agent.h"
#include "component/component.h"
#include "eda/land.h"
#include "pads/pads.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <exception>
#include <functional>
#include <limits>
#include <numbers>
#include <string>
#include <vector>

namespace {
using scadagent::Json;
using scadagent::Point;
namespace component = scadagent::component;
namespace eda = scadagent::eda;
namespace pads = scadagent::pads;

bool near(double a, double b, double tolerance = 1e-6)
{
  return std::abs(a - b) <= tolerance;
}

std::string failure(const std::function<void()>& action)
{
  try {
    action();
  } catch (const std::exception& error) {
    return error.what();
  }
  return {};
}

// A library entry with the pads of a .kicad_mod file.
Json entry(const std::string& text)
{
  auto part = component::execute({{"action", "template"}, {"kind", "blank"}}).at("component");
  part["land"] =
    component::parseFootprint("(footprint \"T\" (version 20240108) (layer \"F.Cu\") " + text + ")");
  return {{"id", "t"}, {"component", part}};
}

Json land(const std::string& text)
{
  return eda::land(entry(text));
}
std::string refusal(const std::string& text)
{
  const auto part = entry(text);
  return failure([&] { eda::land(part); });
}

// The only pad of a footprint.
Json one(const std::string& text)
{
  const auto result = land(text);
  assert(result.at("pads").size() == 1);
  return result.at("pads")[0];
}

std::string custom(const std::string& primitives, const std::string& at = "0 0",
                   const std::string& size = "0.2 0.2", const std::string& anchor = "circle")
{
  return "(pad \"1\" smd custom (at " + at + ") (size " + size +
         ") (layers \"F.Cu\") (options (clearance outline) (anchor " + anchor + ")) (primitives " +
         primitives + "))";
}

std::vector<pads::Shape> copper(const Json& pad)
{
  return pads::shapes(pads::outline(pad));
}
double gap(const std::vector<pads::Shape>& shapes, Point p)
{
  return pads::gap(shapes, {{.points = {p}, .radius = 0}});
}

// left, bottom, right, top
std::vector<double> bounds(const Json& pad)
{
  std::vector<double> box{1e9, 1e9, -1e9, -1e9};
  for (const auto& shape : copper(pad))
    for (const auto& p : shape.points) {
      box[0] = std::min(box[0], p[0] - shape.radius);
      box[1] = std::min(box[1], p[1] - shape.radius);
      box[2] = std::max(box[2], p[0] + shape.radius);
      box[3] = std::max(box[3], p[1] + shape.radius);
    }
  return box;
}
bool boxed(const Json& pad, double left, double bottom, double right, double top, double tolerance)
{
  const auto box = bounds(pad);
  return near(box[0], left, tolerance) && near(box[1], bottom, tolerance) &&
         near(box[2], right, tolerance) && near(box[3], top, tolerance);
}

// A single polygon with exactly these corners, relative to the pad.
bool polygon(const Json& pad, const std::vector<Point>& corners, double tolerance)
{
  const auto& shapes = pad.at("outline").at("shapes");
  if (shapes.size() != 1 || shapes[0].at("radius") != 0 ||
      shapes[0].at("points").size() != corners.size())
    return false;
  return std::ranges::all_of(corners, [&](Point corner) {
    return std::ranges::any_of(shapes[0].at("points"), [&](const Json& p) {
      return near(p[0].get<double>(), corner[0], tolerance) &&
             near(p[1].get<double>(), corner[1], tolerance);
    });
  });
}

// Signed distances to exact copper, negative inside.
using Distance = std::function<double(Point)>;
double segment(Point p, Point a, Point b)
{
  return scadagent::segmentDistance(p, p, a, b);
}
Distance disc(Point c, double r)
{
  return [=](Point p) { return std::hypot(p[0] - c[0], p[1] - c[1]) - r; };
}
Distance capsule(Point a, Point b, double r)
{
  return [=](Point p) { return segment(p, a, b) - r; };
}
// Arc from `from` to `to` degrees, counterclockwise.
Distance arc(Point c, double radius, double from, double to, double half)
{
  const double degree = std::numbers::pi / 180;
  return [=](Point p) {
    double angle = std::fmod(std::atan2(p[1] - c[1], p[0] - c[0]) / degree - from, 360);
    if (angle < 0) angle += 360;
    if (angle <= to - from) return std::abs(std::hypot(p[0] - c[0], p[1] - c[1]) - radius) - half;
    const auto end = [&](double at) {
      return std::hypot(p[0] - c[0] - radius * std::cos(at * degree),
                        p[1] - c[1] - radius * std::sin(at * degree));
    };
    return std::min(end(from), end(to)) - half;
  };
}
// Even-odd polygon, also with a keyhole.
Distance area(std::vector<Point> corners, double half = 0)
{
  return [=](Point p) {
    double distance = std::numeric_limits<double>::infinity();
    bool inside = false;
    for (std::size_t i = 0; i < corners.size(); ++i) {
      const Point a = corners[i], b = corners[(i + 1) % corners.size()];
      distance = std::min(distance, segment(p, a, b));
      if ((a[1] > p[1]) != (b[1] > p[1]) && p[0] < a[0] + (b[0] - a[0]) * (p[1] - a[1]) / (b[1] - a[1]))
        inside = !inside;
    }
    return (inside ? -distance : distance) - half;
  };
}
Distance any(std::vector<Distance> parts)
{
  return [=](Point p) {
    double distance = std::numeric_limits<double>::infinity();
    for (const auto& part : parts) distance = std::min(distance, part(p));
    return distance;
  };
}

// Near the boundary: all true copper is covered, and nothing farther than 5 um outside of it.
bool matches(const Json& pad, const Distance& exact, Point low, Point high)
{
  const auto shapes = copper(pad);
  const Point at{pad.at("x").get<double>(), pad.at("y").get<double>()};
  std::size_t checked = 0;
  for (double x = low[0] + 0.00131; x < high[0]; x += 0.0173)
    for (double y = low[1] + 0.00077; y < high[1]; y += 0.0191) {
      const double distance = exact({x, y});
      if (std::abs(distance) > 0.02) continue;
      ++checked;
      const double own = gap(shapes, {at[0] + x, at[1] + y});
      if ((distance < -2e-6 && own > 1e-9) || (own <= 0 && distance > 0.005 + 2e-6)) return false;
    }
  return checked > 100;
}

void checkSimple()
{
  // Supported before: the four numbers, unchanged.
  const auto result = land(
    "(pad \"1\" smd roundrect (at -1 0.5 30) (size 1 1.6) (layers \"F.Cu\") (roundrect_rratio 0.25))"
    "(pad \"2\" thru_hole oval (at 2 0 90) (size 1.6 2.4) (drill 0.8) (layers \"*.Cu\"))"
    "(pad \"\" np_thru_hole circle (at 0 -3) (size 1.2 1.2) (drill 1.2) (layers \"*.Cu\"))"
    "(pad \"\" smd rect (at 0 0) (size 1 1) (layers \"F.Paste\"))");
  const double enclosing = std::hypot(0.5, 1.1) + 0.5;
  const Json expected = {
    {{"number", "1"},
     {"x", -1.0},
     {"y", -0.5},
     {"diameter", result.at("pads")[0].at("diameter")},
     {"outline", {{"width", 1.0}, {"height", 1.6}, {"corner", 0.25}, {"rotation", 30.0}}}},
    {{"number", "2"},
     {"x", 2.0},
     {"y", -0.0},
     {"diameter", 2.4},
     {"outline", {{"width", 2.4}, {"height", 1.6}, {"corner", 0.8}, {"rotation", 0.0}}},
     {"drill", 0.8}}};
  assert(result.at("pads") == expected);
  assert(near(result.at("pads")[0].at("diameter").get<double>(), enclosing));
  assert(result.at("holes") == Json({{{"x", 0.0}, {"y", 3.0}, {"diameter", 1.2}}}));

  // Custom pads of one disc, rectangle or slot shape use them too.
  const auto round =
    one(custom("(gr_circle (center 0 0) (end 0.5 0) (width 0) (fill yes))", "1 2", "0.5 0.5"));
  assert(!round.contains("outline") && round.at("diameter") == 1.0 && round.at("y") == -2.0);
  const auto box =
    one(custom("(gr_poly (pts (xy -1 -0.5) (xy 1 -0.5) (xy 1 0.5) (xy -1 0.5)) (width 0)"
               " (fill yes))",
               "0 0 30"));
  assert(box.at("outline") ==
         Json({{"width", 2.0}, {"height", 1.0}, {"corner", 0.0}, {"rotation", 30.0}}));
  const auto slot = one(custom("(gr_line (start -1 0) (end 1 0) (width 0.6))", "0 0 90"));
  assert(
    slot.at("outline") == Json({{"width", 2.6}, {"height", 0.6}, {"corner", 0.3}, {"rotation", 90.0}}) ||
    slot.at("outline") == Json({{"width", 0.6}, {"height", 2.6}, {"corner", 0.3}, {"rotation", 0.0}}));
  const auto anchor = one(custom("", "0 0", "1 2", "rect"));
  assert(anchor.at("outline") ==
         Json({{"width", 1.0}, {"height", 2.0}, {"corner", 0.0}, {"rotation", 0.0}}));
  // The package body of the library entry goes on with the land.
  auto part = entry("(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\"))");
  assert(!eda::land(part).contains("mesh"));
  part["mesh"] = {{"points", {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}},
                  {"faces", {{0, 2, 1}, {0, 1, 3}, {1, 2, 3}, {0, 3, 2}}}};
  assert(eda::land(part).at("mesh") == part.at("mesh"));

  // A primitive without copper adds nothing.
  assert(one(custom("(gr_bbox (start -3 -3) (end 3 3))", "0 0", "1 1")).at("diameter") == 1.0);
}

void checkTrapezoid()
{
  // rect_delta (a b): the first widens the left edge, the second the bottom edge.
  const auto left =
    one("(pad \"1\" smd trapezoid (at 0 0) (size 2 1) (rect_delta 0.4 0) (layers \"F.Cu\"))");
  assert(polygon(left, {{1, 0.3}, {1, -0.3}, {-1, -0.7}, {-1, 0.7}}, 1e-6));
  const auto low =
    one("(pad \"1\" smd trapezoid (at 0 0) (size 2 1) (rect_delta 0 0.4) (layers \"F.Cu\"))");
  assert(polygon(low, {{1.2, -0.5}, {-1.2, -0.5}, {-0.8, 0.5}, {0.8, 0.5}}, 1e-6));
  const auto both =
    one("(pad \"1\" smd trapezoid (at 0 0 90) (size 2 1) (rect_delta 0.4 0.6) (layers \"F.Cu\"))");
  assert(polygon(both, {{-0.3, 0.7}, {0.3, 1.3}, {0.7, -1.3}, {-0.7, -0.7}}, 1e-6));
  const auto plain = one("(pad \"1\" smd trapezoid (at 0 0) (size 2 1) (layers \"F.Cu\"))");
  assert(plain.at("outline").at("width") == 2.0 && plain.at("outline").at("corner") == 0.0);
}

void checkChamfer()
{
  // KiCad corner names with Y down, checked against its polygon of this pad.
  const auto cut = one(
    "(pad \"1\" smd roundrect (at 0 0 30) (size 2 1) (layers \"F.Cu\") (roundrect_rratio 0)"
    " (chamfer_ratio 0.5) (chamfer top_right bottom_left bottom_right))");
  assert(polygon(
    cut,
    {{0.866, 0.5}, {0.683, -0.183}, {-0.183, -0.683}, {-0.866, -0.5}, {-1.116, -0.067}, {0.183, 0.683}},
    1e-3));
  // The other corners stay round, the cut one is a straight edge. KiCad's default ratio is 0.2.
  const auto round = one(
    "(pad \"1\" smd roundrect (at 0 0) (size 2 1) (layers \"F.Cu\")"
    " (roundrect_rratio 0.4) (chamfer top_left))");
  const double r = 0.4, c = 0.2;
  const Distance exact = [&](Point p) {
    const auto rounded = [&](double x, double y) { return disc({x, y}, r)(p); };
    const Distance body = area({{-1, -0.5 + r},
                                {-1 + r, -0.5},
                                {1 - r, -0.5},
                                {1, -0.5 + r},
                                {1, 0.5 - r},
                                {1 - r, 0.5},
                                {-1 + c, 0.5},
                                {-1, 0.5 - c}});
    return std::min(
      {body(p), rounded(1 - r, 0.5 - r), rounded(1 - r, -0.5 + r), rounded(-1 + r, -0.5 + r)});
  };
  assert(matches(round, exact, {-1.1, -0.6}, {1.1, 0.6}));
  assert(round.at("outline").at("shapes").size() == 1);
  // A rect pad with a chamfer ratio but no corner is a rounded rectangle, as in KiCad.
  const auto none =
    one("(pad \"1\" smd rect (at 0 0) (size 2 1) (layers \"F.Cu\") (chamfer_ratio 0.2))");
  assert(none.at("outline").at("corner") == 0.25);
  assert(refusal("(pad \"1\" smd oval (at 0 0) (size 2 1) (layers \"F.Cu\") (chamfer top_left))")
           .contains("chamfered"));
  assert(refusal("(pad \"1\" smd rect (at 0 0) (size 2 1) (layers \"F.Cu\") (chamfer_ratio 0.7)"
                 " (chamfer top_left))")
           .contains("ratios"));
}

void checkOffset()
{
  const std::string hole =
    "(pad \"1\" thru_hole rect (at 40 0 30) (size 2 1)"
    " (drill 0.5 (offset 0.4 0.2)) (layers \"*.Cu\"))";
  // The pad stays at the hole. KiCad's copper spans 39.3304..41.5624 and -0.9598..0.9062.
  const auto through = one(hole);
  assert(through.at("x") == 40.0 && through.at("drill") == 0.5);
  assert(boxed(through, 39.3304, -0.9062, 41.5624, 0.9598, 1e-4));
  // Without a hole the pad moves to the copper and keeps the four numbers.
  const auto surface = one(
    "(pad \"1\" smd rect (at 10 5 30) (size 2 1) (drill (offset 3 0))"
    " (layers \"B.Cu\"))");
  assert(near(surface.at("x").get<double>(), 10 + 3 * std::cos(std::numbers::pi / 6)));
  assert(near(surface.at("y").get<double>(), -5 + 1.5) && surface.at("bottom") == true);
  assert(surface.at("outline") ==
         Json({{"width", 2.0}, {"height", 1.0}, {"corner", 0.0}, {"rotation", 30.0}}));
  // A hole beside its copper cannot be built.
  assert(refusal("(pad \"1\" thru_hole circle (at 0 0) (size 1 1) (drill 0.5 (offset 3 0))"
                 " (layers \"*.Cu\"))")
           .contains("pad position must lie on its copper"));
  // The offset moves the whole custom pad.
  const auto shape = one(
    "(pad \"1\" smd custom (at 80 0 30) (size 1 1) (drill (offset 1 0))"
    " (layers \"F.Cu\") (options (anchor circle)) (primitives (gr_poly (pts (xy 0 0)"
    " (xy 2 0) (xy 2 0.5)) (width 0.2) (fill yes))))");
  assert(near(shape.at("x").get<double>(), 80.866, 1e-3) &&
         near(shape.at("y").get<double>(), 0.5, 1e-3));
  assert(boxed(shape, 80.365, 0.0, 82.9535, 1.6054, 6e-3));
}

void checkSlots()
{
  const auto result = land(
    "(pad \"1\" thru_hole oval (at 50 0 30) (size 3 2) (drill oval 2 0.6) (layers \"*.Cu\"))"
    "(pad \"2\" thru_hole oval (at 60 0) (size 2 3) (drill oval 0.6 2) (layers \"*.Cu\"))"
    "(pad \"\" np_thru_hole oval (at 0 20 45) (size 2 1) (drill oval 2 1) (layers \"*.Cu\"))");
  const auto& pads = result.at("pads");
  assert(pads[0].at("drill") == 0.6 &&
         pads[0].at("oblong") == Json({{"length", 2.0}, {"rotation", 30.0}}));
  assert(pads[1].at("drill") == 0.6 &&
         pads[1].at("oblong") == Json({{"length", 2.0}, {"rotation", 90.0}}));
  // Copper as large as the slot is no ring.
  const Json open{
    {"x", 0.0}, {"y", -20.0}, {"diameter", 1.0}, {"oblong", {{"length", 2.0}, {"rotation", 45.0}}}};
  assert(result.at("holes") == Json::array({open}) && pads.size() == 2);
}

void checkRings()
{
  const auto result = land(
    "(pad \"MP\" np_thru_hole circle (at 1 2) (size 3 3) (drill 2) (layers \"*.Cu\"))"
    "(pad \"\" np_thru_hole oval (at 5 0) (size 3 2) (drill oval 2 1) (layers \"F.Cu\"))");
  const auto& holes = result.at("holes");
  assert(holes.size() == 2 && holes[0].at("number") == "MP" && holes[0].at("diameter") == 2.0);
  assert(holes[1].at("number") == "" && holes[1].at("oblong").at("length") == 2.0);
  const auto& pads = result.at("pads");
  assert(pads.size() == 3);
  const Json top{{"number", "MP"}, {"x", 1.0}, {"y", -2.0}, {"diameter", 3.0}, {"ring", true}};
  auto below = top;
  below["bottom"] = true;
  assert(pads[0] == top && pads[1] == below);
  assert(pads[2].at("ring") == true && !pads[2].contains("bottom") && !pads[2].contains("drill"));
  // The ring around a hole that is not centred in its copper keeps the position of the hole.
  const auto shifted = land(
    "(pad \"1\" np_thru_hole circle (at 0 0) (size 3 3) (drill 1 (offset 0.5 0)) (layers \"F.Cu\"))");
  assert(shifted.at("pads")[0].at("x") == 0.0 && boxed(shifted.at("pads")[0], -1, -1.5, 2, 1.5, 1e-6));
  assert(refusal("(pad \"1\" np_thru_hole oval (at 0 0) (size 3 1) (drill 1.5) (layers \"*.Cu\"))")
           .contains("surround"));
}

// Inch drill sizes on the grid of the drill files.
void checkDrillGrid()
{
  const auto plated =
    land("(pad \"1\" thru_hole circle (at 0 0) (size 4 4) (drill 2.49936) (layers \"*.Cu\"))");
  assert(plated.at("pads")[0].at("drill").get<double>() == 2.4994);
  const auto bare = land(
    "(pad \"1\" smd rect (at 9 0) (size 1 1) (layers \"F.Cu\"))"
    "(pad \"\" np_thru_hole circle (at 0 0) (size 3.250001 3.250001) (drill 3.250001)"
    " (layers \"*.Cu\"))");
  assert(bare.at("holes")[0].at("diameter").get<double>() == 3.25);
}

// A threaded spacer: the land up to the hole edge is a pad of its own.
void checkMounting()
{
  const std::string hole =
    "(pad \"\" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers \"*.Cu\" \"*.Mask\"))";
  const auto pad = [](const char *number, const char *x) {
    return std::string("(pad \"") + number + "\" smd rect (at " + x +
           " 0) (size 1 1) (layers \"F.Cu\" \"F.Mask\"))";
  };
  assert(land(hole + pad("1", "2")).at("holes")[0].at("number") == "1");
  assert(land(hole + pad("1", "2") + pad("1", "-2")).at("holes")[0].at("number") == "1");
  // Away from the edge, over the hole, or with two numbers the hole stays anonymous.
  assert(!land(hole + pad("1", "2.1")).at("holes")[0].contains("number"));
  assert(!land(hole + pad("1", "1.9")).at("holes")[0].contains("number"));
  assert(!land(hole + pad("1", "2") + pad("2", "-2")).at("holes")[0].contains("number"));
}

void checkCircles()
{
  const auto filled = one(custom("(gr_circle (center 2 0) (end 3 0) (width 0.4) (fill yes))"));
  assert(matches(filled, any({disc({0, 0}, 0.1), disc({2, 0}, 1.2)}), {-0.2, -1.3}, {3.3, 1.3}));
  const auto ring = one(custom("(gr_circle (center 2 0) (end 3 0) (width 0.4) (fill no))"));
  assert(matches(ring, any({disc({0, 0}, 0.1), arc({2, 0}, 1, 0, 360, 0.2)}), {-0.2, -1.3}, {3.3, 1.3}));
  assert(gap(copper(ring), {2, 0}) > 0.79);  // the hole of the ring
  // Without the fill keyword width 0 is a disc, a width makes a ring.
  assert(gap(copper(one(custom("(gr_circle (center 2 0) (end 3 0) (width 0))"))), {2, 0}) <= 0);
  assert(gap(copper(one(custom("(gr_circle (center 2 0) (end 3 0) (width 0.4))"))), {2, 0}) > 0);
  // An unfilled outline of width 0 gets KiCad's 0.1 mm.
  const auto thin = one(custom("(gr_circle (center 2 0) (end 3 0) (width 0) (fill no))"));
  assert(boxed(thin, -0.1, -1.05, 3.05, 1.05, 5e-3 + 1e-6));  // outward by at most 5 um
}

void checkArcs()
{
  // A quarter arc, a line and a bezier curve. KiCad Y down turns them up.
  const auto stroke =
    one(custom("(gr_arc (start 3 0) (mid 2.121320344 -2.121320344) (end 0 -3) (width 0.3))"
               "(gr_line (start 0 0) (end 3 0) (width 0.15))"));
  assert(matches(stroke,
                 any({disc({0, 0}, 0.1), arc({0, 0}, 3, 0, 90, 0.15), capsule({0, 0}, {3, 0}, 0.075)}),
                 {-0.2, -0.2}, {3.2, 3.2}));
  const auto curve = one(custom("(gr_curve (pts (xy 0 0) (xy 0 -2) (xy 3 -2) (xy 3 0)) (width 0.3))"));
  std::vector<Distance> parts;
  Point last{0, 0};
  for (int i = 1; i <= 400; ++i) {
    const double t = i / 400.0, u = 1 - t;
    const Point next{3 * u * t * t * 3 + t * t * t * 3, 3 * u * u * t * 2 + 3 * u * t * t * 2};
    parts.push_back(capsule(last, next, 0.15));
    last = next;
  }
  assert(matches(curve, any(parts), {-0.2, -0.2}, {3.2, 1.7}));

  // Concentric arcs that overlap, as in footprints that paint a wide ring with lines.
  std::string many;
  std::vector<Distance> rings{disc({0, 0}, 0.1)};
  for (int i = 0; i < 30; ++i) {
    const double radius = 0.7 + 0.1 * i, from = 20 + i, rad = std::numbers::pi / 180;
    const auto at = [&](double degrees) {
      // KiCad coordinates of a point at `degrees` counterclockwise on the board.
      return std::to_string(radius * std::cos(degrees * rad)) + " " +
             std::to_string(-radius * std::sin(degrees * rad));
    };
    many += "(gr_arc (start " + at(from) + ") (mid " + at((from + 180) / 2) + ") (end " + at(180) +
            ") (width 0.2))";
    rings.push_back(arc({0, 0}, radius, from, 180, 0.1));
  }
  const auto wide = one(custom(many));
  assert(wide.at("outline").at("shapes").size() <= 150);
  assert(matches(wide, any(rings), {-3.8, -0.2}, {3.6, 3.8}));
}

void checkPolygons()
{
  // A U shape, widened.
  const std::vector<Point> u{{0, 0}, {3, 0}, {3, 2}, {2, 2}, {2, 1}, {1, 1}, {1, 2}, {0, 2}};
  const auto letter =
    one(custom("(gr_poly (pts (xy 0 0) (xy 3 0) (xy 3 -2) (xy 2 -2) (xy 2 -1) (xy 1 -1)"
               " (xy 1 -2) (xy 0 -2)) (width 0.2) (fill yes))"));
  assert(matches(letter, any({disc({0, 0}, 0.1), area(u, 0.1)}), {-0.2, -0.2}, {3.2, 2.2}));
  assert(gap(copper(letter), {1.5, 1.6}) > 0.39);
  assert(letter.at("outline").at("shapes").size() <= 4);

  // A square ring drawn as one outline with a slit, in both directions, at a skew angle.
  const std::string forward =
    "(xy -2 -2) (xy 0 -2) (xy 0 -1) (xy -1 -1) (xy -1 1) (xy 1 1) (xy 1 -1)"
    " (xy 0 -1) (xy 0 -2) (xy 2 -2) (xy 2 2) (xy -2 2)";
  const std::string backward =
    "(xy -2 2) (xy 2 2) (xy 2 -2) (xy 0 -2) (xy 0 -1) (xy 1 -1) (xy 1 1)"
    " (xy -1 1) (xy -1 -1) (xy 0 -1) (xy 0 -2) (xy -2 -2)";
  for (const auto& points : {forward, backward}) {
    const auto pad = one(
      "(pad \"1\" smd custom (at 0 0 33) (size 0.2 0.2) (drill (offset -1.5 0))"
      " (layers \"F.Cu\") (options (anchor circle)) (primitives (gr_poly (pts " +
      points + ") (width 0) (fill yes))))");
    const auto shapes = copper(pad);
    const double c = std::cos(33 * std::numbers::pi / 180), s = std::sin(33 * std::numbers::pi / 180);
    // The ring lies around the turned offset, the anchor disc in the middle of its hole.
    const auto at = [&](double x, double y) { return gap(shapes, {x * c - y * s, x * s + y * c}); };
    for (const double x : {-0.9, 0.3, 0.9})
      for (const double y : {-0.9, 0.3, 0.9}) assert(at(-1.5 + x, y) > 0.05);
    for (const double x : {-1.5, -0.01, 0.0, 0.01, 1.5})
      assert(at(-1.5 + x, 1.5) <= 0);  // across the slit
    assert(at(-1.5, 0) <= 0);
  }

  // An outline with arcs, one bulging out and one in.
  const auto curved =
    one(custom("(gr_poly (pts (xy 0 0) (arc (start 1 0) (mid 2 1) (end 3 0))"
               " (arc (start 4 0) (mid 5 -1) (end 6 0)) (xy 6 1.5) (xy 0 1.5))"
               " (width 0) (fill yes))"));
  // On the board the arcs run below y = 0 around (2,0), and above around (5,0).
  const Distance exact = [](Point p) {
    const double box = area({{0, 0}, {6, 0}, {6, -1.5}, {0, -1.5}})({p[0], p[1]});
    const double up = disc({2, 0}, 1)(p), down = disc({5, 0}, 1)(p);
    const double joined = std::max(box, -up);  // the first arc is cut out of the body
    return std::min({joined, std::max(down, -p[1]), disc({0, 0}, 0.1)(p)});
  };
  assert(matches(curved, exact, {1.1, -1.4}, {5.9, 1.1}));

  assert(refusal(custom("(gr_poly (pts (xy 0 0) (xy 2 2) (xy 2 0) (xy 0 2)) (width 0) (fill yes))"))
           .contains("crosses"));
  assert(refusal(custom("(gr_text \"a\")")).contains("gr_text"));
  assert(refusal(custom("(gr_rect (start 0 0) (end 1 1) (width 0.1) (fill hatch))")).contains("fill"));
}

void checkRects()
{
  const auto frame = one(custom("(gr_rect (start 1 -1) (end 3 1) (width 0.4) (fill no))"));
  const Distance sides =
    any({disc({0, 0}, 0.1), capsule({1, -1}, {3, -1}, 0.2), capsule({3, -1}, {3, 1}, 0.2),
         capsule({3, 1}, {1, 1}, 0.2), capsule({1, 1}, {1, -1}, 0.2)});
  assert(matches(frame, sides, {-0.2, -1.3}, {3.3, 1.3}));
  assert(gap(copper(frame), {2, 0}) > 0.79);
  const auto solid = one(custom("(gr_rect (start 1 -1) (end 3 1) (width 0.2) (fill yes) (radius 0.5))"));
  assert(matches(solid,
                 any({disc({0, 0}, 0.1), area({{1.5, -0.5}, {2.5, -0.5}, {2.5, 0.5}, {1.5, 0.5}}, 0.6)}),
                 {-0.2, -1.2}, {3.2, 1.2}));
}

void checkBounds()
{
  // Without a courtyard the body covers the copper.
  const auto result = land(custom("(gr_line (start 0 0) (end 4 -2) (width 0.5))", "1 1"));
  const auto& body = result.at("body");
  assert(near(body.at("width").get<double>(), 4.5) && near(body.at("height").get<double>(), 2.5));
  assert(near(body.at("x").get<double>(), 3) && near(body.at("y").get<double>(), 0));

  std::string grid;
  for (int i = 0; i < 513; ++i)
    grid += "(pad \"" + std::to_string(i + 1) + "\" smd rect (at " + std::to_string(i) +
            " 0) (size 0.5 0.5) (layers \"F.Cu\"))";
  assert(refusal(grid).contains("at most 512"));
  // Paste openings do not count.
  std::string paste = "(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\"))";
  for (int i = 0; i < 600; ++i)
    paste += "(pad \"\" smd rect (at 0 0) (size 0.5 0.5) (layers \"F.Paste\"))";
  assert(land(paste).at("pads").size() == 1);
  assert(refusal("(pad \"1\" smd rect (at 0 0) (size 1 1) (layers \"F.Cu\" \"B.Cu\")"
                 " (padstack (mode front_inner_back)))")
           .contains("padstack"));
  std::string lines;
  for (int i = 0; i < 260; ++i) {
    const auto x = std::to_string(i * 0.5);
    lines += "(gr_line (start " + x + " 0) (end " + x + " 1) (width 0.1))";
  }
  assert(refusal(custom(lines)).contains("at most 256"));
}
}  // namespace

int main()
{
  checkSimple();
  checkTrapezoid();
  checkChamfer();
  checkOffset();
  checkSlots();
  checkRings();
  checkMounting();
  checkDrillGrid();
  checkCircles();
  checkArcs();
  checkPolygons();
  checkRects();
  checkBounds();
  return 0;
}
