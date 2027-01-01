#include "pads/pads.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iomanip>
#include <ios>
#include <limits>
#include <numbers>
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
}  // namespace

bool Outline::round() const
{
  return near(width, height) && near(corner, width / 2);
}

double Outline::enclosing() const
{
  return std::hypot(width - 2 * corner, height - 2 * corner) + 2 * corner;
}

Point Outline::extent() const
{
  Point reach{corner, corner};
  const Point x = turned({width / 2 - corner, 0}, rotation),
              y = turned({0, height / 2 - corner}, rotation);
  for (const std::size_t axis : {0uz, 1uz})
    reach.at(axis) += std::abs(x.at(axis)) + std::abs(y.at(axis));
  return reach;
}

Outline normalized(Outline shape)
{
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

Core core(const Outline& shape)
{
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

Capsule capsule(const Json& pad)
{
  const auto shape = outline(pad);
  const double half = shape.narrow() / 2, reach = std::max(shape.width, shape.height) / 2 - half;
  const Point along =
    turned(shape.width >= shape.height ? Point{reach, 0} : Point{0, reach}, shape.rotation);
  // The segment ends are at the centres of the largest circles that fit into the pad ends.
  const double free = half - shape.corner;
  return {.a = {shape.center[0] - along[0], shape.center[1] - along[1]},
          .b = {shape.center[0] + along[0], shape.center[1] + along[1]},
          .radius = std::hypot(free, free) + shape.corner};
}

std::string scad(const Outline& shape, double grow)
{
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
    if (result.back().diameter < 1e-6) throw std::invalid_argument("drill diameter must be positive");
  }
  return result;
}

void requireRound(const Json& board, std::string_view module)
{
  const Json empty = Json::array();
  for (const auto& pad : board.contains("pads") ? board.at("pads") : empty)
    if (pad.contains("outline"))
      throw std::invalid_argument(std::string(module) + " supports round pads only. Pad " +
                                  pad.value("name", std::string("?")) +
                                  " has another shape. Use eda pcb or manufacture for this board");
  if (board.contains("drills") && !board.at("drills").empty())
    throw std::invalid_argument(std::string(module) +
                                " does not support unplated holes of custom footprints");
}

}  // namespace scadagent::pads
