#include "dense.h"

#include "../eda/project.h"
#include "agent.h"
#include "pads/pads.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <queue>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {
using P = std::array<double, 2>;
struct Seg {
  P a, b;
};
struct Shape {
  std::string net, barrel;
  int layer;
  double radius;
  std::vector<Seg> segments;
};
struct Pad {
  std::string name, net;
  P at;
  int layer;
  bool through;
  std::vector<std::size_t> shapes;
};
struct Plane {
  std::string net;
  int layer;
  double inset;
};
struct Cell {
  int layer, x, y;
  auto operator<=>(const Cell&) const = default;
};
struct CellHash {
  std::size_t operator()(Cell c) const noexcept
  {
    std::size_t h = std::hash<int>{}(c.layer);
    h ^= std::hash<int>{}(c.x) + 0x9e3779b9U + (h << 6U) + (h >> 2U);
    h ^= std::hash<int>{}(c.y) + 0x9e3779b9U + (h << 6U) + (h >> 2U);
    return h;
  }
};
struct Q {
  double f, g;
  std::size_t id;
};
struct QMore {
  bool operator()(const Q& a, const Q& b) const
  {
    return std::tie(a.f, a.g, a.id) > std::tie(b.f, b.g, b.id);
  }
};
struct Route {
  std::vector<std::pair<int, std::vector<P>>> traces;
  std::vector<P> vias;
  double cost = 0;
  std::size_t expanded = 0;
};

void need(bool value, const std::string& message)
{
  if (!value) throw std::invalid_argument(message);
}
double number(const Json& value, const std::string& field, double limit = 1'000'000)
{
  need(value.is_number(), field + " must be numeric");
  const double v = value.get<double>();
  need(std::isfinite(v) && std::abs(v) <= limit, field + " must be finite and bounded");
  return v;
}
std::string string(const Json& value, const std::string& field)
{
  need(value.is_string(), field + " must be a string");
  const auto s = value.get<std::string>();
  need(!s.empty() && s.size() <= 128, field + " must be non-empty and at most 128 bytes");
  return s;
}
double distance(P a, P b)
{
  return std::hypot(a[0] - b[0], a[1] - b[1]);
}
bool same(P a, P b)
{
  return distance(a, b) <= 1e-9;
}
double cross(P a, P b, P c)
{
  return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}
double pointSegment(P p, Seg s)
{
  const double dx = s.b[0] - s.a[0], dy = s.b[1] - s.a[1], l = dx * dx + dy * dy;
  if (l < 1e-24) return distance(p, s.a);
  const double t = std::clamp(((p[0] - s.a[0]) * dx + (p[1] - s.a[1]) * dy) / l, 0.0, 1.0);
  return distance(p, {s.a[0] + t * dx, s.a[1] + t * dy});
}
bool on(P p, Seg s)
{
  return std::abs(cross(s.a, s.b, p)) <= 1e-9 && p[0] >= std::min(s.a[0], s.b[0]) - 1e-9 &&
         p[0] <= std::max(s.a[0], s.b[0]) + 1e-9 && p[1] >= std::min(s.a[1], s.b[1]) - 1e-9 &&
         p[1] <= std::max(s.a[1], s.b[1]) + 1e-9;
}
double segmentDistance(Seg a, Seg b)
{
  const double ab0 = cross(a.a, a.b, b.a), ab1 = cross(a.a, a.b, b.b), ba0 = cross(b.a, b.b, a.a),
               ba1 = cross(b.a, b.b, a.b);
  if (((ab0 > 0 && ab1 < 0) || (ab0 < 0 && ab1 > 0)) && ((ba0 > 0 && ba1 < 0) || (ba0 < 0 && ba1 > 0)))
    return 0;
  if ((std::abs(ab0) <= 1e-9 && on(b.a, a)) || (std::abs(ab1) <= 1e-9 && on(b.b, a)) ||
      (std::abs(ba0) <= 1e-9 && on(a.a, b)) || (std::abs(ba1) <= 1e-9 && on(a.b, b)))
    return 0;
  return std::min(
    {pointSegment(a.a, b), pointSegment(a.b, b), pointSegment(b.a, a), pointSegment(b.b, a)});
}

