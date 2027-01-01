#include "zones.h"
#include "agent.h"
#include "eda/project.h"
#include "multilayer/factory.h"
#include "pads/pads.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {
using Polygon = std::vector<Point>;
constexpr double eps = 1e-9;
void check(bool condition, const char *error)
{
  if (!condition) throw std::invalid_argument(error);
}
double dimension(const Json& x)
{
  check(x.is_number(), "Expected a dimension in mm");
  const auto d = x.get<double>();
  check(std::isfinite(d) && std::abs(d) < 10000, "Dimension outside Gerber 4.6 format");
  return d;
}
Point point(const Json& p)
{
  check(p.is_array() && p.size() == 2, "Expected [x,y]");
  return {dimension(p[0]), dimension(p[1])};
}
double orient(Point a, Point b, Point c)
{
  return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}
bool intersects(Point a, Point b, Point c, Point d)
{
  for (int i = 0; i < 2; ++i)
    if (std::max(a[i], b[i]) < std::min(c[i], d[i]) || std::max(c[i], d[i]) < std::min(a[i], b[i]))
      return false;
  return orient(a, b, c) * orient(a, b, d) <= 0 && orient(c, d, a) * orient(c, d, b) <= 0;
}
Polygon outline(const Json& points)
{
  check(points.is_array() && points.size() >= 3 && points.size() <= 256,
        "Expected 3-256 polygon vertices");
  Polygon p;
  for (const auto& item : points) p.push_back(point(item));
  if (p.front() == p.back()) p.pop_back();
  const auto n = p.size();
  double area = 0;
  for (std::size_t i = 0; i < n; ++i) {
    const auto a = p[i], b = p[(i + 1) % n];
    check(a != b, "Duplicate polygon vertex");
    area += orient({0, 0}, a, b);
    for (auto j = i + 2; j < n; ++j)
      if ((j + 1) % n != i) check(!intersects(a, b, p[j], p[(j + 1) % n]), "Polygon crosses itself");
  }
  check(std::abs(area) > eps, "Degenerate polygon");
  return p;
}
struct Edge {
  Point a, b;
  std::size_t mask;
  double x(double y) const { return a[0] + (b[0] - a[0]) * (y - a[1]) / (b[1] - a[1]); }
};
struct Tile {
  double y0, y1, left, right, topLeft, topRight;
  std::size_t parent;
  double area() const { return (right - left + topRight - topLeft) * (y1 - y0) / 2; }
};
double grid(double v)
{
  return std::round(v * 1e6) / 1e6;
}

