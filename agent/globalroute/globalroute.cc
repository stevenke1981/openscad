#include "globalroute.h"

#include "../multilayer/multilayer.h"
#include "agent.h"
#include "pads/pads.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

void need(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

double number(const Json& object, const char *key, double fallback, bool required = false)
{
  if (!object.contains(key)) {
    if (required) throw std::invalid_argument(std::string("missing numeric field: ") + key);
    return fallback;
  }
  need(object.at(key).is_number(), std::string(key) + " must be numeric");
  const double value = object.at(key).get<double>();
  need(std::isfinite(value) && std::abs(value) <= 1'000'000.0,
       std::string(key) + " must be finite and bounded");
  return value;
}

std::string string(const Json& object, const char *key)
{
  need(object.is_object() && object.contains(key) && object.at(key).is_string(),
       std::string("missing string field: ") + key);
  const auto value = object.at(key).get<std::string>();
  need(!value.empty() && value.size() <= 64, std::string(key) + " must be 1-64 characters");
  return value;
}

int intField(const Json& object, const char *key, int fallback, int low, int high)
{
  if (!object.contains(key)) return fallback;
  need(object.at(key).is_number_integer(), std::string(key) + " must be an integer");
  if (object.at(key).is_number_unsigned()) {
    const auto value = object.at(key).get<std::uint64_t>();
    need(std::cmp_greater_equal(value, low) && std::cmp_less_equal(value, high),
         std::string(key) + " is out of range");
    return static_cast<int>(value);
  }
  const auto value = object.at(key).get<std::int64_t>();
  need(value >= low && value <= high, std::string(key) + " is out of range");
  return static_cast<int>(value);
}

struct Obstacle {
  std::string net;
  int layer;
  double radius;
  Point a, b;
};

class ObstacleIndex
{
public:
  ObstacleIndex(const std::vector<Obstacle>& obstacles, int nx, int ny, int layers, double cellSize,
                double margin)
    : items(obstacles),
      cell(cellSize),
      columns(nx),
      rows(ny),
      buckets(static_cast<std::size_t>(nx) * ny * layers),
      global(static_cast<std::size_t>(layers)),
      seen(obstacles.size(), 0)
  {
    std::size_t inserted = 0;
    for (std::size_t id = 0; id < items.size(); ++id) {
      const auto& item = items[id];
      const double pad = item.radius + margin;
      const int x0 =
        std::max(0, static_cast<int>(std::floor((std::min(item.a[0], item.b[0]) - pad) / cell)));
      const int y0 =
        std::max(0, static_cast<int>(std::floor((std::min(item.a[1], item.b[1]) - pad) / cell)));
      const int x1 = std::min(
        columns - 1, static_cast<int>(std::floor((std::max(item.a[0], item.b[0]) + pad) / cell)));
      const int y1 =
        std::min(rows - 1, static_cast<int>(std::floor((std::max(item.a[1], item.b[1]) + pad) / cell)));
      if (x1 < x0 || y1 < y0) continue;
      const std::size_t count = static_cast<std::size_t>(x1 - x0 + 1) * (y1 - y0 + 1);
      auto& layerGlobal = global[static_cast<std::size_t>(item.layer - 1)];
      if (count > 512 || inserted + count > 300000) {
        layerGlobal.push_back(id);
        continue;
      }
      for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) buckets[index(x, y, item.layer)].push_back(id);
      inserted += count;
    }
  }

  template <typename Function>
  void each(Point a, Point b, int layer, Function&& function)
  {
    ++generation;
    if (generation == 0) {
      std::ranges::fill(seen, 0);
      generation = 1;
    }
    const auto visit = [&](std::size_t id) {
      if (seen[id] != generation) {
        seen[id] = generation;
        function(items[id]);
      }
    };
    for (const auto id : global.at(static_cast<std::size_t>(layer - 1))) visit(id);
    const int x0 = std::max(0, static_cast<int>(std::floor(std::min(a[0], b[0]) / cell)));
    const int y0 = std::max(0, static_cast<int>(std::floor(std::min(a[1], b[1]) / cell)));
    const int x1 = std::min(columns - 1, static_cast<int>(std::floor(std::max(a[0], b[0]) / cell)));
    const int y1 = std::min(rows - 1, static_cast<int>(std::floor(std::max(a[1], b[1]) / cell)));
    if (x1 < x0 || y1 < y0) return;
    for (int y = y0; y <= y1; ++y)
      for (int x = x0; x <= x1; ++x)
        for (const auto id : buckets[index(x, y, layer)]) visit(id);
  }

private:
  std::size_t index(int x, int y, int layer) const
  {
    return (static_cast<std::size_t>(layer - 1) * rows + y) * columns + x;
  }

  const std::vector<Obstacle>& items;
  double cell;
  int columns, rows;
  std::vector<std::vector<std::size_t>> buckets, global;
  std::vector<std::uint32_t> seen;
  std::uint32_t generation = 0;
};