struct Obstacle {
  std::string net;
  int layer;
  double radius;
  Seg segment;
  std::size_t shape;
};
class Spatial
{
public:
  explicit Spatial(double cell) : cell_(cell) {}
  std::size_t add(const Obstacle& obstacle)
  {
    const auto id = items_.size();
    items_.push_back(obstacle);
    std::vector<Cell> occupied;
    const double len = distance(obstacle.segment.a, obstacle.segment.b);
    const int steps = std::max(1, static_cast<int>(std::ceil(len / (cell_ * 0.5))));
    const int inflate = static_cast<int>(std::ceil(obstacle.radius / cell_)) + 1;
    for (int i = 0; i <= steps; ++i) {
      const double t = static_cast<double>(i) / steps;
      const P p{obstacle.segment.a[0] + t * (obstacle.segment.b[0] - obstacle.segment.a[0]),
                obstacle.segment.a[1] + t * (obstacle.segment.b[1] - obstacle.segment.a[1])};
      const int x = static_cast<int>(std::floor(p[0] / cell_)),
                y = static_cast<int>(std::floor(p[1] / cell_));
      for (int dy = -inflate; dy <= inflate; ++dy)
        for (int dx = -inflate; dx <= inflate; ++dx)
          occupied.push_back({.layer = obstacle.layer, .x = x + dx, .y = y + dy});
    }
    std::ranges::sort(occupied);
    occupied.erase(std::ranges::unique(occupied).begin(), occupied.end());
    for (const auto& key : occupied) buckets_[key].push_back(id);
    return id;
  }
  std::vector<std::size_t> query(Seg segment, int layer, double reach)
  {
    std::vector<std::size_t> found;
    const double len = distance(segment.a, segment.b);
    const int steps = std::max(1, static_cast<int>(std::ceil(len / (cell_ * 0.5))));
    const int radius = static_cast<int>(std::ceil(reach / cell_)) + 1;
    for (int i = 0; i <= steps; ++i) {
      const double t = static_cast<double>(i) / steps;
      const P p{segment.a[0] + t * (segment.b[0] - segment.a[0]),
                segment.a[1] + t * (segment.b[1] - segment.a[1])};
      const int x = static_cast<int>(std::floor(p[0] / cell_)),
                y = static_cast<int>(std::floor(p[1] / cell_));
      for (int dy = -radius; dy <= radius; ++dy)
        for (int dx = -radius; dx <= radius; ++dx) {
          const auto it = buckets_.find({.layer = layer, .x = x + dx, .y = y + dy});
          if (it != buckets_.end()) found.insert(found.end(), it->second.begin(), it->second.end());
        }
    }
    std::ranges::sort(found);
    found.erase(std::ranges::unique(found).begin(), found.end());
    checks_ += found.size();
    return found;
  }
  const Obstacle& at(std::size_t index) const { return items_[index]; }
  std::size_t checks() const { return checks_; }

private:
  double cell_;
  std::unordered_map<Cell, std::vector<std::size_t>, CellHash> buckets_;
  std::vector<Obstacle> items_;
  std::size_t checks_ = 0;
};

struct Dsu {
  std::vector<std::size_t> parent;
  void add() { parent.push_back(parent.size()); }
  std::size_t root(std::size_t x)
  {
    while (parent[x] != x) {
      parent[x] = parent[parent[x]];
      x = parent[x];
    }
    return x;
  }
  void join(std::size_t a, std::size_t b)
  {
    a = root(a);
    b = root(b);
    if (a != b) parent[a] = b;
  }
};

