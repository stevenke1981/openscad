#include "pads/pads.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iomanip>
#include <ios>
#include <limits>
#include <numbers>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::pads {
namespace {
constexpr double tolerance = 1e-9;

bool near(double a, double b)
{
  return std::abs(a - b) <= tolerance;
}

double number(const Json& object, const char *key)
{
  if (!object.contains(key) || !object.at(key).is_number())
    throw std::invalid_argument(std::string("pad needs numeric ") + key);
  const double value = object.at(key).get<double>();
  if (!std::isfinite(value) || std::abs(value) > 1'000'000.0)
    throw std::invalid_argument(std::string("pad has an out-of-range ") + key);
  return value;
}

Point turned(Point p, double degrees)
{
  if (degrees == 0) return p;
  const double angle = degrees * std::numbers::pi / 180;
  const double c = std::cos(angle), s = std::sin(angle);
  return {p[0] * c - p[1] * s, p[0] * s + p[1] * c};
}

std::string fixed(double value)
{
  std::ostringstream out;
  out << std::fixed << std::setprecision(6) << (near(value, 0) ? 0.0 : value);
  return out.str();
}

// Shapes of a general pad as they go into Gerber: widened by `grow`, on the nanometre grid, without
// doubled points or shapes and in one order.
std::vector<Shape> gerberShapes(std::vector<Shape> shapes, double grow)
{
  const auto grid = [](double value) {
    const double result = std::round(value * 1e6) / 1e6;
    return result == 0 ? 0.0 : result;
  };
  for (auto& shape : shapes) {
    std::vector<Point> points;
    for (const auto& p : shape.points) {
      const Point snapped{grid(p[0]), grid(p[1])};
      if (points.empty() || snapped != points.back()) points.push_back(snapped);
    }
    if (points.size() > 1 && points.front() == points.back()) points.pop_back();
    std::ranges::rotate(points, std::ranges::min_element(points));
    // The file holds twice the radius, so that is what lies on the grid.
    shape = {.points = std::move(points), .radius = grid(2 * (shape.radius + grow)) / 2};
  }
  std::erase_if(shapes, [](const Shape& item) { return item.points.size() < 3 && item.radius == 0; });
  std::ranges::sort(shapes);
  const auto doubled = std::ranges::unique(shapes);
  shapes.erase(doubled.begin(), doubled.end());
  return shapes;
}

// An outline (4) for every polygon and, for a widened shape, a vector line (20) along every edge and a
// circle (1) on every corner. Their union is the widened shape.
std::string shapeMacro(const std::string& name, const std::vector<Shape>& shapes)
{
  std::string text = "%AM" + name;
  const auto at = [](const Point& p) { return fixed(p[0]) + "," + fixed(p[1]); };
  for (const auto& shape : shapes) {
    const auto& points = shape.points;
    const std::size_t count = points.size();
    if (count > 2) {
      text += "*\n4,1," + std::to_string(count);
      for (std::size_t i = 0; i <= count; ++i) text += "," + at(points[i % count]);
      text += ",0";
    }
    if (shape.radius == 0) continue;
    const auto width = fixed(2 * shape.radius);
    for (std::size_t i = 0; i < (count > 2 ? count : count - 1); ++i)
      text += "*\n20,1," + width + "," + at(points[i]) + "," + at(points[(i + 1) % count]) + ",0";
    for (const auto& p : points) text += "*\n1,1," + width + "," + at(p) + ",0";
  }
  return text + "*%\n";
}

bool inside(Point p, const std::vector<Segment>& polygon)
{
  bool positive = false, negative = false;
  for (const auto& [a, b] : polygon) {
    const double side = (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]);
    positive = positive || side > 0;
    negative = negative || side < 0;
  }
  return !(positive && negative);
}

std::vector<Segment> edges(const std::vector<Point>& points)
{
  if (points.size() < 3) return {{points.front(), points.back()}};
  std::vector<Segment> result;
  result.reserve(points.size());
  for (std::size_t i = 0; i < points.size(); ++i)
    result.emplace_back(points[i], points[(i + 1) % points.size()]);
  return result;
}