struct Pad {
  std::string name, net;
  Point at;
  int layer;
  bool through;
};

struct Connection {
  std::string id, net, from, to;
  int fromLayer, toLayer;
  Point a, b;
  double length;
};

struct Node {
  int x, y, layer;
};

struct QueueEntry {
  double f, g;
  std::size_t id;
};

struct QueueMore {
  bool operator()(const QueueEntry& a, const QueueEntry& b) const
  {
    return std::tie(a.f, a.g, a.id) > std::tie(b.f, b.g, b.id);
  }
};

struct Routed {
  Json traces = Json::array();
  Json vias = Json::array();
  Json layers = Json::array();
  double cost = 0;
};

Point nodePoint(const Node& node, double grid)
{
  return {node.x * grid, node.y * grid};
}

std::size_t nodeId(const Node& node, int nx, int ny)
{
  return (static_cast<std::size_t>(node.layer - 1) * ny + node.y) * nx + node.x;
}

Node decode(std::size_t id, int nx, int ny)
{
  const auto plane = static_cast<std::size_t>(nx) * ny;
  const int layer = static_cast<int>(id / plane) + 1;
  const auto local = id % plane;
  return {.x = static_cast<int>(local % nx), .y = static_cast<int>(local / nx), .layer = layer};
}

std::vector<Obstacle> obstacles(const Json& board)
{
  std::vector<Obstacle> result;
  const int layerCount = board.at("layers").get<int>();
  const Json boardPads = board.value("pads", Json::array());
  const Json boardTraces = board.value("traces", Json::array());
  const Json boardVias = board.value("vias", Json::array());
  need(boardPads.is_array() && boardTraces.is_array() && boardVias.is_array(),
       "pads, traces, and vias must be arrays");
  need(boardPads.size() <= 2048 && boardTraces.size() <= 2048 && boardVias.size() <= 2048,
       "expanded board exceeds per-kind copper object limit (2048)");
  for (const auto& pad : boardPads) {
    const std::string net = string(pad, "net");
    const auto copper = pads::capsules(pad);
    const double drill = number(pad, "drill", 0);
    const bool through = drill > 0;
    const int first = through ? 1 : intField(pad, "layer", 1, 1, layerCount);
    const int last = through ? layerCount : first;
    for (int layer = first; layer <= last; ++layer)
      for (const auto& shape : copper)
        result.push_back(
          {.net = net, .layer = layer, .radius = shape.radius, .a = shape.a, .b = shape.b});
  }
  for (const auto& hole : pads::unplated(board))
    for (int layer = 1; layer <= layerCount; ++layer)
      result.push_back({.net = "",
                        .layer = layer,
                        .radius = hole.diameter / 2,
                        .a = hole.axis().first,
                        .b = hole.axis().second});
  for (const auto& trace : boardTraces) {
    const std::string net = string(trace, "net");
    const int layer = intField(trace, "layer", 1, 1, layerCount);
    const double radius = number(trace, "width", 0, true) / 2;
    const auto& points = trace.at("points");
    need(points.is_array() && points.size() >= 2 && points.size() <= 4096,
         "existing trace needs 2-4096 points");
    need(result.size() + points.size() - 1 <= 20000, "expanded board exceeds 20000 obstacle segments");
    for (std::size_t i = 1; i < points.size(); ++i) {
      need(points[i - 1].is_array() && points[i].is_array() && points[i - 1].size() == 2 &&
             points[i].size() == 2,
           "existing trace point must be [x,y]");
      for (const auto& point : {points[i - 1], points[i]})
        for (const auto& coordinate : point)
          need(coordinate.is_number() && std::isfinite(coordinate.get<double>()) &&
                 std::abs(coordinate.get<double>()) <= 1'000'000,
               "existing trace coordinates must be finite and bounded");
      result.push_back({.net = net,
                        .layer = layer,
                        .radius = radius,
                        .a = {points[i - 1][0].get<double>(), points[i - 1][1].get<double>()},
                        .b = {points[i][0].get<double>(), points[i][1].get<double>()}});
    }
  }
  for (const auto& via : boardVias) {
    const std::string net = string(via, "net");
    const Point at{number(via, "x", 0, true), number(via, "y", 0, true)};
    const double radius = number(via, "diameter", 0, true) / 2;
    const int first = intField(via, "fromLayer", 1, 1, layerCount);
    const int last = intField(via, "toLayer", layerCount, first, layerCount);
    for (int layer = first; layer <= last; ++layer)
      result.push_back({.net = net, .layer = layer, .radius = radius, .a = at, .b = at});
  }
  need(result.size() <= 20000, "expanded board exceeds 20000 obstacle shapes");
  return result;
}