class Router
{
public:
  Router(double bw, double bh, double clearance, double grid, double width, double viaDiameter,
         double viaDrill, double viaCost, int layerCount, std::vector<int> layers,
         std::vector<Plane> planes, std::size_t& budget)
    : bw_(bw),
      bh_(bh),
      clearance_(clearance),
      grid_(grid),
      width_(width),
      viaDiameter_(viaDiameter),
      viaDrill_(viaDrill),
      viaCost_(viaCost),
      layerCount_(layerCount),
      layers_(std::move(layers)),
      planes_(std::move(planes)),
      budget_(budget),
      nx_(static_cast<int>(std::floor(bw / grid)) + 1),
      ny_(static_cast<int>(std::floor(bh / grid)) + 1),
      planeCells_(static_cast<std::size_t>(nx_) * ny_),
      spatial_(grid)
  {
  }
  void addShape(const Shape& shape)
  {
    const auto index = shapes_.size();
    shapes_.push_back(shape);
    dsu_.add();
    for (const auto& segment : shape.segments) {
      spatial_.add({.net = shape.net,
                    .layer = shape.layer,
                    .radius = shape.radius,
                    .segment = segment,
                    .shape = index});
      const Seg query = segment;
      for (const auto other : spatial_.query(query, shape.layer, shape.radius)) {
        const auto& item = spatial_.at(other);
        if (item.shape == index || item.net != shape.net || item.layer != shape.layer) continue;
        if (segmentDistance(segment, item.segment) <= shape.radius + item.radius + 1e-9)
          dsu_.join(index, item.shape);
      }
    }
    if (!shape.barrel.empty()) {
      const auto [it, added] = barrels_.emplace(shape.barrel, index);
      if (!added) dsu_.join(index, it->second);
    }
  }
  std::size_t shapeCount() const { return shapes_.size(); }
  std::size_t root(const Pad& pad) { return dsu_.root(pad.shapes.front()); }
  std::size_t obstacleChecks() const { return spatial_.checks(); }
  Route route(const Pad& from, const Pad& to, const std::string& net)
  {
    const std::size_t total = planeCells_ * static_cast<std::size_t>(layerCount_);
    auto idx = [&](int x, int y, int layer) {
      return static_cast<std::size_t>(layer - 1) * planeCells_ + static_cast<std::size_t>(y) * nx_ + x;
    };
    auto const node = [&](std::size_t i) {
      const int layer = static_cast<int>(i / planeCells_) + 1;
      const auto k = i % planeCells_;
      return std::array<int, 3>{static_cast<int>(k % nx_), static_cast<int>(k / nx_), layer};
    };
    auto const pos = [&](const std::array<int, 3>& n) { return P{n[0] * grid_, n[1] * grid_}; };
    auto edgeSafe = [&](P a, P b, int layer) {
      const double r = width_ / 2;
      if (a[0] < r + clearance_ - 1e-9 || a[1] < r + clearance_ - 1e-9 || b[0] < r + clearance_ - 1e-9 ||
          b[1] < r + clearance_ - 1e-9 || a[0] > bw_ - r - clearance_ + 1e-9 ||
          a[1] > bh_ - r - clearance_ + 1e-9 || b[0] > bw_ - r - clearance_ + 1e-9 ||
          b[1] > bh_ - r - clearance_ + 1e-9)
        return false;
      for (const auto& pl : planes_)
        if (pl.layer == layer && pl.net != net) {
          const double inset = pl.inset + r + clearance_;
          auto const inside = [&](P p) {
            return p[0] >= inset - 1e-9 && p[0] <= bw_ - inset + 1e-9 && p[1] >= inset - 1e-9 &&
                   p[1] <= bh_ - inset + 1e-9;
          };
          if (inside(a) || inside(b)) return false;
        }
      const Seg segment{.a = a, .b = b};
      for (const auto id : spatial_.query(segment, layer, r + clearance_)) {
        const auto& obstacle = spatial_.at(id);
        if (obstacle.net == net) continue;
        if (segmentDistance(segment, obstacle.segment) + 1e-9 < r + obstacle.radius + clearance_)
          return false;
      }
      return true;
    };
    auto const viaSafe = [&](P p) {
      const double r = viaDiameter_ / 2;
      if (p[0] < r + clearance_ || p[1] < r + clearance_ || p[0] > bw_ - r - clearance_ ||
          p[1] > bh_ - r - clearance_)
        return false;
      for (int layer = 1; layer <= layerCount_; ++layer)
        for (const auto id : spatial_.query({.a = p, .b = p}, layer, r + clearance_)) {
          const auto& obstacle = spatial_.at(id);
          if (obstacle.net != net &&
              pointSegment(p, obstacle.segment) + 1e-9 < r + obstacle.radius + clearance_)
            return false;
        }
      for (const auto& pl : planes_)
        if (pl.net != net) {
          const double inset = pl.inset + viaDiameter_ / 2 + clearance_;
          if (p[0] < inset - 1e-9 || p[0] > bw_ - inset - 1e-9 || p[1] < inset - 1e-9 ||
              p[1] > bh_ - inset - 1e-9)
            return false;
        }
      return true;
    };
    for (const int layer : layers_)
      if ((from.through || from.layer == layer) && (to.through || to.layer == layer) &&
          edgeSafe(from.at, to.at, layer)) {
        Route direct;
        direct.traces.emplace_back(layer, std::vector<P>{from.at, to.at});
        direct.cost = distance(from.at, to.at);
        return direct;
      }
    auto const candidates = [&](const Pad& pad) {
      std::vector<std::pair<std::size_t, double>> out;
      const int cx = static_cast<int>(std::llround(pad.at[0] / grid_)),
                cy = static_cast<int>(std::llround(pad.at[1] / grid_));
      for (const int l : layers_)
        if (pad.through || pad.layer == l)
          for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
              const int x = cx + dx, y = cy + dy;
              if (x < 0 || y < 0 || x >= nx_ || y >= ny_) continue;
              const P p{x * grid_, y * grid_};
              if (distance(p, pad.at) > grid_ * 1.42 + 1e-9 || !edgeSafe(pad.at, p, l)) continue;
              out.emplace_back(idx(x, y, l), distance(p, pad.at));
            }
      return out;
    };
    const auto starts = candidates(from), goals = candidates(to);
    need(!starts.empty() && !goals.empty(), "no safe grid access near dense-route pad");
    std::vector<double> tail(total, std::numeric_limits<double>::infinity());
    for (const auto& [i, c] : goals) tail[i] = std::min(tail[i], c);
    std::vector<double> best(total, std::numeric_limits<double>::infinity());
    std::vector<std::size_t> previous(total, std::numeric_limits<std::size_t>::max());
    std::vector<bool> closed(total, false);
    std::priority_queue<Q, std::vector<Q>, QMore> open;
    for (const auto& [i, c] : starts)
      if (c < best[i]) {
        best[i] = c;
        const auto n = node(i);
        open.push({.f = c + distance(pos(n), to.at), .g = c, .id = i});
      }
    double solution = std::numeric_limits<double>::infinity();
    std::size_t found = std::numeric_limits<std::size_t>::max();
    Route result;
    constexpr int step[8][2]{{0, -1}, {1, 0}, {0, 1}, {-1, 0}, {1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
    while (!open.empty() && budget_ > 0) {
      const auto current = open.top();
      open.pop();
      if (current.g > best[current.id] + 1e-9 || closed[current.id]) continue;
      if (current.f >= solution - 1e-9) break;
      closed[current.id] = true;
      ++result.expanded;
      --budget_;
      if (std::isfinite(tail[current.id])) {
        const double cost = current.g + tail[current.id];
        if (cost < solution) {
          solution = cost;
          found = current.id;
        }
        continue;
      }
      const auto n = node(current.id);
      const P a = pos(n);
      for (const auto& d : step) {
        const int x = n[0] + d[0], y = n[1] + d[1];
        if (x < 0 || y < 0 || x >= nx_ || y >= ny_) continue;
        const P b{x * grid_, y * grid_};
        if (!edgeSafe(a, b, n[2])) continue;
        const auto next = idx(x, y, n[2]);
        if (closed[next]) continue;
        const double g = current.g + distance(a, b);
        if (g + 1e-9 >= best[next]) continue;
        best[next] = g;
        previous[next] = current.id;
        open.push({.f = g + distance(b, to.at), .g = g, .id = next});
      }
      if (viaSafe(a))
        for (const int l : layers_)
          if (l != n[2]) {
            const auto next = idx(n[0], n[1], l);
            if (closed[next]) continue;
            const double g = current.g + viaCost_;
            if (g + 1e-9 >= best[next]) continue;
            best[next] = g;
            previous[next] = current.id;
            open.push({.f = g + distance(a, to.at), .g = g, .id = next});
          }
    }
    need(found != std::numeric_limits<std::size_t>::max(),
         "dense A* found no DRC-safe route within shared budget");
    std::vector<std::size_t> path;
    for (auto i = found; i != std::numeric_limits<std::size_t>::max(); i = previous[i]) {
      path.push_back(i);
      if (previous[i] == std::numeric_limits<std::size_t>::max()) break;
    }
    std::ranges::reverse(path);
    std::vector<P> points{from.at};
    std::vector<int> pointLayers{node(path.front())[2]};
    for (const auto i : path) {
      const auto n = node(i);
      const P p = pos(n);
      if (!same(points.back(), p) || pointLayers.back() != n[2]) {
        points.push_back(p);
        pointLayers.push_back(n[2]);
      }
    }
    if (!same(points.back(), to.at)) {
      points.push_back(to.at);
      pointLayers.push_back(node(path.back())[2]);
    }
    std::vector<P> clean;
    std::vector<int> cleanLayer;
    for (std::size_t i = 0; i < points.size(); ++i) {
      if (!clean.empty() && same(clean.back(), points[i]) && cleanLayer.back() == pointLayers[i])
        continue;
      while (clean.size() >= 2 && cleanLayer.back() == pointLayers[i] &&
             cleanLayer[cleanLayer.size() - 2] == cleanLayer.back() &&
             std::abs(cross(clean[clean.size() - 2], clean.back(), points[i])) <= 1e-9) {
        clean.pop_back();
        cleanLayer.pop_back();
      }
      clean.push_back(points[i]);
      cleanLayer.push_back(pointLayers[i]);
    }
    std::vector<P> currentPoints{clean.front()};
    int currentLayer = cleanLayer.front();
    for (std::size_t i = 1; i < clean.size(); ++i) {
      if (cleanLayer[i] != currentLayer) {
        if (!same(currentPoints.back(), clean[i])) currentPoints.push_back(clean[i]);
        if (currentPoints.size() > 1) result.traces.emplace_back(currentLayer, currentPoints);
        if (result.vias.empty() || !same(result.vias.back(), clean[i])) result.vias.push_back(clean[i]);
        currentPoints = {clean[i]};
        currentLayer = cleanLayer[i];
      } else currentPoints.push_back(clean[i]);
    }
    if (currentPoints.size() > 1) result.traces.emplace_back(currentLayer, currentPoints);
    result.cost = solution;
    return result;
  }
  void addRouted(const Route& route, const std::string& net,
                 const std::vector<std::size_t>& endpointShapes, double width, std::size_t idBase)
  {
    std::vector<std::size_t> added;
    for (auto [layer, points] : route.traces) {
      Shape shape{.net = net, .barrel = "", .layer = layer, .radius = width / 2, .segments = {}};
      for (std::size_t j = 1; j < points.size(); ++j)
        shape.segments.push_back({.a = points[j - 1], .b = points[j]});
      const auto si = shapes_.size();
      addShape(shape);
      added.push_back(si);
    }
    for (std::size_t vi = 0; vi < route.vias.size(); ++vi)
      for (int l = 1; l <= layerCount_; ++l) {
        Shape const shape{.net = net,
                          .barrel = "dense-via:" + std::to_string(idBase + vi),
                          .layer = l,
                          .radius = viaDiameter_ / 2,
                          .segments = {{.a = route.vias[vi], .b = route.vias[vi]}}};
        const auto si = shapes_.size();
        addShape(shape);
        added.push_back(si);
      }
    if (!endpointShapes.empty()) {
      for (const auto si : added) dsu_.join(endpointShapes.front(), si);
      for (const auto si : endpointShapes) dsu_.join(endpointShapes.front(), si);
    }
  }
  Spatial& spatial() { return spatial_; }

private:
  double bw_, bh_, clearance_, grid_, width_, viaDiameter_, viaDrill_, viaCost_;
  int layerCount_;
  std::vector<int> layers_;
  std::vector<Plane> planes_;
  std::size_t& budget_;
  int nx_, ny_;
  std::size_t planeCells_;
  Spatial spatial_;
  std::vector<Shape> shapes_;
  Dsu dsu_;
  std::map<std::string, std::size_t> barrels_;
};

}  // namespace

