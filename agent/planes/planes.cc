#include "planes.h"
#include "agent.h"
#include "eda/project.h"
#include "multilayer/factory.h"
#include "pads/pads.h"
#include "zones/zones.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {
using Polygon = std::vector<Point>;
void require(bool ok, const char *message)
{
  if (!ok) throw std::invalid_argument(message);
}
class Graph
{
  std::vector<std::size_t> parent;
  std::vector<bool> anchored;

public:
  std::size_t node(bool pad = false)
  {
    const auto n = parent.size();
    parent.push_back(n);
    anchored.push_back(pad);
    return n;
  }
  std::size_t root(std::size_t n)
  {
    while (parent[n] != n) {
      parent[n] = parent[parent[n]];
      n = parent[n];
    }
    return n;
  }
  void join(std::size_t a, std::size_t b)
  {
    a = root(a);
    b = root(b);
    parent[b] = a;
    anchored[a] = anchored[a] || anchored[b];
  }
  bool connected(std::size_t n) { return anchored[root(n)]; }
};
struct Metal {
  std::string net;
  int low, high;
  std::size_t node;
  Point a, b;
  double radius;
  // Outline of a pad that is not a disc. a and b are then its position and radius is unused.
  std::vector<pads::Shape> copper{};
  std::vector<pads::Shape> shapes() const
  {
    if (!copper.empty()) return copper;
    return {{.points = a == b ? Polygon{a} : Polygon{a, b}, .radius = radius}};
  }
};
struct Region {
  std::size_t fill, node;
  Polygon p;
};
double side(Point a, Point b, Point p)
{
  return (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]);
}
double area(const Polygon& p)
{
  double twice = 0;
  for (std::size_t i = 2; i < p.size(); ++i) twice += side(p[0], p[i - 1], p[i]);
  return std::abs(twice) * 0.5;
}
// zoneTiles returns convex counter-clockwise trapezoids or triangles.
// Point tangency alone does not establish a connection.
bool meets(const Polygon& p, const Metal& m)
{
  if (!m.copper.empty()) {
    const pads::Shape region{.points = p, .radius = 0};
    return std::ranges::any_of(m.copper,
                               [&](const pads::Shape& shape) { return pads::overlaps(region, shape); });
  }
  bool inside = true;
  for (std::size_t i = 0; i < p.size(); ++i) {
    const auto a = p[i], b = p[(i + 1) % p.size()];
    if (segmentDistance(a, b, m.a, m.b) < m.radius - 1e-9) return true;
    if (side(a, b, m.a) < 0) inside = false;
  }
  return inside;
}
bool sharedEdge(const Polygon& a, const Polygon& b)
{
  for (std::size_t i = 0; i < a.size(); ++i) {
    const auto p = a[i], q = a[(i + 1) % a.size()];
    const auto axis = std::abs(q[0] - p[0]) > std::abs(q[1] - p[1]) ? 0uz : 1uz;
    for (std::size_t j = 0; j < b.size(); ++j) {
      const auto r = b[j], s = b[(j + 1) % b.size()];
      if (std::abs(side(p, q, r)) > 1e-10 || std::abs(side(p, q, s)) > 1e-10) continue;
      if (std::min(std::max(p[axis], q[axis]), std::max(r[axis], s[axis])) >
          std::max(std::min(p[axis], q[axis]), std::min(r[axis], s[axis])) + 1e-9)
        return true;
    }
  }
  return false;
}
std::vector<Metal> conductors(const Json& board, Graph& graph)
{
  std::vector<Metal> result;
  const int count = board.at("layers");
  for (const auto *key : {"pads", "vias", "traces"}) {
    if (!board.contains(key)) continue;
    const bool pad = std::string_view(key) == "pads";
    for (const auto& part : board.at(key)) {
      const auto net = part.at("net").get<std::string>();
      const int layer = part.value("layer", 1);
      const auto node = graph.node(pad);
      if (part.contains("points")) {
        const auto points = part.at("points").get<Polygon>();
        for (std::size_t i = 1; i < points.size(); ++i)
          result.push_back({.net = net,
                            .low = layer,
                            .high = layer,
                            .node = node,
                            .a = points[i - 1],
                            .b = points[i],
                            .radius = part.at("width").get<double>() / 2});
      } else {
        const bool smd = pad && part.value("drill", 0.) == 0;
        const Point center{part.at("x"), part.at("y")};
        std::vector<pads::Shape> copper;
        if (pad) {
          // The enclosing circle of another pad would connect copper that never touches it.
          const auto outline = pads::outline(part);
          if (!outline.round()) copper = pads::shapes(outline);
        }
        result.push_back({.net = net,
                          .low = smd ? layer : part.value("fromLayer", 1),
                          .high = smd ? layer : part.value("toLayer", count),
                          .node = node,
                          .a = center,
                          .b = center,
                          .radius = part.at("diameter").get<double>() / 2,
                          .copper = std::move(copper)});
      }
      require(result.size() <= 2048, "Too many plane connectivity segments");
    }
  }
  for (const auto& m : result)
    for (const auto& n : result)
      if (m.node < n.node && m.net == n.net && m.low <= n.high && n.low <= m.high) {
        bool touch = false;
        if (m.copper.empty() && n.copper.empty())
          touch = segmentDistance(m.a, m.b, n.a, n.b) < m.radius + n.radius - 1e-9;
        else
          for (const auto& first : m.shapes())
            for (const auto& second : n.shapes()) touch = touch || pads::overlaps(first, second);
        if (touch) graph.join(m.node, n.node);
      }
  return result;
}
std::string contour(const Polygon& p)
{
  std::string out = "G36*\n";
  for (std::size_t i = 0; i <= p.size(); ++i) {
    const auto& point = p[i % p.size()];
    out += "X" + std::to_string(std::llround(point[0] * 1e6)) + "Y" +
           std::to_string(std::llround(point[1] * 1e6)) + (i == 0 ? "D02*\n" : "D01*\n");
  }
  return out + "G37*\n";
}
}  // namespace