double cross(Point a, Point b, Point c)
{
  return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

// Counterclockwise and convex. Rejects repeated points and crossing outlines.
std::vector<Point> convex(std::vector<Point> points)
{
  if (points.size() < 3) return points;
  double area = 0, turn = 0;
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto &a = points[i], &b = points[(i + 1) % points.size()],
               &c = points[(i + 2) % points.size()];
    area += a[0] * b[1] - a[1] * b[0];
    const double first = std::atan2(b[1] - a[1], b[0] - a[0]),
                 second = std::atan2(c[1] - b[1], c[0] - b[0]);
    turn += std::remainder(second - first, 2 * std::numbers::pi);
    if (near(std::hypot(b[0] - a[0], b[1] - a[1]), 0))
      throw std::invalid_argument("pad shape repeats a point");
  }
  if (std::abs(area) < 1e-9) throw std::invalid_argument("pad shape has no area");
  if (area < 0) std::ranges::reverse(points);
  bool valid = near(std::abs(turn), 2 * std::numbers::pi);
  for (std::size_t i = 0; i < points.size(); ++i)
    valid = valid &&
            cross(points[i], points[(i + 1) % points.size()], points[(i + 2) % points.size()]) >= -1e-7;
  if (!valid) throw std::invalid_argument("pad shapes must be convex. Split the outline");
  return points;
}

Outline general(const Json& pad, const Json& list)
{
  if (!list.is_array() || list.empty() || list.size() > 256)
    throw std::invalid_argument("pad outline needs 1-256 shapes");
  Outline result{.center = {number(pad, "x"), number(pad, "y")}};
  double reach = 0;
  Point extent{};
  for (const auto& item : list) {
    if (!item.is_object() || !item.contains("points") || !item.at("points").is_array() ||
        item.at("points").empty() || item.at("points").size() > 128)
      throw std::invalid_argument("each pad shape needs 1-128 points");
    Shape shape{.points = {}, .radius = number(item, "radius")};
    for (const auto& point : item.at("points")) {
      if (!point.is_array() || point.size() != 2 || !point[0].is_number() || !point[1].is_number())
        throw std::invalid_argument("pad shape points must be numeric [x,y]");
      const Point p{point[0].get<double>(), point[1].get<double>()};
      if (!std::isfinite(p[0]) || !std::isfinite(p[1]) || std::hypot(p[0], p[1]) > 1'000'000)
        throw std::invalid_argument("pad shape point is out of range");
      shape.points.push_back(p);
      reach = std::max(reach, std::hypot(p[0], p[1]) + shape.radius);
      for (const std::size_t axis : {0uz, 1uz})
        extent.at(axis) = std::max(extent.at(axis), std::abs(p.at(axis)) + shape.radius);
    }
    if (shape.radius < 0 || (shape.points.size() < 3 && shape.radius < 1e-6))
      throw std::invalid_argument("pad shape radius must be positive for points and lines");
    shape.points = convex(std::move(shape.points));
    result.shapes.push_back(std::move(shape));
  }
  if (std::abs(2 * reach - number(pad, "diameter")) > 1e-6)
    throw std::invalid_argument("pad diameter must be twice the reach of its shapes");
  if (gap(result.shapes, {{.points = {{0, 0}}, .radius = 0}}) > 1e-6)
    throw std::invalid_argument("the pad position must lie on its copper");
  result.width = 2 * extent[0];
  result.height = 2 * extent[1];
  return result;
}

void readSlot(const Json& item, Hole& hole)
{
  hole.length = hole.diameter;
  if (!item.contains("oblong")) return;
  const auto& slot = item.at("oblong");
  if (!slot.is_object()) throw std::invalid_argument("oblong must be an object");
  hole.length = number(slot, "length");
  if (hole.length <= hole.diameter + tolerance)
    throw std::invalid_argument("oblong length must exceed its width");
  hole.rotation = std::fmod(number(slot, "rotation"), 180.0);
  if (hole.rotation < 0) hole.rotation += 180;
}
}  // namespace

Segment Hole::axis() const
{
  const auto reach = turned({(length - diameter) / 2, 0}, rotation);
  return {{center[0] - reach[0], center[1] - reach[1]}, {center[0] + reach[0], center[1] + reach[1]}};
}

bool abuts(const std::vector<Shape>& copper, const Hole& hole)
{
  const auto axis = hole.axis();
  const double distance =
    gap(copper, {{.points = {axis.first, axis.second}, .radius = hole.diameter / 2}});
  return std::abs(distance) <= 0.006;
}