bool edgeSafe(Point a, Point b, int layer, const std::string& net, double radius, double clearance,
              double width, double height, ObstacleIndex& items)
{
  if (std::min(a[0], b[0]) < radius + clearance - 1e-9 ||
      std::min(a[1], b[1]) < radius + clearance - 1e-9 ||
      std::max(a[0], b[0]) > width - radius - clearance + 1e-9 ||
      std::max(a[1], b[1]) > height - radius - clearance + 1e-9)
    return false;
  bool safe = true;
  items.each(a, b, layer, [&](const Obstacle& obstacle) {
    if (obstacle.net == net) return;
    if (segmentDistance(a, b, obstacle.a, obstacle.b) + 1e-9 < radius + obstacle.radius + clearance)
      safe = false;
  });
  return safe;
}

bool viaSafe(Point at, int from, int to, const std::string& net, double radius, double clearance,
             double width, double height, ObstacleIndex& items)
{
  if (at[0] < radius + clearance - 1e-9 || at[1] < radius + clearance - 1e-9 ||
      at[0] > width - radius - clearance + 1e-9 || at[1] > height - radius - clearance + 1e-9)
    return false;
  for (int layer = from; layer <= to; ++layer) {
    bool safe = true;
    items.each(at, at, layer, [&](const Obstacle& obstacle) {
      if (obstacle.net == net) return;
      if (segmentDistance(at, at, obstacle.a, obstacle.b) + 1e-9 < radius + obstacle.radius + clearance)
        safe = false;
    });
    if (!safe) return false;
  }
  return true;
}

double crowdPenalty(Point a, Point b, int layer, const std::string& net, double radius, double clearance,
                    double influence, ObstacleIndex& items)
{
  double result = 0;
  items.each(a, b, layer, [&](const Obstacle& obstacle) {
    if (obstacle.net == net) return;
    const double gap =
      segmentDistance(a, b, obstacle.a, obstacle.b) - radius - obstacle.radius - clearance;
    if (gap < influence) result += (influence - std::max(0.0, gap)) / influence;
  });
  return result;
}

std::string_view viaKind(int from, int to, int layers)
{
  if (from == 1 && to == layers) return "through";
  if (from == 1 || to == layers) return "blind";
  return "buried";
}

