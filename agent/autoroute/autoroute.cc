#include "agent.h"
#include "pads/pads.h"
#include "autoroute.h"

#include "../eda/project.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <queue>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {
using Point = std::pair<double, double>;
struct Segment {
  Point a, b;
};
struct Obstacle {
  Point a, b;
  double radius;
};
struct GridNode {
  int x, y;
};
struct QueueItem {
  double f, g;
  std::size_t index;
};

struct QueueGreater {
  bool operator()(const QueueItem& a, const QueueItem& b) const
  {
    return std::tie(a.f, a.g, a.index) > std::tie(b.f, b.g, b.index);
  }
};

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

double number(const Json& value, const std::string& name)
{
  require(value.is_number(), name + " must be numeric");
  const double result = value.get<double>();
  require(std::isfinite(result) && std::abs(result) <= 1'000'000.0,
          name + " must be finite and within +/-1000000");
  return result;
}

std::string text(const Json& object, const char *key)
{
  require(object.contains(key) && object.at(key).is_string(),
          std::string("missing string field: ") + key);
  const auto result = object.at(key).get<std::string>();
  require(!result.empty() && result.size() <= 128, std::string("invalid string field: ") + key);
  return result;
}

Point point(const Json& value, const std::string& field)
{
  require(value.is_array() && value.size() == 2, field + " must be [x,y]");
  return {number(value[0], field + ".x"), number(value[1], field + ".y")};
}

bool same(Point a, Point b)
{
  return std::abs(a.first - b.first) < 1e-9 && std::abs(a.second - b.second) < 1e-9;
}
double distance(Point a, Point b)
{
  return std::hypot(a.first - b.first, a.second - b.second);
}
double cross(Point a, Point b, Point c)
{
  return (b.first - a.first) * (c.second - a.second) - (b.second - a.second) * (c.first - a.first);
}

double pointSegmentDistance(Point p, Segment s)
{
  const double dx = s.b.first - s.a.first, dy = s.b.second - s.a.second;
  const double length = dx * dx + dy * dy;
  if (length <= 1e-24) return distance(p, s.a);
  const double t =
    std::clamp(((p.first - s.a.first) * dx + (p.second - s.a.second) * dy) / length, 0.0, 1.0);
  return distance(p, {s.a.first + t * dx, s.a.second + t * dy});
}

bool onSegment(Point p, Segment s)
{
  return std::abs(cross(s.a, s.b, p)) <= 1e-9 && p.first >= std::min(s.a.first, s.b.first) - 1e-9 &&
         p.first <= std::max(s.a.first, s.b.first) + 1e-9 &&
         p.second >= std::min(s.a.second, s.b.second) - 1e-9 &&
         p.second <= std::max(s.a.second, s.b.second) + 1e-9;
}

double segmentDistance(Segment a, Segment b)
{
  const double ab_c = cross(a.a, a.b, b.a), ab_d = cross(a.a, a.b, b.b);
  const double cd_a = cross(b.a, b.b, a.a), cd_b = cross(b.a, b.b, a.b);
  if (((ab_c > 0 && ab_d < 0) || (ab_c < 0 && ab_d > 0)) &&
      ((cd_a > 0 && cd_b < 0) || (cd_a < 0 && cd_b > 0)))
    return 0.0;
  if (std::abs(ab_c) <= 1e-9 && onSegment(b.a, a)) return 0.0;
  if (std::abs(ab_d) <= 1e-9 && onSegment(b.b, a)) return 0.0;
  if (std::abs(cd_a) <= 1e-9 && onSegment(a.a, b)) return 0.0;
  if (std::abs(cd_b) <= 1e-9 && onSegment(a.b, b)) return 0.0;
  return std::min({pointSegmentDistance(a.a, b), pointSegmentDistance(a.b, b),
                   pointSegmentDistance(b.a, a), pointSegmentDistance(b.b, a)});
}

double fieldNumber(const Json& item, const char *key, double fallback)
{
  return item.contains(key) ? number(item.at(key), key) : fallback;
}

int fieldLayer(const Json& item, int fallback)
{
  if (!item.contains("layer")) return fallback;
  require(item.at("layer").is_number_integer(), "layer must be an integer");
  return item.at("layer").get<int>();
}

std::size_t indexOf(int x, int y, int nx)
{
  return static_cast<std::size_t>(y) * static_cast<std::size_t>(nx) + x;
}
Point gridPoint(int x, int y, double grid)
{
  return {static_cast<double>(x) * grid, static_cast<double>(y) * grid};
}

bool inRect(Point p, double left, double bottom, double right, double top)
{
  return p.first >= left - 1e-9 && p.first <= right + 1e-9 && p.second >= bottom - 1e-9 &&
         p.second <= top + 1e-9;
}