std::optional<Hole> hole(const Json& pad)
{
  if (!pad.contains("drill") || pad.at("drill").is_null() || pad.at("drill") == 0) return std::nullopt;
  Hole result{.name = pad.value("name", std::string{}),
              .center = {number(pad, "x"), number(pad, "y")},
              .diameter = number(pad, "drill")};
  if (result.diameter < 1e-6) throw std::invalid_argument("drill diameter must be positive");
  readSlot(pad, result);
  return result;
}

Shape bore(const Hole& hole)
{
  Shape result{.points = {hole.center}, .radius = hole.diameter / 2};
  if (hole.slot()) {
    const auto axis = hole.axis();
    result.points = {axis.first, axis.second};
  }
  return result;
}

std::vector<Point> polygon(const Shape& shape, double grow, Fit fit, int turn)
{
  const double radius = shape.radius + grow;
  const auto& points = shape.points;
  const auto count = points.size();
  if (radius <= tolerance) return points;
  std::vector<Point> result;
  const auto same = [](Point a, Point b) { return near(a[0], b[0]) && near(a[1], b[1]); };
  const auto add = [&](Point p) {
    if (result.empty() || !same(result.back(), p)) result.push_back(p);
  };
  // Direction of the outward normal of the edge that starts at corner i.
  const auto normal = [&](std::size_t i) {
    const Point a = points[i], b = points[(i + 1) % count];
    return std::atan2(a[0] - b[0], b[1] - a[1]);
  };
  for (std::size_t i = 0; i < count; ++i) {
    double from = 0, sweep = 2 * std::numbers::pi;
    if (count > 1) {
      from = normal((i + count - 1) % count);
      sweep = normal(i) - from;
      if (sweep < -1e-6) sweep += 2 * std::numbers::pi;
      sweep = std::max(sweep, 0.0);
    }
    const int pieces =
      std::max(1, static_cast<int>(std::ceil(sweep * turn / (2 * std::numbers::pi) - 1e-9)));
    const double part = sweep / pieces;
    const auto at = [&](double angle, double reach) {
      return Point{points[i][0] + reach * std::cos(angle), points[i][1] + reach * std::sin(angle)};
    };
    if (fit == Fit::within) {
      for (int k = 0; k <= pieces; ++k) add(at(from + k * part, radius));
      continue;
    }
    // Corners of the tangents. The first and last one lie on the straight edges.
    if (count > 1) add(at(from, radius));
    for (int k = 0; k < pieces; ++k) add(at(from + (k + 0.5) * part, radius / std::cos(part / 2)));
    if (count > 1) add(at(from + sweep, radius));
  }
  if (result.size() > 1 && same(result.front(), result.back())) result.pop_back();
  return result;
}

bool overlaps(const Shape& a, const Shape& b)
{
  const double reach = a.radius + b.radius;
  if (reach > tolerance)
    return coreDistance(edges(a.points), a.points.size() > 2, edges(b.points), b.points.size() > 2) <
           reach - tolerance;
  // Sharp convex polygons share an area if no edge of either one separates them.
  for (const auto *shape : {&a, &b})
    for (const auto& [p, q] : edges(shape->points)) {
      const Point n{q[1] - p[1], p[0] - q[0]};
      const double length = std::hypot(n[0], n[1]);
      if (length <= tolerance) continue;
      const auto span = [&](const Shape& other) {
        std::pair<double, double> result{std::numeric_limits<double>::infinity(),
                                         -std::numeric_limits<double>::infinity()};
        for (const auto& v : other.points) {
          const double along = (v[0] * n[0] + v[1] * n[1]) / length;
          result = {std::min(result.first, along), std::max(result.second, along)};
        }
        return result;
      };
      const auto first = span(a), second = span(b);
      if (std::min(first.second, second.second) - std::max(first.first, second.first) <= tolerance)
        return false;
    }
  return a.points.size() > 2 && b.points.size() > 2;
}

bool Outline::round() const
{
  return shapes.empty() && near(width, height) && near(corner, width / 2);
}

double Outline::enclosing() const
{
  if (!shapes.empty()) {
    double reach = 0;
    for (const auto& shape : shapes)
      for (const auto& p : shape.points) reach = std::max(reach, std::hypot(p[0], p[1]) + shape.radius);
    return 2 * reach;
  }
  return std::hypot(width - 2 * corner, height - 2 * corner) + 2 * corner;
}