Routed routeOne(const Connection& connection, const Json& board, const std::map<std::string, Pad>& pads,
                double grid, double width, double viaDiameter, double viaDrill, double viaCost,
                std::size_t& budget, int attempt)
{
  const int layerCount = board.at("layers").get<int>();
  const int nx = static_cast<int>(std::floor(number(board, "width", 0, true) / grid)) + 1;
  const int ny = static_cast<int>(std::floor(number(board, "height", 0, true) / grid)) + 1;
  const double boardWidth = number(board, "width", 0, true),
               boardHeight = number(board, "height", 0, true),
               clearance = number(board, "clearance", 0.2);
  auto source = pads.at(connection.from), target = pads.at(connection.to);
  int startLayer = connection.fromLayer;
  int goalLayer = connection.toLayer;
  if (source.through) startLayer = connection.fromLayer;
  else need(startLayer == source.layer, "fromLayer does not match surface pad " + source.name);
  if (target.through) goalLayer = connection.toLayer;
  else need(goalLayer == target.layer, "toLayer does not match surface pad " + target.name);
  const auto shapes = obstacles(board);
  ObstacleIndex items(shapes, nx, ny, layerCount, grid, width / 2 + clearance + 2 * grid);
  const int sx = std::clamp(static_cast<int>(std::llround(source.at[0] / grid)), 0, nx - 1);
  const int sy = std::clamp(static_cast<int>(std::llround(source.at[1] / grid)), 0, ny - 1);
  const int gx = std::clamp(static_cast<int>(std::llround(target.at[0] / grid)), 0, nx - 1);
  const int gy = std::clamp(static_cast<int>(std::llround(target.at[1] / grid)), 0, ny - 1);
  const Node start{.x = sx, .y = sy, .layer = startLayer}, goal{.x = gx, .y = gy, .layer = goalLayer};
  const auto safeStub = [&](Point a, Point b, int layer) {
    return edgeSafe(a, b, layer, connection.net, width / 2, clearance, boardWidth, boardHeight, items);
  };
  const Point startPoint = nodePoint(start, grid), goalPoint = nodePoint(goal, grid);
  need(safeStub(source.at, startPoint, startLayer), "no safe grid access from " + connection.from);
  need(safeStub(goalPoint, target.at, goalLayer), "no safe grid access to " + connection.to);
  const std::size_t total = static_cast<std::size_t>(nx) * ny * layerCount;
  std::vector<double> best(total, std::numeric_limits<double>::infinity());
  std::vector<std::size_t> previous(total, std::numeric_limits<std::size_t>::max());
  std::vector<unsigned char> closed(total, 0);
  std::priority_queue<QueueEntry, std::vector<QueueEntry>, QueueMore> open;
  const auto startId = nodeId(start, nx, ny), goalId = nodeId(goal, nx, ny);
  const auto heuristic = [&](const Node& node) {
    return std::hypot((node.x - goal.x) * grid, (node.y - goal.y) * grid) +
           std::abs(node.layer - goal.layer) * viaCost;
  };
  best[startId] = 0;
  open.push({.f = heuristic(start), .g = 0, .id = startId});
  constexpr std::array<std::pair<int, int>, 8> baseSteps{
    {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, 1}, {-1, -1}, {1, -1}}};
  auto steps = baseSteps;
  std::ranges::rotate(steps, steps.begin() + (static_cast<std::size_t>(attempt) * 2) % steps.size());
  while (!open.empty() && budget > 0) {
    const auto current = open.top();
    open.pop();
    if (closed[current.id] || current.g > best[current.id] + 1e-12) continue;
    closed[current.id] = 1;
    --budget;
    if (current.id == goalId) break;
    const Node node = decode(current.id, nx, ny);
    const Point a = nodePoint(node, grid);
    for (const auto& [dx, dy] : steps) {
      const Node next{.x = node.x + dx, .y = node.y + dy, .layer = node.layer};
      if (next.x < 0 || next.y < 0 || next.x >= nx || next.y >= ny) continue;
      const Point b = nodePoint(next, grid);
      if (!edgeSafe(a, b, next.layer, connection.net, width / 2, clearance, boardWidth, boardHeight,
                    items))
        continue;
      const auto id = nodeId(next, nx, ny);
      const double length = std::hypot(dx * grid, dy * grid);
      const double crowd = attempt == 0 ? 0.
                                        : crowdPenalty(a, b, next.layer, connection.net, width / 2,
                                                       clearance, 2 * grid, items);
      const double crowdWeight = attempt * 0.12;
      const double cost = current.g + length * (1 + crowdWeight * crowd);
      if (cost + 1e-12 >= best[id]) continue;
      best[id] = cost;
      previous[id] = current.id;
      open.push({.f = cost + heuristic(next), .g = cost, .id = id});
    }
    for (const int nextLayer : {node.layer - 1, node.layer + 1}) {
      if (nextLayer < 1 || nextLayer > layerCount) continue;
      const int from = std::min(node.layer, nextLayer), to = std::max(node.layer, nextLayer);
      if (!viaSafe(a, from, to, connection.net, viaDiameter / 2, clearance, boardWidth, boardHeight,
                   items))
        continue;
      const Node next{.x = node.x, .y = node.y, .layer = nextLayer};
      const auto id = nodeId(next, nx, ny);
      const double cost = current.g + viaCost + attempt * 1e-7;
      if (cost + 1e-12 >= best[id]) continue;
      best[id] = cost;
      previous[id] = current.id;
      open.push({.f = cost + heuristic(next), .g = cost, .id = id});
    }
  }
  need(best[goalId] < std::numeric_limits<double>::infinity(),
       budget == 0 ? "search budget exhausted for connection " + connection.id
                   : "no DRC-safe path for connection " + connection.id);
  std::vector<Node> path;
  for (auto id = goalId; id != std::numeric_limits<std::size_t>::max(); id = previous[id]) {
    path.push_back(decode(id, nx, ny));
    if (id == startId) break;
  }
  std::ranges::reverse(path);
  need(!path.empty() && path.front().layer == startLayer && path.back().layer == goalLayer,
       "route reconstruction lost endpoint layers");
  Routed result;
  // Congestion steers the search. Rank all candidates by the same physical cost.
  std::vector<Point> run{source.at, nodePoint(path.front(), grid)};
  int runLayer = path.front().layer;
  std::size_t traceIndex = 0, viaIndex = 0;
  const auto flush = [&](std::vector<Point>& points, int layer, Routed& routed, std::size_t index) {
    std::vector<Point> clean;
    for (const auto point : points) {
      if (!clean.empty() && std::hypot(point[0] - clean.back()[0], point[1] - clean.back()[1]) < 1e-9)
        continue;
      while (clean.size() >= 2) {
        const auto& a = clean[clean.size() - 2];
        const auto& b = clean.back();
        if (std::abs((b[0] - a[0]) * (point[1] - b[1]) - (b[1] - a[1]) * (point[0] - b[0])) > 1e-9)
          break;
        clean.pop_back();
      }
      clean.push_back(point);
    }
    if (clean.size() < 2) return;
    // Include off-grid pad stubs and count collinear segments only after simplification.
    for (std::size_t i = 1; i < clean.size(); ++i)
      routed.cost += std::hypot(clean[i][0] - clean[i - 1][0], clean[i][1] - clean[i - 1][1]);
    const std::string id = "gr_" + connection.id + "_t" + std::to_string(index);
    Json jsonPoints = Json::array();
    for (const auto p : clean) jsonPoints.push_back({p[0], p[1]});
    routed.traces.push_back(
      {{"id", id}, {"net", connection.net}, {"width", width}, {"layer", layer}, {"points", jsonPoints}});
    routed.layers.push_back(layer);
  };
  for (std::size_t i = 1; i < path.size(); ++i) {
    const Point currentPoint = nodePoint(path[i], grid);
    if (path[i].layer != runLayer) {
      result.cost += viaCost;
      flush(run, runLayer, result, traceIndex++);
      const Point at = nodePoint(path[i - 1], grid);
      const int from = std::min(runLayer, path[i].layer), to = std::max(runLayer, path[i].layer);
      result.vias.push_back({{"id", "gr_" + connection.id + "_v" + std::to_string(viaIndex++)},
                             {"net", connection.net},
                             {"x", at[0]},
                             {"y", at[1]},
                             {"diameter", viaDiameter},
                             {"drill", viaDrill},
                             {"kind", viaKind(from, to, layerCount)},
                             {"fromLayer", from},
                             {"toLayer", to}});
      run.clear();
      runLayer = path[i].layer;
      run.push_back(at);
    } else {
      run.push_back(currentPoint);
    }
  }
  run.push_back(target.at);
  flush(run, runLayer, result, traceIndex);
  result.layers.push_back(startLayer);
  result.layers.push_back(goalLayer);
  return result;
}

}  // namespace