Json dense(const Json& args)
{
  need(args.is_object(), "dense request must be an object");
  const std::set<std::string> allowed{"action",  "project", "expectedRevision", "grid",
                                      "width",   "layers",  "diameter",         "drill",
                                      "viaCost", "nets"};
  for (const auto& [k, v] : args.items()) {
    (void)v;
    need(allowed.contains(k), "unexpected dense field: " + k);
  }
  need(args.contains("action") && args.at("action").is_string(), "dense action is required");
  const auto action = args.at("action").get<std::string>();
  need(action == "preview" || action == "apply", "action must be preview or apply");
  need(args.contains("project") && args.at("project").is_object() && args.contains("expectedRevision") &&
         args.at("expectedRevision").is_number_integer(),
       "dense requires project and integer expectedRevision");
  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  need(state.at("revision") == args.at("expectedRevision"), "Stale dense project revision");
  need(state.contains("report") && state.at("report").contains("assembly"),
       "dense requires a placed PCB board");
  const auto& board = state.at("report").at("assembly");
  need(board.contains("layers") && board.at("layers").is_number_integer(),
       "dense requires multilayer board.layers");
  const int layerCount = board.at("layers").get<int>();
  need(layerCount >= 2 && layerCount <= 8, "dense requires 2-8 copper layers");
  const double bw = number(board.at("width"), "board.width"),
               bh = number(board.at("height"), "board.height"),
               clearance = board.value("clearance", Json(0.2));
  const double grid = args.contains("grid") ? number(args.at("grid"), "grid", 1000) : 1;
  const double width = args.contains("width") ? number(args.at("width"), "width", 1000) : 0.6;
  const double viaDiameter =
    args.contains("diameter") ? number(args.at("diameter"), "diameter", 1000) : 1.2;
  const double viaDrill = args.contains("drill") ? number(args.at("drill"), "drill", 1000) : 0.6;
  const double viaCost = args.contains("viaCost") ? number(args.at("viaCost"), "viaCost", 10000) : 5;
  need(grid >= 0.5 && width > 0 && viaDiameter > 0 && viaDrill > 0 && viaDrill < viaDiameter &&
         viaCost >= 0,
       "dense grid/width/via settings are out of range");
  const int nx = static_cast<int>(std::floor(bw / grid)) + 1,
            ny = static_cast<int>(std::floor(bh / grid)) + 1;
  need(static_cast<std::uint64_t>(nx) * ny * static_cast<std::uint64_t>(layerCount) <= 1'000'000,
       "dense board exceeds 1000000 layer cells; increase grid spacing");
  std::vector<int> layers;
  if (args.contains("layers")) {
    need(args.at("layers").is_array() && !args.at("layers").empty() && args.at("layers").size() <= 8,
         "layers must be a non-empty array of at most 8 layers");
    std::set<int> used;
    for (const auto& value : args.at("layers")) {
      need(value.is_number_integer(), "layers must contain integers");
      const int l = value.get<int>();
      need(l >= 1 && l <= layerCount && used.insert(l).second,
           "layers must be unique valid copper layers");
      layers.push_back(l);
    }
  } else
    for (int l = 1; l <= layerCount; ++l) layers.push_back(l);
  const auto expanded = scadagent::pcb(board).at("expanded");
  const Json empty = Json::array();
  const auto& padJson = expanded.value("pads", empty);
  const auto& traces = board.value("traces", empty);
  const auto& vias = board.value("vias", empty);
  const auto& planeJson = board.value("planes", empty);
  need(padJson.size() <= 512 && traces.size() <= 512 && vias.size() <= 512,
       "dense board exceeds supported fabrication counts");
  std::vector<Plane> planes;
  for (const auto& p : planeJson)
    planes.push_back({.net = string(p.at("net"), "plane.net"),
                      .layer = p.value("layer", Json(1)).get<int>(),
                      .inset = p.value("clearance", Json(clearance)).get<double>()});
  std::size_t budget = 5'000'000;
  Router router(bw, bh, clearance, grid, width, viaDiameter, viaDrill, viaCost, layerCount, layers,
                planes, budget);
  std::vector<Pad> pads;
  std::map<std::string, std::vector<std::size_t>> netPads;
  for (const auto& p : padJson) {
    Pad pad{
      .name = string(p.at("name"), "pad.name"),
      .net = string(p.at("net"), "pad.net"),
      .at = {number(p.at("x"), "pad.x"), number(p.at("y"), "pad.y")},
      .layer = p.value("layer", Json(1)).get<int>(),
      .through = p.contains("drill") && p.at("drill").is_number() && p.at("drill").get<double>() > 0,
      .shapes = {}};
    const auto copper = pads::capsules(p);
    const bool joined = pad.through || copper.size() > 1;
    const int first = pad.through ? 1 : pad.layer, last = pad.through ? layerCount : pad.layer;
    for (int l = first; l <= last; ++l) {
      const auto si = router.shapeCount();
      router.addShape({.net = pad.net,
                       .barrel = joined ? "pad:" + pad.name : "",
                       .layer = l,
                       .radius = copper.front().radius,
                       .segments = {{.a = copper.front().a, .b = copper.front().b}}});
      pad.shapes.push_back(si);
      for (std::size_t part = 1; part < copper.size(); ++part)
        router.addShape({.net = pad.net,
                         .barrel = "pad:" + pad.name,
                         .layer = l,
                         .radius = copper[part].radius,
                         .segments = {{.a = copper[part].a, .b = copper[part].b}}});
    }
    netPads[pad.net].push_back(pads.size());
    pads.push_back(std::move(pad));
  }
  for (const auto& hole : pads::unplated(expanded))
    for (int l = 1; l <= layerCount; ++l)
      router.addShape({.net = "",
                       .barrel = "",
                       .layer = l,
                       .radius = hole.diameter / 2,
                       .segments = {{.a = hole.axis().first, .b = hole.axis().second}}});
  std::size_t segments = 0;
  for (const auto& t : traces) {
    const auto& points = t.at("points");
    need(points.size() >= 2 && segments + points.size() - 1 <= 2048,
         "dense existing trace segment limit exceeded");
    segments += points.size() - 1;
    std::vector<Seg> shapeSegments;
    for (std::size_t i = 1; i < points.size(); ++i)
      shapeSegments.push_back(
        {.a = {number(points[i - 1][0], "trace.x"), number(points[i - 1][1], "trace.y")},
         .b = {number(points[i][0], "trace.x"), number(points[i][1], "trace.y")}});
    router.addShape({.net = string(t.at("net"), "trace.net"),
                     .barrel = "",
                     .layer = t.value("layer", Json(1)).get<int>(),
                     .radius = number(t.at("width"), "trace.width") / 2,
                     .segments = std::move(shapeSegments)});
  }
  for (const auto& v : vias) {
    const auto net = string(v.at("net"), "via.net"), id = string(v.at("id"), "via.id");
    const P p{number(v.at("x"), "via.x"), number(v.at("y"), "via.y")};
    const auto kind = v.value("kind", std::string("through"));
    need(kind == "through" || kind == "blind" || kind == "buried",
         "via kind must be through, blind or buried");
    const int fromLayer = v.value("fromLayer", Json(1)).get<int>(),
              toLayer = v.value("toLayer", Json(layerCount)).get<int>();
    need(fromLayer >= 1 && toLayer <= layerCount && fromLayer < toLayer,
         "via span is outside board stack");
    if (kind == "through")
      need(fromLayer == 1 && toLayer == layerCount, "through via must span every copper layer");
    if (kind == "blind")
      need((fromLayer == 1 && toLayer < layerCount) || (fromLayer > 1 && toLayer == layerCount),
           "blind via must terminate on an outer layer");
    if (kind == "buried")
      need(fromLayer > 1 && toLayer < layerCount, "buried via must stay between inner layers");
    for (int l = fromLayer; l <= toLayer; ++l)
      router.addShape({.net = net,
                       .barrel = "via:" + id,
                       .layer = l,
                       .radius = number(v.at("diameter"), "via.diameter") / 2,
                       .segments = {{.a = p, .b = p}}});
  }
  std::set<std::string> selected;
  if (args.contains("nets")) {
    need(args.at("nets").is_array() && args.at("nets").size() <= 512,
         "nets must be an array with at most 512 entries");
    for (const auto& n : args.at("nets"))
      need(selected.insert(string(n, "nets item")).second, "duplicate net in dense request");
  } else
    for (const auto& [net, list] : netPads) {
      (void)list;
      selected.insert(net);
    }
  for (const auto& net : selected) need(netPads.contains(net), "selected net has no pads: " + net);
  std::set<std::string> traceIds, viaIds;
  for (const auto& t : traces) traceIds.insert(t.at("id").get<std::string>());
  for (const auto& v : vias) viaIds.insert(v.at("id").get<std::string>());
  Json changes = Json::array(), newTraces = Json::array(), newVias = Json::array(),
       netMeta = Json::array();
  std::size_t totalExpanded = 0, serial = 0;
  double totalCost = 0;
  for (const auto& net : selected) {
    const auto& ids = netPads.at(net);
    std::size_t before = 0;
    {
      std::set<std::size_t> roots;
      for (const auto id : ids) roots.insert(router.root(pads[id]));
      before = roots.size();
    }
    std::vector<std::tuple<double, std::string, std::string, std::size_t, std::size_t>> edges;
    for (std::size_t i = 0; i < ids.size(); ++i)
      for (std::size_t j = i + 1; j < ids.size(); ++j)
        if (router.root(pads[ids[i]]) != router.root(pads[ids[j]]))
          edges.emplace_back(distance(pads[ids[i]].at, pads[ids[j]].at), pads[ids[i]].name,
                             pads[ids[j]].name, ids[i], ids[j]);
    std::ranges::sort(edges);
    std::size_t routeCount = 0, viaCount = 0;
    double netCost = 0;
    for (const auto& [edgeCost, aName, bName, aIndex, bIndex] : edges) {
      (void)edgeCost;
      (void)aName;
      (void)bName;
      if (router.root(pads[aIndex]) == router.root(pads[bIndex])) continue;
      Route route;
      try {
        route = router.route(pads[aIndex], pads[bIndex], net);
      } catch (const std::invalid_argument&) {
        continue;
      }
      need(!route.traces.empty(), "dense router produced no trace segments");
      const auto idBase = serial;
      Json const addedShapes = Json::array();
      for (const auto& [layer, points] : route.traces) {
        std::string id = "dense_" + std::to_string(serial++);
        while (traceIds.contains(id)) id = "dense_" + std::to_string(serial++);
        traceIds.insert(id);
        Json pts = Json::array();
        for (const auto& p : points) pts.push_back({p[0], p[1]});
        Json trace{{"id", id}, {"net", net}, {"width", width}, {"layer", layer}, {"points", pts}};
        changes.push_back({{"collection", "traces"}, {"id", id}, {"after", trace}});
        newTraces.push_back(trace);
      }
      for (const auto& p : route.vias) {
        std::string id = "dense_via_" + std::to_string(serial++);
        while (viaIds.contains(id)) id = "dense_via_" + std::to_string(serial++);
        viaIds.insert(id);
        Json via{{"id", id},         {"net", net}, {"x", p[0]}, {"y", p[1]}, {"diameter", viaDiameter},
                 {"drill", viaDrill}};
        changes.push_back({{"collection", "vias"}, {"id", id}, {"after", via}});
        newVias.push_back(via);
        ++viaCount;
      }
      router.addRouted(route, net, {pads[aIndex].shapes.front(), pads[bIndex].shapes.front()}, width,
                       idBase);
      totalExpanded += route.expanded;
      totalCost += route.cost;
      netCost += route.cost;
      ++routeCount;
    }
    std::set<std::size_t> after;
    for (const auto id : ids) after.insert(router.root(pads[id]));
    need(after.size() <= 1, "dense exhausted route candidates while net remained disconnected: " + net);
    netMeta.push_back({{"net", net},
                       {"componentsBefore", before},
                       {"componentsAfter", after.size()},
                       {"traces", routeCount},
                       {"vias", viaCount},
                       {"cost", netCost}});
  }
  if (changes.empty()) {
    Json result = state;
    result["changes"] = changes;
    result["traces"] = newTraces;
    result["vias"] = newVias;
    result["metadata"] = {{"nets", netMeta},
                          {"traceCount", 0},
                          {"viaCount", 0},
                          {"cells", static_cast<std::size_t>(nx) * ny * layerCount},
                          {"expanded", 0},
                          {"spatialChecks", router.obstacleChecks()},
                          {"searchBudget", 5'000'000},
                          {"cost", 0}};
    return result;
  }
  const auto preview = execute({{"action", "preview"},
                                {"project", args.at("project")},
                                {"expectedRevision", args.at("expectedRevision")},
                                {"changes", changes}});
  if (action == "apply")
    need(preview.at("valid") == true, "dense batch failed final DRC; no changes applied");
  Json result = action == "preview" ? preview
                                    : execute({{"action", "apply"},
                                               {"project", args.at("project")},
                                               {"expectedRevision", args.at("expectedRevision")},
                                               {"changes", changes}});
  result["changes"] = changes;
  result["traces"] = newTraces;
  result["vias"] = newVias;
  result["metadata"] = {{"nets", netMeta},
                        {"traceCount", newTraces.size()},
                        {"viaCount", newVias.size()},
                        {"cells", static_cast<std::size_t>(nx) * ny * layerCount},
                        {"expanded", totalExpanded},
                        {"spatialChecks", router.obstacleChecks()},
                        {"searchBudget", 5'000'000},
                        {"cost", totalCost}};
  return result;
}

}  // namespace scadagent::eda