Point Outline::extent() const
{
  if (!shapes.empty()) return {width / 2, height / 2};
  Point reach{corner, corner};
  const Point x = turned({width / 2 - corner, 0}, rotation),
              y = turned({0, height / 2 - corner}, rotation);
  for (const std::size_t axis : {0uz, 1uz})
    reach.at(axis) += std::abs(x.at(axis)) + std::abs(y.at(axis));
  return reach;
}

Outline normalized(Outline shape)
{
  if (!shape.shapes.empty()) return shape;
  shape.rotation = std::fmod(shape.rotation, 180.0);
  if (shape.rotation < 0) shape.rotation += 180;
  if (near(shape.rotation, 180) || near(shape.rotation, 0)) shape.rotation = 0;
  if (near(shape.rotation, 90)) {
    std::swap(shape.width, shape.height);
    shape.rotation = 0;
  }
  if (shape.round()) shape.rotation = 0;
  return shape;
}

Outline outline(const Json& pad)
{
  if (pad.contains("outline") && pad.at("outline").is_object() && pad.at("outline").contains("shapes"))
    return general(pad, pad.at("outline").at("shapes"));
  Outline shape{.center = {number(pad, "x"), number(pad, "y")}};
  if (!pad.contains("outline")) {
    shape.width = shape.height = number(pad, "diameter");
    shape.corner = shape.width / 2;
  } else {
    const auto& form = pad.at("outline");
    if (!form.is_object()) throw std::invalid_argument("pad outline must be an object");
    shape.width = number(form, "width");
    shape.height = number(form, "height");
    shape.corner = number(form, "corner");
    shape.rotation = number(form, "rotation");
    if (shape.corner < 0 || shape.corner > shape.narrow() / 2 + tolerance)
      throw std::invalid_argument("pad corner radius must be within half of the shorter side");
    if (!near(shape.enclosing(), number(pad, "diameter")))
      throw std::invalid_argument("pad diameter must enclose its outline");
  }
  if (shape.narrow() < 1e-6) throw std::invalid_argument("pad dimensions must be positive");
  return normalized(shape);
}

std::vector<Shape> shapes(const Outline& shape)
{
  if (shape.shapes.empty()) {
    const auto simple = core(shape);
    Shape result{.points = {simple.edges.front().first}, .radius = simple.radius};
    if (simple.filled)
      for (std::size_t i = 1; i < simple.edges.size(); ++i)
        result.points.push_back(simple.edges[i].first);
    else if (simple.edges.front().first != simple.edges.front().second)
      result.points.push_back(simple.edges.front().second);
    return {result};
  }
  auto result = shape.shapes;
  for (auto& item : result)
    for (auto& p : item.points) p = {p[0] + shape.center[0], p[1] + shape.center[1]};
  return result;
}

double gap(const std::vector<Shape>& a, const std::vector<Shape>& b)
{
  double result = std::numeric_limits<double>::infinity();
  for (const auto& x : a)
    for (const auto& y : b)
      result = std::min(result, coreDistance(edges(x.points), x.points.size() > 2, edges(y.points),
                                             y.points.size() > 2) -
                                  x.radius - y.radius);
  return result;
}

double depth(const std::vector<Shape>& copper, const Segment& axis)
{
  double best = -std::numeric_limits<double>::infinity();
  for (const auto& shape : copper) {
    double depth = std::numeric_limits<double>::infinity();
    for (const auto& p : {axis.first, axis.second}) {
      const auto outline = edges(shape.points);
      double distance = std::numeric_limits<double>::infinity();
      for (const auto& [a, b] : outline) distance = std::min(distance, segmentDistance(p, p, a, b));
      if (shape.points.size() < 3 || !inside(p, outline)) distance = -distance;
      depth = std::min(depth, distance + shape.radius);
    }
    best = std::max(best, depth);
  }
  return best;
}