Json planes(const Json& args)
{
  require(args.contains("board") != args.contains("project"), "Supply a board or project");
  const auto board =
    args.contains("board")
      ? args.at("board")
      : pcb(
          execute({{"action", "inspect"}, {"project", args.at("project")}}).at("report").at("assembly"))
          .at("expanded");
  auto specs = args.at("zones");
  require(specs.is_array() && !specs.empty() && specs.size() <= 32, "Supply 1 to 32 zones");
  std::set<std::string> ids;
  for (auto& spec : specs) {
    const auto id = spec.at("id").get<std::string>();
    require(!id.empty() && ids.insert(id).second, "Zone id must be unique and nonempty");
    require(!spec.contains("board") && !spec.contains("project"), "Nested board is not allowed");
    if (!spec.contains("priority")) spec["priority"] = 0;
    require(spec.at("priority").is_number_integer(), "Expected integer priority");
    if (!spec.contains("clearance")) spec["clearance"] = board.value("clearance", 0.2);
  }
  std::ranges::sort(specs.get_ref<Json::array_t&>(), [](const Json& a, const Json& b) {
    return a.at("priority") == b.at("priority") ? a.at("id") < b.at("id")
                                                : a.at("priority") > b.at("priority");
  });
  const auto selected = args.contains("layer") ? args.at("layer") : specs.front().at("layer");
  require(selected.is_number_integer() && selected >= 1 && selected <= board.at("layers"),
          "Invalid Gerber layer");
  auto gerber =
    multilayerFiles(board).at("copperLayers").at(selected.get<std::size_t>() - 1).get<std::string>();
  require(gerber.ends_with("M02*\n"), "Missing Gerber terminator");
  gerber.resize(gerber.size() - 5);
  gerber += "%LPD*%\nG01*\n";
  Graph graph;
  const auto metals = conductors(board, graph);
  std::vector<Region> regions;
  Json fills = Json::array();
  std::vector<std::map<std::size_t, std::size_t>> groups(specs.size());
  std::map<int, Json> occupied;
  for (const auto& spec : specs) {
    const auto index = fills.size();
    auto request = spec;
    request["board"] = board;
    request["removeIslands"] = false;
    auto& used = occupied[spec.at("layer").get<int>()];
    if (used.is_null()) used = Json::array();
    const auto fill = zoneTiles(request, used);
    used.push_back(spec);
    const auto& polys = fill.at("regions");
    require(regions.size() + polys.size() <= 5000, "Reduce plane complexity");

    for (std::size_t i = 0; i < polys.size(); ++i) {
      const auto key = fill.at("groups").at(i).get<std::size_t>();
      auto& nodes = groups[index];
      if (!nodes.contains(key)) nodes[key] = graph.node();
      Region r{.fill = index, .node = nodes.at(key), .p = polys[i].get<Polygon>()};
      for (const auto& m : metals)
        if (m.net == spec.at("net").get_ref<const std::string&>() && m.low <= spec.at("layer") &&
            m.high >= spec.at("layer") && meets(r.p, m))
          graph.join(r.node, m.node);
      for (const auto& old : regions) {
        if (old.fill == index) continue;
        const auto& other = specs.at(old.fill);
        if (other.at("layer") == spec.at("layer") && other.at("net") == spec.at("net") &&
            sharedEdge(old.p, r.p))
          graph.join(r.node, old.node);
      }
      regions.push_back(std::move(r));
    }
    fills.push_back({{"id", spec.at("id")},
                     {"priority", spec.at("priority")},
                     {"net", spec.at("net")},
                     {"layer", spec.at("layer")},
                     {"regions", Json::array()},
                     {"islandCount", fill.at("islandCount")},
                     {"removedCount", fill.at("removedCount")},
                     {"thermalCount", 0},
                     {"areaMm2", 0.}});
  }
  double total = 0;
  std::size_t removed = 0;
  bool exported = false;
  for (std::size_t i = 0; i < specs.size(); ++i) {
    auto count = fills.at(i).at("removedCount").get<std::size_t>();
    if (specs.at(i).value("removeIslands", true))
      for (const auto& group : groups[i])
        if (!graph.connected(group.second)) ++count;
    fills[i]["removedCount"] = count;
    removed += count;
  }
  std::vector<std::set<std::size_t>> thermals(specs.size());
  for (const auto& r : regions) {
    if (!graph.connected(r.node) && specs.at(r.fill).value("removeIslands", true)) continue;
    auto& fill = fills[r.fill];
    fill["regions"].push_back(r.p);
    if (specs.at(r.fill).value("thermalGap", 0.3) > 0) {
      for (const auto& m : metals)
        if (m.a == m.b && m.net == fill.at("net").get_ref<const std::string&>() &&
            m.low <= fill.at("layer") && m.high >= fill.at("layer") && meets(r.p, m))
          thermals[r.fill].insert(m.node);
      fill["thermalCount"] = thermals[r.fill].size();
    }
    const double a = area(r.p);
    total += a;
    fill["areaMm2"] = fill.at("areaMm2").get<double>() + a;
    if (fill.at("layer") == selected) {
      exported = true;
      gerber += contour(r.p);
    }
  }
  gerber += "M02*\n";
  require(gerber.size() <= 1024uz * 1024, "Reduce Gerber layer size");
  Json result{{"valid", total > 0},
              {"areaMm2", total},
              {"removedCount", removed},
              {"fills", std::move(fills)},
              {"layer", selected}};
  std::size_t islands = 0, thermalCount = 0, regionCount = 0;
  for (const auto& fill : result.at("fills")) {
    islands += fill.at("islandCount").get<std::size_t>();
    thermalCount += fill.at("thermalCount").get<std::size_t>();
    regionCount += fill.at("regions").size();
  }
  result["islandCount"] = islands;
  result["thermalCount"] = thermalCount;
  result["regionCount"] = regionCount;
  if (exported) result["gerber"] = std::move(gerber);
  if (total == 0) result["reason"] = "No plane copper remains after clipping and connectivity checks";
  return result;
}
}  // namespace scadagent::eda
