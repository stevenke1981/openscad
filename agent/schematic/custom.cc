#include "schematic/custom.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iomanip>
#include <ios>
#include <limits>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::custom_symbol {
namespace {
constexpr double scale = 8;     // pixels per mm, so the usual 2.54 mm pin pitch leaves room for a label
constexpr double letter = 9.8;  // advance of the 16 px monospace net labels

std::string escape(const std::string& raw)
{
  std::string result;
  for (const char c : raw) {
    if (c == '&') result += "&amp;";
    else if (c == '<') result += "&lt;";
    else if (c == '>') result += "&gt;";
    else if (static_cast<unsigned char>(c) < 32) result += ' ';
    else result += c;
  }
  return result;
}

std::string num(double value)
{
  std::ostringstream out;
  out << std::fixed << std::setprecision(2) << (std::abs(value) < 0.005 ? 0.0 : value);
  return out.str();
}

struct Bounds {
  double left = std::numeric_limits<double>::infinity(), top = left, right = -left, bottom = -left;
  void add(double x, double y)
  {
    left = std::min(left, x);
    right = std::max(right, x);
    top = std::min(top, y);
    bottom = std::max(bottom, y);
  }
};

// Pin end at the wire and direction from there to the body, in pixels with Y down.
struct Lead {
  double x, y, dx, dy, length;
};
Lead lead(const Json& pin)
{
  static constexpr std::array<std::pair<int, int>, 4> directions{{{1, 0}, {0, -1}, {-1, 0}, {0, 1}}};
  const auto turn = static_cast<std::size_t>(std::lround(pin.at("rotation").get<double>() / 90)) % 4;
  return {.x = pin.at("x").get<double>() * scale,
          .y = -pin.at("y").get<double>() * scale,
          .dx = static_cast<double>(directions.at(turn).first),
          .dy = static_cast<double>(directions.at(turn).second),
          .length = pin.at("length").get<double>() * scale};
}

bool belongs(const Json& item, int unit)
{
  return (item.at("unit") == 0 || item.at("unit") == unit) &&
         (item.at("style") == 0 || item.at("style") == 1);
}

void text(std::ostringstream& svg, double x, double y, const std::string& value, const char *style,
          const char *anchor, bool upright = false)
{
  svg << "<text x='" << num(x) << "' y='" << num(y) << "' class='" << style << "' text-anchor='"
      << anchor << "'";
  if (upright) svg << " transform='rotate(-90 " << num(x) << " " << num(y) << ")'";
  svg << ">" << escape(value) << "</text>\n";
}

// Circle through three points, or nothing for points on a line.
bool circumcircle(const std::array<Point, 3>& p, Point& centre, double& radius)
{
  const double ax = p[1][0] - p[0][0], ay = p[1][1] - p[0][1], bx = p[2][0] - p[0][0],
               by = p[2][1] - p[0][1];
  const double d = 2 * (ax * by - ay * bx);
  if (std::abs(d) < 1e-9) return false;
  const double a = ax * ax + ay * ay, b = bx * bx + by * by;
  const double ux = (by * a - ay * b) / d, uy = (ax * b - bx * a) / d;
  centre = {p[0][0] + ux, p[0][1] + uy};
  radius = std::hypot(ux, uy);
  return true;
}

int unitCount(const Json& symbol)
{
  int units = 1;
  for (const auto *group : {"pins", "graphics"})
    for (const auto& item : symbol.at(group)) units = std::max(units, item.at("unit").get<int>());
  return units;
}

// Outline of a graphic as points in mm with Y down. Curves become 24 segments per turn.
std::vector<Point> flatten(const Json& item)
{
  const auto kind = item.at("kind").get<std::string>();
  const auto at = [&](const char *x, const char *y) {
    return Point{item.at(x).get<double>(), -item.at(y).get<double>()};
  };
  constexpr double step = std::numbers::pi / 12;
  std::vector<Point> result;
  if (kind == "rectangle") {
    const auto a = at("x1", "y1"), b = at("x2", "y2");
    return {a, {b[0], a[1]}, b, {a[0], b[1]}, a};
  }
  if (kind == "circle") {
    const auto c = at("x", "y");
    const double r = item.at("radius");
    for (int i = 0; i <= 24; ++i)
      result.push_back({c[0] + r * std::cos(i * step), c[1] + r * std::sin(i * step)});
    return result;
  }
  if (kind == "arc") {
    const std::array<Point, 3> p{at("x1", "y1"), at("xm", "ym"), at("x2", "y2")};
    Point centre{};
    double radius = 0;
    if (!circumcircle(p, centre, radius)) return {p[0], p[1], p[2]};
    const auto angle = [&](const Point& q) { return std::atan2(q[1] - centre[1], q[0] - centre[0]); };
    const double start = angle(p[0]);
    const auto turn = [&](const Point& q) {
      const double value = angle(q) - start;
      return value < 0 ? value + 2 * std::numbers::pi : value;
    };
    const double end = turn(p[2]);
    const double sweep = turn(p[1]) <= end ? end : end - 2 * std::numbers::pi;
    const int count = std::max(2, static_cast<int>(std::ceil(std::abs(sweep) / step)));
    for (int i = 0; i <= count; ++i)
      result.push_back({centre[0] + radius * std::cos(start + sweep * i / count),
                        centre[1] + radius * std::sin(start + sweep * i / count)});
    return result;
  }
  for (const auto& point : item.at("points"))
    result.push_back({point[0].get<double>(), -point[1].get<double>()});
  return result;
}

void graphic(std::ostringstream& svg, const Json& item, Bounds& bounds)
{
  const auto kind = item.at("kind").get<std::string>();
  const auto at = [&](const char *x, const char *y) {
    const Point p{item.at(x).get<double>() * scale, -item.at(y).get<double>() * scale};
    bounds.add(p[0], p[1]);
    return p;
  };
  if (kind == "text") {
    const auto p = at("x", "y");
    text(svg, p[0], p[1] + 5, item.at("text").get<std::string>(), "pin", "middle",
         std::lround(item.at("rotation").get<double>() / 90) % 2 != 0);
    return;
  }
  const auto fill = item.at("fill").get<std::string>();
  const std::string style = std::string("class='symbol' style='fill:") +
                            (fill == "background" ? "#fff8dc"
                             : fill == "outline"  ? "#172c45"
                                                  : "none") +
                            "'";
  if (kind == "rectangle") {
    const auto a = at("x1", "y1"), b = at("x2", "y2");
    svg << "<rect " << style << " x='" << num(std::min(a[0], b[0])) << "' y='"
        << num(std::min(a[1], b[1])) << "' width='" << num(std::abs(a[0] - b[0])) << "' height='"
        << num(std::abs(a[1] - b[1])) << "'/>\n";
  } else if (kind == "circle") {
    const auto c = at("x", "y");
    const double r = item.at("radius").get<double>() * scale;
    bounds.add(c[0] - r, c[1] - r);
    bounds.add(c[0] + r, c[1] + r);
    svg << "<circle " << style << " cx='" << num(c[0]) << "' cy='" << num(c[1]) << "' r='" << num(r)
        << "'/>\n";
  } else if (kind == "arc") {
    const std::array<Point, 3> p{at("x1", "y1"), at("xm", "ym"), at("x2", "y2")};
    svg << "<path " << style << " d='M" << num(p[0][0]) << " " << num(p[0][1]);
    Point centre{};
    double radius = 0;
    if (circumcircle(p, centre, radius)) {
      const auto side = [](const Point& a, const Point& b, const Point& c) {
        return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
      };
      // The arc is the large one if its middle lies on the centre's side of the chord.
      const bool large = side(p[0], p[2], p[1]) * side(p[0], p[2], centre) > 0;
      const bool sweep = side(p[0], p[1], p[2]) > 0;
      svg << "A" << num(radius) << " " << num(radius) << " 0 " << large << " " << sweep << " ";
    } else svg << "L";
    svg << num(p[2][0]) << " " << num(p[2][1]) << "'/>\n";
  } else {
    svg << "<path " << style << " d='";
    const char *step = "M";
    for (const auto& point : item.at("points")) {
      const double x = point[0].get<double>() * scale, y = -point[1].get<double>() * scale;
      bounds.add(x, y);
      svg << step << num(x) << " " << num(y);
      step = "L";
    }
    svg << "'/>\n";
  }
}
}  // namespace