Core core(const Outline& shape)
{
  if (!shape.shapes.empty()) {
    if (shape.shapes.size() > 1)
      throw std::invalid_argument("this check does not support pads with several shapes");
    auto single = shapes(shape).front();
    return {.edges = edges(single.points), .radius = single.radius, .filled = single.points.size() > 2};
  }
  const double w = std::max(0.0, shape.width / 2 - shape.corner);
  const double h = std::max(0.0, shape.height / 2 - shape.corner);
  const auto at = [&](double x, double y) {
    const Point p = turned({x, y}, shape.rotation);
    return Point{shape.center[0] + p[0], shape.center[1] + p[1]};
  };
  Core result{.edges = {}, .radius = shape.corner, .filled = false};
  if (w <= tolerance || h <= tolerance) {
    result.edges = {{at(-w, -h), at(w, h)}};
    if (w <= tolerance && h <= tolerance) result.edges = {{shape.center, shape.center}};
    return result;
  }
  const Point a = at(-w, -h), b = at(w, -h), c = at(w, h), d = at(-w, h);
  result.edges = {{a, b}, {b, c}, {c, d}, {d, a}};
  result.filled = true;
  return result;
}

bool inBounds(const Outline& shape, double width, double height)
{
  if (!shape.shapes.empty())
    return std::ranges::all_of(shapes(shape), [&](const Shape& item) {
      return std::ranges::all_of(item.points, [&](const Point& p) {
        return p[0] >= item.radius && p[1] >= item.radius && p[0] + item.radius <= width &&
               p[1] + item.radius <= height;
      });
    });
  const auto reach = shape.extent();
  return shape.center[0] - reach[0] >= 0 && shape.center[1] - reach[1] >= 0 &&
         shape.center[0] + reach[0] <= width && shape.center[1] + reach[1] <= height;
}

double coreDistance(const std::vector<Segment>& a, bool aFilled, const std::vector<Segment>& b,
                    bool bFilled)
{
  // Convex cores overlap if an edge crosses the other outline or a corner lies inside.
  if (aFilled)
    for (const auto& edge : b)
      if (inside(edge.first, a) || inside(edge.second, a)) return 0;
  if (bFilled)
    for (const auto& edge : a)
      if (inside(edge.first, b) || inside(edge.second, b)) return 0;
  double result = std::numeric_limits<double>::infinity();
  for (const auto& x : a)
    for (const auto& y : b)
      result = std::min(result, segmentDistance(x.first, x.second, y.first, y.second));
  return result;
}

std::vector<Capsule> capsules(const Json& pad)
{
  const auto shape = outline(pad);
  if (!shape.shapes.empty()) {
    std::vector<Capsule> result;
    for (const auto& item : shapes(shape)) {
      // Along the longest diagonal, wide enough for every other corner.
      Capsule best{.a = item.points.front(), .b = item.points.front(), .radius = 0};
      for (const auto& a : item.points)
        for (const auto& b : item.points)
          if (std::hypot(a[0] - b[0], a[1] - b[1]) >
              std::hypot(best.a[0] - best.b[0], best.a[1] - best.b[1]))
            best = {.a = a, .b = b, .radius = 0};
      for (const auto& p : item.points)
        best.radius = std::max(best.radius, segmentDistance(p, p, best.a, best.b));
      best.radius += item.radius;
      result.push_back(best);
    }
    return result;
  }
  const double half = shape.narrow() / 2, reach = std::max(shape.width, shape.height) / 2 - half;
  const Point along =
    turned(shape.width >= shape.height ? Point{reach, 0} : Point{0, reach}, shape.rotation);
  // The segment ends are at the centres of the largest circles that fit into the pad ends.
  const double free = half - shape.corner;
  return {{.a = {shape.center[0] - along[0], shape.center[1] - along[1]},
           .b = {shape.center[0] + along[0], shape.center[1] + along[1]},
           .radius = std::hypot(free, free) + shape.corner}};
}

std::string scad(const Outline& shape, double grow)
{
  if (!shape.shapes.empty()) {
    std::string text =
      "translate([" + fixed(shape.center[0]) + "," + fixed(shape.center[1]) + "]) union(){";
    for (const auto& item : shape.shapes) {
      std::string points;
      for (const auto& p : item.points)
        points += (points.empty() ? "[" : ",[") + fixed(p[0]) + "," + fixed(p[1]) + "]";
      const double radius = item.radius + grow;
      if (near(radius, 0)) text += "polygon([" + points + "]);";
      else text += "hull() for(p=[" + points + "]) translate(p) circle(r=" + fixed(radius) + ");";
    }
    return text + "}";
  }
  const double corner = shape.corner + grow;
  const std::string place =
    "translate([" + fixed(shape.center[0]) + "," + fixed(shape.center[1]) + "]) ";
  if (shape.round()) return place + "circle(d=" + fixed(2 * corner) + ");";
  const std::string turn = shape.rotation == 0 ? "" : "rotate(" + fixed(shape.rotation) + ") ";
  const double w = shape.width / 2 - shape.corner, h = shape.height / 2 - shape.corner;
  if (near(corner, 0))
    return place + turn + "square([" + fixed(2 * w) + "," + fixed(2 * h) + "],center=true);";
  return place + turn + "hull() for(x=[-1,1],y=[-1,1]) translate([x*" + fixed(w) + ",y*" + fixed(h) +
         "]) circle(d=" + fixed(2 * corner) + ");";
}