Json globalroute(const Json& args)
{
  need(args.is_object(), "globalroute request must be an object");
  const std::set<std::string> allowed{"board",   "connections",    "grid",
                                      "width",   "diameter",       "drill",
                                      "viaCost", "maxRipupPasses", "searchBudget"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    need(allowed.contains(key), "globalroute request has unsupported field: " + key);
  }
  need(args.contains("board") && args.at("board").is_object(), "expanded board is required");
  const Json& source = args.at("board");
  need(!source.contains("placements"), "globalroute requires an expanded board");
  need(source.contains("layers") && source.at("layers").is_number_integer(),
       "globalroute requires board.layers");
  const int layerCount = source.at("layers").get<int>();
  need(layerCount >= 2 && layerCount <= 8 && layerCount % 2 == 0,
       "board layers must be even and between 2-8");
  const double boardWidth = number(source, "width", 0, true),
               boardHeight = number(source, "height", 0, true),
               clearance = number(source, "clearance", 0.2);
  need(boardWidth > 0 && boardHeight > 0 && clearance >= 0, "board dimensions or clearance invalid");
  need(source.value("planes", Json::array()).empty(), "globalroute does not support copper planes");
  const double grid = number(args, "grid", 1.0), width = number(args, "width", 0.3),
               diameter = number(args, "diameter", 0.6), drill = number(args, "drill", 0.3),
               viaCost = number(args, "viaCost", 4.0);
  need(grid >= 0.1 && grid <= 10 && width > 0 && width <= 20 && diameter > drill && drill > 0 &&
         viaCost >= 0,
       "globalroute grid/trace/via parameters are invalid");
  const int passes = intField(args, "maxRipupPasses", 3, 1, 4);
  const auto searchBudget = static_cast<std::size_t>(intField(args, "searchBudget", 200000, 1, 1000000));
  const int nx = static_cast<int>(std::floor(boardWidth / grid)) + 1;
  const int ny = static_cast<int>(std::floor(boardHeight / grid)) + 1;
  need(static_cast<std::uint64_t>(nx) * ny * layerCount <= 100000,
       "globalroute grid exceeds 100000 3D cells; increase grid spacing");
  need(args.contains("connections") && args.at("connections").is_array() &&
         !args.at("connections").empty() && args.at("connections").size() <= 64,
       "connections must contain 1-64 requests");
  std::map<std::string, Pad> pads;
  for (const auto& item : source.value("pads", Json::array())) {
    const std::string name = string(item, "name");
    const int layer = intField(item, "layer", 1, 1, layerCount);
    const bool through = number(item, "drill", 0) > 0;
    need(pads
           .emplace(name, Pad{.name = name,
                              .net = string(item, "net"),
                              .at = {number(item, "x", 0, true), number(item, "y", 0, true)},
                              .layer = layer,
                              .through = through})
           .second,
         "pad names must be unique");
  }
  std::vector<Connection> connections;
  std::set<std::string> ids;
  for (const auto& item : args.at("connections")) {
    const std::string id = string(item, "id"), net = string(item, "net"), from = string(item, "from"),
                      to = string(item, "to");
    need(ids.insert(id).second, "connection IDs must be unique");
    need(pads.contains(from) && pads.contains(to),
         "connection endpoint must name an existing board pad");
    need(from != to && pads.at(from).net == net && pads.at(to).net == net,
         "connection pad nets must match the requested net");
    const int fromLayer =
      intField(item, "fromLayer", pads.at(from).through ? 1 : pads.at(from).layer, 1, layerCount);
    const int toLayer =
      intField(item, "toLayer", pads.at(to).through ? 1 : pads.at(to).layer, 1, layerCount);
    connections.push_back({.id = id,
                           .net = net,
                           .from = from,
                           .to = to,
                           .fromLayer = fromLayer,
                           .toLayer = toLayer,
                           .a = pads.at(from).at,
                           .b = pads.at(to).at,
                           .length = std::hypot(pads.at(from).at[0] - pads.at(to).at[0],
                                                pads.at(from).at[1] - pads.at(to).at[1])});
  }
  std::set<std::string> existingIds;
  for (const auto& item : source.value("traces", Json::array())) existingIds.insert(string(item, "id"));
  for (const auto& item : source.value("vias", Json::array())) existingIds.insert(string(item, "id"));
  for (const auto& connection : connections) {
    need(("gr_" + connection.id + "_t511").size() <= 64,
         "connection ID is too long for generated route IDs: " + connection.id);
    for (int suffix = 0; suffix < 512; ++suffix) {
      for (const auto kind : {"t", "v"}) {
        const auto id = "gr_" + connection.id + "_" + kind + std::to_string(suffix);
        if (id.size() <= 64)
          need(!existingIds.contains(id), "globalroute generated ID collision: " + id);
        else break;
      }
    }
  }

  std::vector<std::size_t> baseOrder(connections.size());
  for (std::size_t i = 0; i < baseOrder.size(); ++i) baseOrder[i] = i;
  std::ranges::sort(baseOrder, [&](std::size_t a, std::size_t b) {
    if (connections[a].length != connections[b].length)
      return connections[a].length > connections[b].length;
    return connections[a].id < connections[b].id;
  });
  Json failures = Json::array();
  Json candidates = Json::array();
  std::set<std::string> candidateGeometries;
  Json bestResult;
  double bestCost = std::numeric_limits<double>::infinity();
  int selectedPass = 0;
  for (int pass = 0; pass < passes; ++pass) {
    auto order = baseOrder;
    if (pass == 1) std::ranges::reverse(order);
    else if (pass > 1 && !order.empty())
      std::ranges::rotate(order, order.begin() + (pass - 1) % order.size());
    Json work = source;
    if (!work.contains("pads")) work["pads"] = Json::array();
    if (!work.contains("traces")) work["traces"] = Json::array();
    if (!work.contains("vias")) work["vias"] = Json::array();
    Json newTraces = Json::array(), newVias = Json::array(), routeReport = Json::array();
    double totalCost = 0;
    std::size_t budget = searchBudget;
    bool failed = false;
    for (const auto index : order) {
      try {
        const auto routed =
          routeOne(connections[index], work, pads, grid, width, diameter, drill, viaCost, budget, pass);
        for (const auto& trace : routed.traces) {
          work["traces"].push_back(trace);
          newTraces.push_back(trace);
        }
        for (const auto& via : routed.vias) {
          work["vias"].push_back(via);
          newVias.push_back(via);
        }
        totalCost += routed.cost;
        routeReport.push_back({{"id", connections[index].id},
                               {"net", connections[index].net},
                               {"from", connections[index].from},
                               {"to", connections[index].to},
                               {"fromLayer", connections[index].fromLayer},
                               {"toLayer", connections[index].toLayer},
                               {"cost", routed.cost},
                               {"traceCount", routed.traces.size()},
                               {"viaCount", routed.vias.size()},
                               {"connected", true}});
      } catch (const std::exception& error) {
        failures.push_back(
          {{"pass", pass + 1}, {"connection", connections[index].id}, {"reason", error.what()}});
        failed = true;
        break;
      }
    }
    if (failed) continue;
    const Json drc = scadagent::multilayer(work);
    if (drc.at("valid") != true) {
      failures.push_back({{"pass", pass + 1},
                          {"reason", "final multilayer DRC rejected route"},
                          {"violations", drc.at("violations")}});
      continue;
    }
    const std::string geometry = newTraces.dump() + newVias.dump();
    candidateGeometries.insert(geometry);
    candidates.push_back({{"pass", pass + 1},
                          {"valid", true},
                          {"cost", totalCost},
                          {"traceCount", newTraces.size()},
                          {"viaCount", newVias.size()}});
    if (totalCost < bestCost) {
      bestCost = totalCost;
      selectedPass = pass + 1;
      bestResult = {{"violations", drc.at("violations")},
                    {"board", std::move(work)},
                    {"traces", std::move(newTraces)},
                    {"vias", std::move(newVias)},
                    {"connections", std::move(routeReport)}};
    }
  }
  if (selectedPass != 0)
    return {{"valid", true},
            {"violations", bestResult.at("violations")},
            {"board", bestResult.at("board")},
            {"traces", bestResult.at("traces")},
            {"vias", bestResult.at("vias")},
            {"report",
             {{"passesTried", passes},
              {"successfulCandidates", candidates},
              {"distinctCandidateRoutes", candidateGeometries.size()},
              {"selectedPass", selectedPass},
              {"totalCost", bestCost},
              {"searchBudgetPerCandidate", searchBudget},
              {"connections", bestResult.at("connections")},
              {"failures", failures},
              {"endpointLayersConnected", true}}}};
  return {{"valid", false},
          {"violations", Json::array({{{"type", "unroutable"},
                                       {"message", "No ripup ordering produced a DRC-valid route"}}})},
          {"board", source},
          {"traces", Json::array()},
          {"vias", Json::array()},
          {"report",
           {{"passesTried", passes},
            {"successfulCandidates", candidates},
            {"distinctCandidateRoutes", candidateGeometries.size()},
            {"searchBudget", searchBudget},
            {"failures", failures},
            {"endpointLayersConnected", false}}}};
}

}  // namespace scadagent::eda