Json lines(const Json& symbol)
{
  constexpr double size = 4;
  Json strokes = Json::array(), pins = Json::array();
  Bounds all;
  double shift = 0;
  for (int unit = 1; unit <= unitCount(symbol); ++unit) {
    // Collect one unit around its own origin, then move it beside the previous one.
    std::vector<std::vector<Point>> drawn;
    std::vector<std::pair<Lead, const Json *>> leads;
    Bounds bounds;
    for (const auto& item : symbol.at("graphics"))
      if (belongs(item, unit) && item.at("kind") != "text") drawn.push_back(flatten(item));
    for (const auto& pin : symbol.at("pins"))
      if (belongs(pin, unit)) leads.emplace_back(lead(pin), &pin);
    for (const auto& line : drawn)
      for (const auto& p : line) bounds.add(p[0], p[1]);
    for (const auto& [at, pin] : leads) {
      (void)pin;
      bounds.add(at.x / scale, at.y / scale);
      bounds.add((at.x + at.dx * at.length) / scale, (at.y + at.dy * at.length) / scale);
    }
    if (drawn.empty() && leads.empty()) continue;
    const double move = unit == 1 ? 0 : shift - bounds.left;
    const auto place = [&](double x, double y) {
      const Point p{(x + move) * size, y * size};
      all.add(p[0], p[1]);
      return p;
    };
    for (const auto& line : drawn) {
      Json points = Json::array();
      for (const auto& p : line) points.push_back(place(p[0], p[1]));
      strokes.push_back(std::move(points));
    }
    for (const auto& [at, pin] : leads) {
      const auto tip = place(at.x / scale, at.y / scale),
                 body = place((at.x + at.dx * at.length) / scale, (at.y + at.dy * at.length) / scale);
      pins.push_back({{"number", pin->at("number")},
                      {"name", pin->at("name")},
                      {"x", tip[0]},
                      {"y", tip[1]},
                      {"bodyX", body[0]},
                      {"bodyY", body[1]}});
    }
    shift = bounds.right + move + 10;
  }
  return {{"strokes", strokes}, {"pins", pins},       {"left", all.left},
          {"top", all.top},     {"right", all.right}, {"bottom", all.bottom}};
}