bool segmentHitsRect(Segment s, double left, double bottom, double right, double top)
{
  if (inRect(s.a, left, bottom, right, top) || inRect(s.b, left, bottom, right, top)) return true;
  const Segment edges[]{{.a = {left, bottom}, .b = {right, bottom}},
                        {.a = {right, bottom}, .b = {right, top}},
                        {.a = {right, top}, .b = {left, top}},
                        {.a = {left, top}, .b = {left, bottom}}};
  return std::ranges::any_of(edges, [&](Segment edge) { return segmentDistance(s, edge) <= 1e-9; });
}

struct SearchResult {
  std::vector<Point> points;
  double cost = 0.0;
  std::size_t expanded = 0;
};

SearchResult findRoute(Point from, Point to, double width, double grid, double boardWidth,
                       double boardHeight, double clearance, const std::vector<Obstacle>& obstacles,
                       const std::vector<std::array<double, 4>>& planeRects)
{
  const int nx = static_cast<int>(std::floor(boardWidth / grid + 1e-9)) + 1;
  const int ny = static_cast<int>(std::floor(boardHeight / grid + 1e-9)) + 1;
  require(nx > 0 && ny > 0 && static_cast<std::uint64_t>(nx) * static_cast<std::uint64_t>(ny) <= 250'000,
          "A* grid exceeds 250000 cells; increase grid spacing");
  // Cap geometric work as well as grid size for dense blocked boards.
  std::size_t remaining = 25'000'000;
  const auto safe = [&](Segment segment) {
    const auto cost = obstacles.size() + 4 * planeRects.size();
    require(cost <= remaining,
            "Obstacle budget exceeded. Increase grid spacing or route a smaller region");
    remaining -= cost;
    const double radius = width / 2.0;
    const auto inside = [&](Point p) {
      const double edgeMargin = radius + clearance;
      return p.first >= edgeMargin - 1e-9 && p.second >= edgeMargin - 1e-9 &&
             p.first <= boardWidth - edgeMargin + 1e-9 && p.second <= boardHeight - edgeMargin + 1e-9;
    };
    if (!inside(segment.a) || !inside(segment.b)) return false;
    for (const auto& rect : planeRects)
      if (segmentHitsRect(segment, rect[0] - radius - clearance, rect[1] - radius - clearance,
                          rect[2] + radius + clearance, rect[3] + radius + clearance))
        return false;
    for (const auto& obstacle : obstacles)
      if (segmentDistance(segment, {.a = obstacle.a, .b = obstacle.b}) + 1e-9 <
          obstacle.radius + radius + clearance)
        return false;
    return true;
  };

  SearchResult result;
  if (safe({.a = from, .b = to})) {
    result.points = {from, to};
    result.cost = distance(from, to);
    return result;
  }

  const auto candidates = [&](Point p) {
    std::vector<std::pair<std::size_t, double>> nodes;
    const int centerX = static_cast<int>(std::llround(p.first / grid));
    const int centerY = static_cast<int>(std::llround(p.second / grid));
    for (int dy = -1; dy <= 1; ++dy) {
      for (int dx = -1; dx <= 1; ++dx) {
        const int x = centerX + dx, y = centerY + dy;
        if (x < 0 || y < 0 || x >= nx || y >= ny) continue;
        const Point candidate = gridPoint(x, y, grid);
        if (distance(p, candidate) > grid * 1.42 + 1e-9 || !safe({.a = p, .b = candidate})) continue;
        nodes.emplace_back(indexOf(x, y, nx), distance(p, candidate));
      }
    }
    return nodes;
  };
  const auto starts = candidates(from), goals = candidates(to);
  require(!starts.empty() && !goals.empty(), "No safe grid point near one or both pad endpoints");
  std::vector<double> goalTail(static_cast<std::size_t>(nx) * ny,
                               std::numeric_limits<double>::infinity());
  for (const auto& [index, cost] : goals) goalTail[index] = std::min(goalTail[index], cost);

  const std::size_t count = static_cast<std::size_t>(nx) * ny;
  std::vector<double> best(count, std::numeric_limits<double>::infinity());
  std::vector<std::size_t> previous(count, std::numeric_limits<std::size_t>::max());
  std::priority_queue<QueueItem, std::vector<QueueItem>, QueueGreater> open;
  for (const auto& [index, cost] : starts) {
    const int x = static_cast<int>(index % static_cast<std::size_t>(nx));
    const int y = static_cast<int>(index / static_cast<std::size_t>(nx));
    const Point p = gridPoint(x, y, grid);
    if (cost < best[index]) {
      best[index] = cost;
      open.push({.f = cost + distance(p, to), .g = cost, .index = index});
    }
  }
  double solutionCost = std::numeric_limits<double>::infinity();
  std::size_t solution = std::numeric_limits<std::size_t>::max();
  std::vector<bool> closed(count, false);
  constexpr int offsets[8][2]{{0, -1}, {1, 0}, {0, 1}, {-1, 0}, {1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
  while (!open.empty() && result.expanded < 200'000) {
    const auto current = open.top();
    open.pop();
    if (current.g > best[current.index] + 1e-9 || closed[current.index]) continue;
    if (current.f >= solutionCost - 1e-9) break;
    closed[current.index] = true;
    ++result.expanded;
    if (std::isfinite(goalTail[current.index])) {
      const double total = current.g + goalTail[current.index];
      if (total < solutionCost) {
        solutionCost = total;
        solution = current.index;
      }
      continue;
    }
    const int x = static_cast<int>(current.index % static_cast<std::size_t>(nx));
    const int y = static_cast<int>(current.index / static_cast<std::size_t>(nx));
    const Point here = gridPoint(x, y, grid);
    for (const auto& offset : offsets) {
      const int xx = x + offset[0], yy = y + offset[1];
      if (xx < 0 || yy < 0 || xx >= nx || yy >= ny) continue;
      const Point there = gridPoint(xx, yy, grid);
      if (!safe({.a = here, .b = there})) continue;
      const std::size_t next = indexOf(xx, yy, nx);
      if (closed[next]) continue;
      const double g = current.g + distance(here, there);
      if (g + 1e-9 >= best[next]) continue;
      best[next] = g;
      previous[next] = current.index;
      open.push({.f = g + distance(there, to), .g = g, .index = next});
    }
  }
  require(solution != std::numeric_limits<std::size_t>::max(),
          "No DRC-safe route found on the selected grid");

  std::vector<std::size_t> path;
  for (std::size_t at = solution; at != std::numeric_limits<std::size_t>::max(); at = previous[at]) {
    path.push_back(at);
    if (previous[at] == std::numeric_limits<std::size_t>::max()) break;
  }
  std::ranges::reverse(path);
  result.points.push_back(from);
  for (const auto index : path) {
    const int x = static_cast<int>(index % static_cast<std::size_t>(nx));
    const int y = static_cast<int>(index / static_cast<std::size_t>(nx));
    const auto p = gridPoint(x, y, grid);
    if (!same(result.points.back(), p)) result.points.push_back(p);
  }
  if (!same(result.points.back(), to)) result.points.push_back(to);
  for (std::size_t i = 1; i + 1 < result.points.size();) {
    if (std::abs(cross(result.points[i - 1], result.points[i], result.points[i + 1])) <= 1e-9)
      result.points.erase(result.points.begin() + static_cast<std::ptrdiff_t>(i));
    else ++i;
  }
  require(result.points.size() <= 256, "A* route exceeds 256 points");
  result.cost = 0.0;
  for (std::size_t i = 1; i < result.points.size(); ++i) {
    require(safe({.a = result.points[i - 1], .b = result.points[i]}),
            "Route simplification failed DRC safety");
    result.cost += distance(result.points[i - 1], result.points[i]);
  }
  return result;
}

}  // namespace

Json autoroute(const Json& args)
{
  require(args.is_object() && args.contains("action") && args.at("action").is_string(),
          "autoroute action is required");
  const std::string action = args.at("action").get<std::string>();
  require(action == "preview" || action == "apply", "action must be preview or apply");
  const std::set<std::string> allowed{
    "action", "project", "expectedRevision", "net", "id", "from", "to", "width", "grid", "layer"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    require(allowed.contains(key), "unexpected autoroute field: " + key);
  }
  require(args.contains("project") && args.at("project").is_object() &&
            args.contains("expectedRevision") && args.at("expectedRevision").is_number_integer(),
          "autoroute requires project and integer expectedRevision");
  const std::string net = text(args, "net"), id = text(args, "id");
  const Point from = point(args.at("from"), "from"), to = point(args.at("to"), "to");
  require(!same(from, to), "route endpoints must differ");

  const Json state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  require(state.at("report").contains("assembly"), "project has no PCB board");
  const Json& assembly = state.at("report").at("assembly");
  const Json expandedResult = scadagent::pcb(assembly);
  const Json& expanded = expandedResult.at("expanded");
  const double boardWidth = number(assembly.at("width"), "board.width");
  const double boardHeight = number(assembly.at("height"), "board.height");
  const double clearance = assembly.value("clearance", Json(0.2)).get<double>();
  const int layerCount = assembly.value("layers", Json(1)).get<int>();
  const Json empty = Json::array();
  const Json& traces = assembly.contains("traces") ? assembly.at("traces") : empty;
  const Json& pads = expanded.contains("pads") ? expanded.at("pads") : empty;
  const Json& vias = assembly.contains("vias") ? assembly.at("vias") : empty;
  const Json& planes = assembly.contains("planes") ? assembly.at("planes") : empty;
  require(pads.is_array() && traces.is_array() && vias.is_array() && planes.is_array(),
          "board route geometry must be arrays");

  const Json *old = nullptr;
  for (const auto& trace : traces)
    if (trace.at("id") == id) old = &trace;
  if (old) require(old->at("net") == net, "reroute trace net does not match selected net");
  const double width = args.contains("width") ? number(args.at("width"), "width")
                                              : (old ? number(old->at("width"), "trace.width") : 0.6);
  require(width > 0.0 && width <= 1000.0, "width must be in (0,1000]");
  const double grid = args.contains("grid") ? number(args.at("grid"), "grid") : 1.0;
  require(grid >= 0.01 && grid <= 1000.0, "grid must be in [0.01,1000]");
  const int layer = args.contains("layer") ? fieldLayer(args, 1) : (old ? fieldLayer(*old, 1) : 1);
  require(layer >= 1 && layer <= layerCount && layerCount >= 1 && layerCount <= 8,
          "layer is outside board stackup");

  const auto padAt = [&](Point position) {
    for (const auto& pad : pads) {
      const Point center{number(pad.at("x"), "pad.x"), number(pad.at("y"), "pad.y")};
      if (!same(center, position) || pad.at("net") != net) continue;
      const bool through =
        pad.contains("drill") && pad.at("drill").is_number() && pad.at("drill").get<double>() > 0;
      if (through || fieldLayer(pad, 1) == layer) return true;
    }
    return false;
  };
  require(padAt(from), "from must be a selected-net pad center on the chosen layer");
  require(padAt(to), "to must be a selected-net pad center on the chosen layer");

  std::vector<Obstacle> obstacles;
  for (const auto& pad : pads) {
    if (pad.at("net") == net) continue;
    const bool through =
      pad.contains("drill") && pad.at("drill").is_number() && pad.at("drill").get<double>() > 0;
    if (!through && fieldLayer(pad, 1) != layer) continue;
    for (const auto& shape : pads::capsules(pad))
      obstacles.push_back({.a = shape.a, .b = shape.b, .radius = shape.radius});
  }
  for (const auto& hole : pads::unplated(expanded))
    obstacles.push_back({.a = hole.axis().first, .b = hole.axis().second, .radius = hole.diameter / 2});
  for (const auto& via : vias) {
    if (layer < via.value("fromLayer", 1) || layer > via.value("toLayer", layerCount)) continue;
    if (via.at("net") == net) continue;
    const Point center{number(via.at("x"), "via.x"), number(via.at("y"), "via.y")};
    obstacles.push_back(
      {.a = center, .b = center, .radius = number(via.at("diameter"), "via.diameter") / 2.0});
  }
  for (const auto& trace : traces) {
    if (trace.at("id") == id || trace.at("net") == net || fieldLayer(trace, 1) != layer) continue;
    const auto& points = trace.at("points");
    for (std::size_t i = 1; i < points.size(); ++i)
      obstacles.push_back({.a = point(points[i - 1], "existing trace point"),
                           .b = point(points[i], "existing trace point"),
                           .radius = number(trace.at("width"), "existing trace.width") / 2.0});
  }
  std::vector<std::array<double, 4>> planeRects;
  for (const auto& plane : planes) {
    if (fieldLayer(plane, 1) != layer || plane.at("net") == net) continue;
    const double inset = fieldNumber(plane, "clearance", clearance);
    require(inset >= 0.0 && 2.0 * inset < std::min(boardWidth, boardHeight), "invalid plane clearance");
    planeRects.push_back({inset, inset, boardWidth - inset, boardHeight - inset});
  }

  const auto found =
    findRoute(from, to, width, grid, boardWidth, boardHeight, clearance, obstacles, planeRects);
  Json routePointsJson = Json::array();
  for (const auto& p : found.points) routePointsJson.push_back({p.first, p.second});
  Json trace{{"id", id}, {"net", net}, {"width", width}, {"layer", layer}, {"points", routePointsJson}};
  Json changes = Json::array({{{"collection", "traces"}, {"id", id}, {"after", trace}}});
  Json result = execute({{"action", action},
                         {"project", args.at("project")},
                         {"expectedRevision", args.at("expectedRevision")},
                         {"changes", changes}});
  result["changes"] = changes;
  result["trace"] = trace;
  result["route"] = {{"points", routePointsJson},
                     {"cost", found.cost},
                     {"expanded", found.expanded},
                     {"grid", grid},
                     {"layer", layer}};
  return result;
}

}  // namespace scadagent::eda