Aperture aperture(const Outline& shape, double grow)
{
  if (!shape.shapes.empty()) return {.shapes = gerberShapes(shape.shapes, grow)};
  if (shape.round()) return roundAperture(shape.width + 2 * grow);
  return {.width = shape.width + 2 * grow,
          .height = shape.height + 2 * grow,
          .corner = shape.corner + grow,
          .rotation = shape.rotation};
}

Aperture roundAperture(double diameter)
{
  return {.width = diameter, .height = diameter, .corner = diameter / 2, .rotation = 0};
}

std::string apertureText(int code, const Aperture& shape)
{
  const auto define = "%ADD" + std::to_string(code);
  if (!shape.shapes.empty()) {
    const auto name = "PAD" + std::to_string(code);
    return shapeMacro(name, shape.shapes) + define + name + "*%\n";
  }
  const double w = shape.width, h = shape.height, r = shape.corner;
  if (near(w, h) && near(r, w / 2)) return define + "C," + fixed(w) + "*%\n";
  const bool square = near(r, 0), oval = near(r, std::min(w, h) / 2);
  if (shape.rotation == 0 && (square || oval))
    return define + (square ? "R," : "O,") + fixed(w) + "X" + fixed(h) + "*%\n";
  // Macro of crossed rectangles (21) and corner circles (1), all turned about the aperture centre.
  const auto name = "PAD" + std::to_string(code);
  std::string text = "%AM" + name + "*";
  const auto rectangle = [&](double width, double height) {
    if (width > tolerance && height > tolerance)
      text += "21,1," + fixed(width) + "," + fixed(height) + ",0,0," + fixed(shape.rotation) + "*";
  };
  rectangle(w, h - 2 * r);
  if (!square) {
    rectangle(w - 2 * r, h);
    const double x = w / 2 - r, y = h / 2 - r;
    for (const double sx : {-1., 1.})
      for (const double sy : {-1., 1.}) {
        if ((near(x, 0) && sx > 0) || (near(y, 0) && sy > 0)) continue;
        text += "1,1," + fixed(2 * r) + "," + fixed(sx * x) + "," + fixed(sy * y) + "," +
                fixed(shape.rotation) + "*";
      }
  }
  return text + "%\n" + define + name + "*%\n";
}

std::vector<Hole> unplated(const Json& board)
{
  std::vector<Hole> result;
  if (!board.contains("drills")) return result;
  const auto& drills = board.at("drills");
  if (!drills.is_array() || drills.size() > 512)
    throw std::invalid_argument("drills must be an array with at most 512 items");
  for (const auto& item : drills) {
    if (!item.is_object() || !item.contains("name") || !item.at("name").is_string())
      throw std::invalid_argument("each unplated drill needs a name");
    result.push_back({.name = item.at("name").get<std::string>(),
                      .center = {number(item, "x"), number(item, "y")},
                      .diameter = number(item, "diameter")});
    readSlot(item, result.back());
    if (item.contains("net")) result.back().net = item.at("net").get<std::string>();
    if (result.back().diameter < 1e-6) throw std::invalid_argument("drill diameter must be positive");
  }
  return result;
}

void requireRound(const Json& board, std::string_view module)
{
  const Json empty = Json::array();
  for (const auto& pad : board.contains("pads") ? board.at("pads") : empty)
    if (pad.contains("outline") || pad.contains("oblong"))
      throw std::invalid_argument(std::string(module) + " supports round pads only. Pad " +
                                  pad.value("name", std::string("?")) +
                                  " has another shape. Use eda pcb or manufacture for this board");
  if (board.contains("drills") && !board.at("drills").empty())
    throw std::invalid_argument(std::string(module) +
                                " does not support unplated holes of custom footprints");
}

}  // namespace scadagent::pads