Drawing draw(const Json& part, int top)
{
  const auto& symbol = part.at("symbol");
  std::map<std::string, const Json *> nets;
  for (const auto& pin : part.at("pins")) nets[pin.at("number").get<std::string>()] = &pin;
  const int units = unitCount(symbol);
  const auto name = part.at("name").get<std::string>();
  const double nameOffset = symbol.at("pinNameOffset").get<double>() * scale;
  const bool showNames = symbol.at("hidePinNames") != true;
  const bool showNumbers = symbol.at("hidePinNumbers") != true;
  Drawing result;
  double left = 40;
  for (int unit = 1; unit <= units; ++unit) {
    std::ostringstream body;
    Bounds bounds;
    bool used = false;
    for (const auto& item : symbol.at("graphics")) {
      if (!belongs(item, unit)) continue;
      used = used || units == 1 || item.at("unit") == unit;
      graphic(body, item, bounds);
    }
    std::set<std::pair<double, double>> labelled;
    for (const auto& pin : symbol.at("pins")) {
      if (!belongs(pin, unit)) continue;
      used = true;
      const auto at = lead(pin);
      const auto number = pin.at("number").get<std::string>();
      const auto& wired = *nets.at(number);
      const double ex = at.x + at.dx * at.length, ey = at.y + at.dy * at.length;
      const bool upright = at.dy != 0;
      bounds.add(at.x, at.y);
      bounds.add(ex, ey);
      body << "<path class='symbol' d='M" << num(at.x) << " " << num(at.y) << "L" << num(ex) << " "
           << num(ey) << "'/>\n";
      if (showNumbers)
        text(body, (at.x + ex) / 2 - (upright ? 5 : 0), (at.y + ey) / 2 - (upright ? 0 : 5), number,
             "pin", "middle", upright);
      const auto label = pin.at("name").get<std::string>();
      if (showNames && !label.empty() && label != "~") {
        if (nameOffset > 0)
          text(body, ex + at.dx * nameOffset + (upright ? 5 : 0),
               ey + at.dy * nameOffset + (upright ? 0 : 5), label, "pin",
               at.dx > 0 || at.dy < 0 ? "start" : "end", upright);
        else
          text(body, (at.x + ex) / 2 + (upright ? 14 : 0), (at.y + ey) / 2 + (upright ? 0 : 15), label,
               "pin", "middle", upright);
      }
      if (!labelled.emplace(at.x, at.y).second) continue;  // stacked pins share their label
      if (wired.at("noConnect") == true) {
        body << "<path class='leader' d='M" << num(at.x - 6) << " " << num(at.y - 6)
             << "l12 12m0 -12l-12 12'/>\n";
        continue;
      }
      const auto net = wired.at("net").get<std::string>();
      const double reach = 10 + letter * static_cast<double>(net.size());
      body << "<circle class='node' cx='" << num(at.x) << "' cy='" << num(at.y) << "' r='4'/>\n";
      // The label continues the pin away from the body.
      text(body, at.x - at.dx * 10 + (upright ? 5 : 0), at.y - at.dy * 10 + (upright ? 0 : 5), net,
           "net", at.dx > 0 || at.dy < 0 ? "end" : "start", upright);
      bounds.add(at.x - at.dx * reach, at.y - at.dy * reach);
    }
    if (!used) continue;
    const std::string heading =
      units == 1 ? name
                 : name + (unit <= 26 ? std::string(1, static_cast<char>('A' + unit - 1))
                                      : "." + std::to_string(unit));
    const auto value = part.at("value").get<std::string>();
    const double headingWidth = 13.0 * static_cast<double>(std::max(heading.size(), value.size()));
    const double width = std::max(bounds.right - bounds.left, headingWidth) + 30;
    const double height = bounds.bottom - bounds.top + 90;
    std::ostringstream block;
    text(block, left + width / 2, top + 24, heading, "name", "middle");
    text(block, left + width / 2, top + 48, value, "value", "middle");
    block << "<g transform='translate(" << num(left + width / 2 - (bounds.left + bounds.right) / 2)
          << " " << num(top + 66 - bounds.top) << ")'>\n"
          << body.str() << "</g>\n";
    result.svg += block.str();
    left += width + 30;
    result.height = std::max(result.height, static_cast<int>(std::ceil(height)));
  }
  result.width = static_cast<int>(std::ceil(left + 10));
  return result;
}

}  // namespace scadagent::custom_symbol