class Fill
{
  std::vector<double> levels;
  std::vector<Edge> edges;
  std::size_t masks = 0;
  std::vector<Tile> tiles;
  std::vector<Point> anchors;
  std::size_t thermalCount = 0;
  std::size_t root(std::size_t id)
  {
    while (tiles[id].parent != id) {
      tiles[id].parent = tiles[tiles[id].parent].parent;
      id = tiles[id].parent;
    }
    return id;
  }
  // Split at every vertex and crossing. Within one strip the ordering of
  // edges is constant, so a boolean difference needs no rasterization.
  void strips()
  {
    for (std::size_t i = 0; i < edges.size(); ++i)
      for (auto j = i + 1; j < edges.size(); ++j) {
        const auto &a = edges[i], &b = edges[j];
        const double low = std::max(a.a[1], b.a[1]), high = std::min(a.b[1], b.b[1]);
        if (low >= high) continue;
        const double d0 = a.x(low) - b.x(low), d1 = a.x(high) - b.x(high);
        if (d0 * d1 < 0) levels.push_back(low + (high - low) * d0 / (d0 - d1));
        check(levels.size() <= 16384, "Too many zone intersections");
      }
    std::ranges::sort(levels);
    std::size_t previous = 0;
    for (std::size_t k = 1; k < levels.size(); ++k) {
      const double lo = levels[k - 1], hi = levels[k], mid = (lo + hi) / 2;
      if (grid(hi) <= grid(lo)) continue;
      std::vector<std::pair<double, std::size_t>> active;
      for (std::size_t i = 0; i < edges.size(); ++i)
        if (mid > edges[i].a[1] && mid < edges[i].b[1]) active.emplace_back(edges[i].x(mid), i);
      std::ranges::sort(active);
      std::vector<bool> inside(masks, false);
      int blocked = 0;
      const Edge *left = nullptr;
      const auto current = tiles.size();
      auto cursor = previous;
      for (const auto& item : active) {
        const auto& e = edges[item.second];
        if (e.mask) blocked += inside[e.mask] ? -1 : 1;
        inside[e.mask] = !inside[e.mask];
        const bool copper = inside[0] && blocked == 0;
        if (!left && copper) left = &e;
        if (!left || copper) continue;
        const auto id = tiles.size();
        const Tile t{.y0 = grid(lo),
                     .y1 = grid(hi),
                     .left = grid(left->x(lo)),
                     .right = grid(e.x(lo)),
                     .topLeft = grid(left->x(hi)),
                     .topRight = grid(e.x(hi)),
                     .parent = id};
        left = nullptr;
        if (t.area() <= 0) continue;
        check(id < 5000, "Too many Gerber regions");
        tiles.push_back(t);
        // A point contact is not a reliable copper connection.
        while (cursor < current && tiles[cursor].topRight <= t.left) ++cursor;
        for (auto j = cursor; j < current && tiles[j].topLeft < t.right; ++j) {
          const auto& prior = tiles[j];
          if (prior.y1 == t.y0 && std::min(t.right, prior.topRight) > std::max(t.left, prior.topLeft))
            tiles[root(id)].parent = root(j);
        }
      }
      previous = current;
    }
  }

public:
  void polygon(const Polygon& p)
  {
    check(edges.size() + p.size() <= 2048, "Zone edge budget exceeded");
    for (std::size_t i = 0; i < p.size(); ++i) {
      Point a = p[i], b = p[(i + 1) % p.size()];
      levels.push_back(a[1]);
      if (a[1] == b[1]) continue;
      if (a[1] > b[1]) std::swap(a, b);
      edges.push_back({.a = a, .b = b, .mask = masks});
    }
    ++masks;
  }
  void pad(Point center, double radius, bool same, double gap, double width)
  {
    const double x = center[0], y = center[1];
    if (same) {
      anchors.push_back(center);
      if (gap == 0) return;
      check(width > 0 && width < radius * 2,
            "Thermal spoke width must be positive and narrower than the pad");
      ++thermalCount;
      // Clear each quadrant except for two orthogonal copper spokes.
      const double h = width / 2, r = radius + gap;
      check(h * std::numbers::sqrt2 < r, "Spokes leave no thermal gap");
      const double angle = std::asin(h / r);
      const double step = (std::numbers::pi / 2 - 2 * angle) / 12;
      for (const double sx : {-1., 1.})
        for (const double sy : {-1., 1.}) {
          Polygon cut{{x + sx * h, y + sy * h}};
          const double outer = r / std::cos(step / 2);
          for (int i = 0; i <= 12; ++i) {
            const double a = angle + i * step;
            cut.push_back({x + sx * (i == 12 ? h : outer * std::cos(a)),
                           y + sy * (i == 0 ? h : outer * std::sin(a))});
          }
          polygon(cut);
        }
    } else {
      Polygon cut;
      // Circumscribed mask protects clearance between adjacent vertices.
      const double r = (radius + gap + 2e-6) / std::cos(std::numbers::pi / 32);
      for (int i = 0; i < 32; ++i) {
        const double a = i * std::numbers::pi / 16;
        cut.push_back({x + r * std::cos(a), y + r * std::sin(a)});
      }
      polygon(cut);
    }
  }
  void track(const Json& trace, double gap)
  {
    const double r = dimension(trace.at("width")) / 2 + gap + 2e-6;
    Point prior{};
    bool first = true;
    for (const auto& vertex : trace.at("points")) {
      const auto p = point(vertex);
      pad(p, r, false, 0, 0);
      if (!first) {
        const double dx = p[0] - prior[0], dy = p[1] - prior[1], len = std::hypot(dx, dy);
        check(len > eps, "Zero-length track");
        const double u = r * dy / len, v = -r * dx / len;
        polygon({{p[0] + u, p[1] + v},
                 {p[0] - u, p[1] - v},
                 {prior[0] - u, prior[1] - v},
                 {prior[0] + u, prior[1] + v}});
      }
      prior = p;
      first = false;
    }
  }
  Json render(bool remove, double minimum, std::string base, bool components)
  {
    strips();
    struct Island {
      double area = 0;
      bool anchored = false;
    };
    std::map<std::size_t, Island> islands;
    for (std::size_t i = 0; i < tiles.size(); ++i) {
      const auto& t = tiles[i];
      auto& island = islands[root(i)];
      island.area += t.area();
      for (const auto& p : anchors) {
        if (p[1] < t.y0 || p[1] > t.y1) continue;
        const double f = (p[1] - t.y0) / (t.y1 - t.y0);
        if (p[0] >= std::lerp(t.left, t.topLeft, f) && p[0] <= std::lerp(t.right, t.topRight, f))
          island.anchored = true;
      }
    }
    const auto discard = [&](const Island& item) {
      return item.area + eps < minimum || (remove && !item.anchored);
    };
    Json regions = Json::array(), groups = Json::array();
    double area = 0;
    std::string text;
    for (std::size_t i = 0; i < tiles.size(); ++i) {
      const auto& t = tiles[i];
      if (discard(islands.at(root(i)))) continue;
      Polygon poly{{t.left, t.y0}, {t.right, t.y0}, {t.topRight, t.y1}, {t.topLeft, t.y1}};
      if (t.left == t.right) poly.erase(poly.begin());
      if (t.topLeft == t.topRight) poly.pop_back();
      regions.push_back(poly);
      if (components) groups.push_back(root(i));
      area += t.area();
      text += "G36*\n";
      poly.push_back(poly.front());
      bool first = true;
      for (const auto& p : poly) {
        text += "X" + std::to_string(std::llround(p[0] * 1e6)) + "Y" +
                std::to_string(std::llround(p[1] * 1e6)) + (first ? "D02*\n" : "D01*\n");
        first = false;
      }
      text += "G37*\n";
    }
    const bool valid = !regions.empty();
    check(base.ends_with("M02*\n"), "Missing Gerber terminator");
    base.insert(base.size() - 5, "%LPD*%\nG01*\n" + text);
    check(base.size() <= 1024uz * 1024, "Reduce Gerber layer size");
    Json result{{"valid", valid},
                {"regions", std::move(regions)},
                {"islandCount", islands.size()},
                {"thermalCount", thermalCount},
                {"areaMm2", area},
                {"removedCount", std::ranges::count_if(
                                   islands, [&](const auto& item) { return discard(item.second); })}};
    if (components) result["groups"] = std::move(groups);
    if (valid) result["gerber"] = std::move(base);
    else result["reason"] = "No copper remains after clipping and island removal";
    return result;
  }
};
}  // namespace

