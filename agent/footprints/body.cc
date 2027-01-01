#include "footprints/body.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <functional>
#include <limits>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "agent.h"
#include "footprints/mesh.h"
#include "pads/pads.h"

namespace scadagent::body {
namespace {
// Trimmed length of a pin below the board.
constexpr double protrusion = 1.0;
// KiCad courtyards lie this far outside the part in most of the official library.
constexpr double courtyardExcess = 0.25;

struct Rect {
  double left = std::numeric_limits<double>::infinity(), bottom = left, right = -left, top = -left;
  void add(double x, double y)
  {
    left = std::min(left, x);
    right = std::max(right, x);
    bottom = std::min(bottom, y);
    top = std::max(top, y);
  }
  bool solid() const { return right - left > 1e-6 && top - bottom > 1e-6; }
  double x() const { return (left + right) / 2; }
  double y() const { return (bottom + top) / 2; }
  bool holds(double px, double py) const
  {
    return px >= left && px <= right && py >= bottom && py <= top;
  }
};

double grid(double value)
{
  return std::round(value * 1e6) / 1e6 + 0.0;  // no "-0"
}

Mesh meshOf(const Json& land)
{
  return checkMesh(land.at("mesh"), "footprint " + land.value("name", "without a name"));
}

// Bounds of a rectangle with half sides hx and hy, turned about its centre.
void addTurned(Rect& box, double x, double y, double hx, double hy, double degrees)
{
  const double angle = degrees * std::numbers::pi / 180;
  const double c = std::abs(std::cos(angle)), s = std::abs(std::sin(angle));
  const double ex = hx * c + hy * s, ey = hx * s + hy * c;
  box.add(x - ex, y - ey);
  box.add(x + ex, y + ey);
}

void addArc(Rect& box, const Json& arc)
{
  const auto at = [&](const char *key) { return arc.at(key).get<double>(); };
  const double x1 = at("x1"), y1 = at("y1"), x2 = at("x2"), y2 = at("y2");
  const double ax = at("xm") - x1, ay = at("ym") - y1, bx = x2 - x1, by = y2 - y1;
  box.add(x1, y1);
  box.add(at("xm"), at("ym"));
  box.add(x2, y2);
  const double d = 2 * (ax * by - ay * bx);
  if (std::abs(d) < 1e-9) return;
  const double a = ax * ax + ay * ay, b = bx * bx + by * by;
  const double ux = (by * a - ay * b) / d, uy = (ax * b - bx * a) / d;
  const auto turn = [](double angle) {
    angle = std::fmod(angle, 2 * std::numbers::pi);
    return angle < 0 ? angle + 2 * std::numbers::pi : angle;
  };
  const double start = std::atan2(-uy, -ux);
  const double middle = turn(std::atan2(ay - uy, ax - ux) - start);
  const double end = turn(std::atan2(by - uy, bx - ux) - start);
  for (int quarter = 0; quarter < 4; ++quarter) {
    const double angle = quarter * std::numbers::pi / 2, offset = turn(angle - start);
    if (middle <= end ? offset <= end : offset >= end)
      box.add(x1 + ux + std::hypot(ux, uy) * std::cos(angle),
              y1 + uy + std::hypot(ux, uy) * std::sin(angle));
  }
}

// Bounds of one footprint layer, Y down. A line that starts in a through hole draws the lead of the
// part, not its package.
Rect drawn(const Json& graphics, std::string_view layer, const std::vector<Point>& holes)
{
  Rect box;
  for (const auto& item : graphics) {
    if (item.at("layer").get_ref<const std::string&>() != layer) continue;
    const auto kind = item.at("kind").get<std::string>();
    const auto at = [&](const char *key) { return item.at(key).get<double>(); };
    const auto inHole = [&](const char *x, const char *y) {
      return std::ranges::any_of(
        holes, [&](const Point& hole) { return std::hypot(at(x) - hole[0], at(y) - hole[1]) < 0.02; });
    };
    if (kind == "line" && (inHole("x1", "y1") || inHole("x2", "y2"))) continue;
    if (kind == "line" || kind == "rect") {
      box.add(at("x1"), at("y1"));
      box.add(at("x2"), at("y2"));
    } else if (kind == "circle") {
      const double r = std::hypot(at("xe") - at("x"), at("ye") - at("y"));
      box.add(at("x") - r, at("y") - r);
      box.add(at("x") + r, at("y") + r);
    } else if (kind == "arc") {
      addArc(box, item);
    } else if (kind == "poly") {
      for (const auto& point : item.at("points"))
        box.add(point[0].get<double>(), point[1].get<double>());
    }
  }
  return box;
}

// A side of the package. u runs outwards from it, v along it.
struct Side {
  bool alongX;
  double sign, edge, low, high;  // low and high: ends of the side
  Block block(double u0, double u1, double v, double width, double bottom, double top) const
  {
    const double u = edge + sign * (u0 + u1) / 2;
    if (alongX) return {.x = u, .y = v, .width = u1 - u0, .depth = width, .low = bottom, .high = top};
    return {.x = v, .y = u, .width = width, .depth = u1 - u0, .low = bottom, .high = top};
  }
  double outwards() const { return (alongX ? 90 : 180) - sign * 90; }  // degrees, 0 is +x
};

// The side behind which a point outside the package lies.
std::optional<Side> outside(const Rect& package, double x, double y)
{
  const double outX = std::max(package.left - x, x - package.right),
               outY = std::max(package.bottom - y, y - package.top);
  if (std::max(outX, outY) <= 1e-9) return std::nullopt;
  if (outX >= outY)
    return Side{.alongX = true,
                .sign = x > package.x() ? 1.0 : -1.0,
                .edge = x > package.x() ? package.right : package.left,
                .low = package.bottom,
                .high = package.top};
  return Side{.alongX = false,
              .sign = y > package.y() ? 1.0 : -1.0,
              .edge = y > package.y() ? package.top : package.bottom,
              .low = package.left,
              .high = package.right};
}

Rect bounds(const Json& pad)
{
  Rect box;
  for (const auto& shape : pads::shapes(pads::outline(pad)))
    for (const auto& point : shape.points) {
      box.add(point[0] - shape.radius, point[1] - shape.radius);
      box.add(point[0] + shape.radius, point[1] + shape.radius);
    }
  return box;
}

// Terminal under the package, or a gull wing from its side down to the pad.
void surfaceLead(Solids& solids, const Rect& package, const Rect& copper, double height, double standoff)
{
  const auto side = outside(package, copper.x(), copper.y());
  if (!side) {
    const Rect under{.left = std::max(copper.left, package.left),
                     .bottom = std::max(copper.bottom, package.bottom),
                     .right = std::min(copper.right, package.right),
                     .top = std::min(copper.top, package.top)};
    if (under.solid())
      solids.metal.push_back({.x = under.x(),
                              .y = under.y(),
                              .width = under.right - under.left,
                              .depth = under.top - under.bottom,
                              .low = 0,
                              .high = standoff});
    return;
  }
  const double a = side->sign * ((side->alongX ? copper.left : copper.bottom) - side->edge),
               b = side->sign * ((side->alongX ? copper.right : copper.top) - side->edge);
  const double inner = std::min(a, b), outer = std::max(a, b);
  const double across = side->alongX ? copper.top - copper.bottom : copper.right - copper.left;
  const double centre = side->alongX ? copper.y() : copper.x();
  double from = std::max(centre - 0.4 * across, side->low),
         to = std::min(centre + 0.4 * across, side->high);
  if (to - from <= 0.01) {
    from = centre - 0.4 * across;
    to = centre + 0.4 * across;
  }
  const double v = (from + to) / 2, width = to - from;
  // The tip ends short of the pad, where the solder fillet is.
  const double tip = outer - std::min(0.4, 0.25 * (outer - std::max(inner, 0.0)));
  const double sheet = std::min(std::clamp(0.15 * height, 0.02, 0.25), height / 3);
  if (tip < 3 * sheet) {
    solids.metal.push_back(side->block(0, tip, v, width, 0, standoff + sheet));
    return;
  }
  const double shoulder = std::clamp(standoff + 0.45 * (height - standoff), sheet, 1.5);
  const double neck = std::clamp(0.3 * tip, sheet, 0.5);
  const Block root = side->block(0, 0, v, width, 0, 0);
  solids.wings.push_back({.x = root.x,
                          .y = root.y,
                          .rotation = side->outwards(),
                          .width = width,
                          .reach = tip,
                          .neck = neck,
                          .sheet = sheet,
                          .shoulder = shoulder});
}

// A pin through the hole into the package. Beside the package it turns into it at half height.
void throughPin(Solids& solids, const Rect& package, const Json& pad, double height, double standoff,
                double thickness)
{
  const double x = pad.at("x"), y = pad.at("y"), drill = pad.at("drill");
  const double size = 0.7 * drill, low = -(thickness + protrusion);
  double high = standoff;
  if (const auto side = outside(package, x, y)) {
    const double bar = std::min(size, height / 2);
    const double middle = std::clamp(standoff + (height - standoff) / 2, bar / 2, height - bar / 2);
    high = middle - bar / 2;
    const double reach = side->sign * ((side->alongX ? x : y) - side->edge) + size / 2;
    solids.metal.push_back(
      side->block(0, reach, side->alongX ? y : x, size, middle - bar / 2, middle + bar / 2));
  }
  if (pad.contains("oblong")) {
    const auto& slot = pad.at("oblong");
    solids.metal.push_back({.x = x,
                            .y = y,
                            .width = slot.at("length").get<double>() - 0.3 * drill,
                            .depth = size,
                            .low = low,
                            .high = high,
                            .rotation = slot.at("rotation").get<double>()});
  } else {
    solids.pins.push_back({.x = x, .y = y, .diameter = size, .low = low, .high = high});
  }
}

std::string text(double value)
{
  return std::format("{}", grid(value));
}

void wing(std::string& out, const Wing& item)
{
  std::string points;
  for (const auto& [u, z] : profile(item))
    points += (points.empty() ? "[" : ",[") + text(u) + "," + text(z) + "]";
  out += "    translate([" + text(item.x) + "," + text(item.y) + ",0]) rotate([90,0," +
         text(item.rotation) + "]) linear_extrude(height=" + text(item.width) +
         ",center=true) polygon([" + points + "]);\n";
}

void block(std::string& out, const Block& item)
{
  const std::string size =
    "cube([" + text(item.width) + "," + text(item.depth) + "," + text(item.high - item.low) + "]);\n";
  out += "    translate([" + text(item.x) + "," + text(item.y) + "," + text(item.low) + "]) ";
  if (item.rotation != 0) out += "rotate([0,0," + text(item.rotation) + "]) ";
  out += "translate([" + text(-item.width / 2) + "," + text(-item.depth / 2) + ",0]) " + size;
}

void cylinder(std::string& out, const Cylinder& item)
{
  out += "    translate([" + text(item.x) + "," + text(item.y) + "," + text(item.low) +
         "]) cylinder(h=" + text(item.high - item.low) + ",d=" + text(item.diameter) + ",$fn=16);\n";
}

void polyhedron(std::string& out, const Mesh& mesh, const std::vector<std::size_t>& faces)
{
  std::vector<std::size_t> number(mesh.points.size(), mesh.points.size());
  std::string points, list;
  std::size_t count = 0;
  for (const auto face : faces) {
    const auto& [a, b, c] = mesh.faces[face];
    std::string corners;
    // OpenSCAD lists the points of a face clockwise as seen from outside.
    for (const auto point : {a, c, b}) {
      if (number[point] == mesh.points.size()) {
        number[point] = count++;
        const auto& p = mesh.points[point];
        points += (points.empty() ? "[" : ",[") + text(p[0]) + "," + text(p[1]) + "," + text(p[2]) + "]";
      }
      corners += (corners.empty() ? "" : ",") + std::to_string(number[point]);
    }
    list += (list.empty() ? "[" : ",[") + corners + "]";
  }
  out += "    polyhedron(points=[" + points + "],faces=[" + list + "],convexity=10);\n";
}

void meshSource(std::string& out, const Mesh& mesh)
{
  out +=
    "  color([" + text(mesh.color[0]) + "," + text(mesh.color[1]) + "," + text(mesh.color[2]) + "])";
  const auto parts = shells(mesh);
  // Separate solids get one polyhedron each, so that they may touch or overlap. A cavity needs both of
  // its shells in the same polyhedron.
  if (parts.size() > 1 && std::ranges::all_of(parts, [](const Shell& s) { return s.volume > 0; })) {
    out += " union() {\n";
    for (const auto& shell : parts) polyhedron(out, mesh, shell.faces);
    out += "  }\n";
    return;
  }
  std::vector<std::size_t> all(mesh.faces.size());
  for (std::size_t i = 0; i < all.size(); ++i) all[i] = i;
  out += '\n';
  polyhedron(out, mesh, all);
}
}  // namespace

std::array<std::array<double, 2>, 8> profile(const Wing& wing)
{
  const double inner = wing.neck + wing.sheet, under = wing.shoulder - wing.sheet;
  return {{{0, under},
           {wing.neck, under},
           {wing.neck, 0},
           {wing.reach, 0},
           {wing.reach, wing.sheet},
           {inner, wing.sheet},
           {inner, wing.shoulder},
           {0, wing.shoulder}}};
}

Solids generate(const Json& land, double thickness)
{
  const double height = land.at("height").get<double>();
  const auto& area = land.at("body");
  const auto& size = area.contains("fab") ? area.at("fab") : area;
  const double width = size.at("width"), depth = size.at("height");
  const auto name = "footprint " + land.value("name", "without a name");
  if (!(height > 0) || !(width > 0) || !(depth > 0))
    throw std::invalid_argument(
      "The body of " + name +
      " needs a positive height and size. Set height on the library component and "
      "draw the package on F.Fab");
  const double x = size.at("x"), y = size.at("y");
  const Rect package{
    .left = x - width / 2, .bottom = y - depth / 2, .right = x + width / 2, .top = y + depth / 2};
  const auto& list = land.at("pads");
  if (list.size() > 512) throw std::invalid_argument("The body of " + name + " has more than 512 pads");
  const auto surface = [](const Json& pad) {
    return !pad.value("ring", false) && pad.value("drill", 0.0) <= 0 && !pad.value("bottom", false);
  };
  // Surface pads by number, to find the thermal vias in them.
  std::vector<std::pair<std::string, Rect>> soldered;
  for (const auto& pad : list)
    if (surface(pad)) soldered.emplace_back(pad.at("number").get<std::string>(), bounds(pad));
  // Surface mount packages stand a little above the board, over their terminals. Others rest on it.
  const double standoff =
    soldered.empty() ? 0 : std::min(std::clamp(0.1 * height, 0.02, 0.2), height / 2);
  Solids solids{
    .package = {.x = x, .y = y, .width = width, .depth = depth, .low = standoff, .high = height},
    .wings = {},
    .metal = {},
    .pins = {},
    .mark = {}};
  for (const auto& [number, copper] : soldered) surfaceLead(solids, package, copper, height, standoff);
  for (const auto& pad : list) {
    if (pad.value("ring", false) || pad.value("drill", 0.0) <= 0) continue;
    const auto number = pad.at("number").get<std::string>();
    if (std::ranges::none_of(soldered, [&](const auto& item) {
          return item.first == number && item.second.holds(pad.at("x"), pad.at("y"));
        }))
      throughPin(solids, package, pad, height, standoff, thickness);
  }

  // Pin 1 as a dot on the top, in the corner next to its pad.
  const Json *first = list.empty() ? nullptr : &list.front();
  for (const auto *wanted : {"A1", "1"})
    for (const auto& pad : list)
      if (pad.at("number") == wanted) first = &pad;
  const double dot = std::clamp(0.2 * std::min(width, depth), 0.1, 1.0);
  const auto keep = [](double value, double low, double high) {
    return low > high ? (low + high) / 2 : std::clamp(value, low, high);
  };
  const double cap = std::min(0.03, height / 10);
  solids.mark = {
    .x = keep(first ? first->at("x").get<double>() : x, package.left + dot, package.right - dot),
    .y = keep(first ? first->at("y").get<double>() : y, package.bottom + dot, package.top - dot),
    .diameter = dot,
    .low = height - 2 * cap,
    .high = height};
  return solids;
}

std::string scad(const Json& land, const Pose& pose, double thickness)
{
  if (!land.contains("mesh") && !land.contains("height")) return {};
  std::string out = "translate([" + text(pose.x) + "," + text(pose.y) + "," +
                    text(pose.bottom ? 0 : thickness) + "]) rotate([0,0," + text(pose.rotation) + "])";
  // Two mirrors turn the body to the other side without reversing its faces.
  if (pose.bottom) out += " mirror([1,0,0]) mirror([0,0,1])";
  out += " {\n";
  if (land.contains("mesh")) {
    meshSource(out, meshOf(land));
  } else {
    auto solids = generate(land, thickness);
    // The mark is the highest point, so the total stays "height".
    solids.package.high -= (solids.mark.high - solids.mark.low) / 2;
    out += "  color([0.24,0.26,0.30])\n";
    block(out, solids.package);
    out += "  color([0.92,0.91,0.80])\n";
    cylinder(out, solids.mark);
    if (!solids.wings.empty() || !solids.metal.empty() || !solids.pins.empty()) {
      out += "  color([0.78,0.80,0.82]) {\n";
      for (const auto& item : solids.wings) wing(out, item);
      for (const auto& item : solids.metal) block(out, item);
      for (const auto& item : solids.pins) cylinder(out, item);
      out += "  }\n";
    }
  }
  return out + "}\n";
}

Occupied occupied(const Json& land, double thickness)
{
  const auto& area = land.at("body");
  Occupied result{
    .x = area.at("x"), .y = area.at("y"), .width = area.at("width"), .height = area.at("height")};
  Rect box;  // of the 3D body
  double lowest = 0;
  if (land.contains("mesh")) {
    const auto mesh = meshOf(land);
    for (const auto& face : mesh.faces)
      for (const auto point : face) box.add(mesh.points[point][0], mesh.points[point][1]);
    lowest = mesh.bottom;
  } else if (land.contains("height") && land.contains("pads")) {
    const auto solids = generate(land, thickness);
    const auto block = [&](const Block& item) {
      addTurned(box, item.x, item.y, item.width / 2, item.depth / 2, item.rotation);
      lowest = std::min(lowest, item.low);
    };
    block(solids.package);
    for (const auto& item : solids.metal) block(item);
    for (const auto& item : solids.wings) {
      const double angle = item.rotation * std::numbers::pi / 180;
      addTurned(box, item.x + item.reach / 2 * std::cos(angle),
                item.y + item.reach / 2 * std::sin(angle), item.reach / 2, item.width / 2,
                item.rotation);
    }
    for (const auto& item : solids.pins) {
      addTurned(box, item.x, item.y, item.diameter / 2, item.diameter / 2, 0);
      lowest = std::min(lowest, item.low);
    }
  }
  result.below = std::max(0.0, grid(-lowest - thickness));
  // A courtyard that holds everything keeps its numbers, so that such parts give the same output.
  const double left = result.x - result.width / 2, right = result.x + result.width / 2,
               bottom = result.y - result.height / 2, top = result.y + result.height / 2;
  if (box.solid() && (box.left < left - 1e-6 || box.right > right + 1e-6 || box.bottom < bottom - 1e-6 ||
                      box.top > top + 1e-6)) {
    box.add(left, bottom);
    box.add(right, top);
    result.x = grid(box.x());
    result.y = grid(box.y());
    result.width = grid(box.right - box.left);
    result.height = grid(box.top - box.bottom);
  }
  return result;
}

double sunk(const Json& land, const std::function<bool(double x, double y)>& beyond)
{
  // A generated body only reaches down with pins in its own pads, which lie on the board.
  if (!land.contains("mesh")) return 0;
  const auto mesh = meshOf(land);
  double low = 0;
  for (const auto& face : mesh.faces) {
    if (std::ranges::none_of(
          face, [&](std::size_t i) { return beyond(mesh.points[i][0], mesh.points[i][1]); }))
      continue;
    for (const auto i : face) low = std::min(low, mesh.points[i][2]);
  }
  return grid(-low);
}

void describe(Json& land, const Json& entry)
{
  const auto& source = entry.at("component").at("land");
  std::vector<Point> holes;
  for (const auto& pad : source.at("pads"))
    if (pad.at("type") == "thru_hole") holes.push_back({pad.at("x"), pad.at("y")});
  const auto& graphics = source.at("graphics");
  Rect box = drawn(graphics, "F.Fab", holes);
  if (!box.solid()) {
    box = drawn(graphics, "F.CrtYd", {});
    if (std::min(box.right - box.left, box.top - box.bottom) > 4 * courtyardExcess)
      box = {.left = box.left + courtyardExcess,
             .bottom = box.bottom + courtyardExcess,
             .right = box.right - courtyardExcess,
             .top = box.top - courtyardExcess};
  }
  if (box.solid())
    land["body"]["fab"] = {{"x", grid(box.x())},
                           {"y", grid(-box.y())},
                           {"width", grid(box.right - box.left)},
                           {"height", grid(box.top - box.bottom)}};
  if (!entry.contains("mesh")) return;
  const auto name = "library component '" + entry.at("id").get<std::string>() + "'";
  const auto mesh = checkMesh(entry.at("mesh"), name);
  if (entry.contains("height")) {
    const double height = entry.at("height");
    if (mesh.top > height + 0.05)
      throw std::invalid_argument(
        std::format("Mesh of {} reaches {} mm above the board, more than its height {} mm. Raise height "
                    "or remove it",
                    name, grid(mesh.top), height));
  } else if (mesh.top > 0) {
    land["height"] = grid(mesh.top);
  }
  land["mesh"] = entry.at("mesh");
}

}  // namespace scadagent::body