Json zones(const Json& args)
{
  return zoneTiles(args, nullptr);
}
Json zoneTiles(const Json& args, const Json& reservations)
{
  check(args.contains("board") != args.contains("project"), "Supply board or project");
  const auto board =
    args.contains("board")
      ? args.at("board")
      : pcb(
          execute({{"action", "inspect"}, {"project", args.at("project")}}).at("report").at("assembly"))
          .at("expanded");
  pads::requireRound(board, "zones");
  const auto& rawLayer = args.at("layer");
  check(rawLayer.is_number_integer() && rawLayer >= 1 && rawLayer <= 8, "Layer outside stack");
  const int layer = rawLayer.get<int>();
  const auto net = args.at("net").get<std::string>();
  check(!net.empty(), "Missing net");
  const auto files = multilayerFiles(board);
  const int count = board.at("layers").get<int>();
  check(layer <= count, "Layer outside stack");
  const double width = dimension(board.at("width")), height = dimension(board.at("height"));
  const auto read = [&](const char *key, double fallback) {
    return args.contains(key) ? dimension(args.at(key)) : fallback;
  };
  const double c = read("clearance", board.value("clearance", 0.2)), gap = read("thermalGap", 0.3),
               spoke = read("spokeWidth", 0.25), minimum = read("minAreaMm2", 0);
  check(c >= 0 && gap >= 0 && spoke > 0 && minimum >= 0, "Invalid clearance, gap, width or area");
  Fill fill;
  const auto poly = outline(args.at("points"));
  for (const auto& p : poly)
    check(p[0] >= 0 && p[0] <= width && p[1] >= 0 && p[1] <= height, "Polygon outside board");
  fill.polygon(poly);
  const Json empty = Json::array();
  const auto& keepouts = args.contains("keepouts") ? args.at("keepouts") : empty;
  check(keepouts.is_array() && keepouts.size() <= 128, "Expected up to 128 keepouts");
  for (const auto& item : keepouts) fill.polygon(outline(item));
  for (const auto& reserve : reservations) {
    const auto boundary = outline(reserve.at("points"));
    fill.polygon(boundary);
    if (reserve.at("net") != net) {
      const double margin = std::max(c, dimension(reserve.at("clearance")));
      if (margin > 0) {
        Json closed = boundary;
        closed.push_back(boundary.front());
        fill.track({{"points", std::move(closed)}, {"width", 2 * margin}}, 0);
      }
    }
  }
  for (const auto& plane : board.value("planes", empty))
    check(plane.at("layer") != layer, "Replace existing plane before filling this layer");
  bool known = false;
  for (const auto *key : {"pads", "vias"}) {
    for (const auto& item : board.value(key, empty)) {
      const bool same = item.at("net") == net;
      known = known || same;
      if (std::string_view(key) == "vias") {
        if (layer < item.value("fromLayer", 1) || layer > item.value("toLayer", count)) continue;
      } else if (item.value("drill", 0.0) == 0 && item.value("layer", 1) != layer) continue;
      fill.pad({dimension(item.at("x")), dimension(item.at("y"))}, dimension(item.at("diameter")) / 2,
               same, same ? gap : c, spoke);
    }
  }
  for (const auto& trace : board.value("traces", empty)) {
    if (trace.at("net") == net) known = true;
    else if (trace.value("layer", 1) == layer) fill.track(trace, c);
  }
  check(known || !args.contains("project"), "No conductor for zone net on project board");
  auto result =
    fill.render(args.value("removeIslands", false), minimum,
                files.at("copperLayers").at(layer - 1).get<std::string>(), !reservations.is_null());
  result["net"] = net;
  result["layer"] = layer;
  return result;
}
}  // namespace scadagent::eda
