#include "boardroute.h"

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
#include <numeric>
#include <queue>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {
using P = std::array<double, 2>;
struct Seg {
  P a, b;
};
struct Shape {
  std::string net, label, barrel;
  int layer;
  double radius;
  std::vector<Seg> segments;
  // Copper of a surface mount pad, where a hole would draw the solder away.
  bool solder = false;
};
struct PadRef {
  std::string name, net;
  P at;
  int layer;
  bool through;
  bool fanout = false;
};
struct Plane {
  std::string net;
  int layer;
  double inset;
};
struct Node {
  int x, y, layer;
};
struct QItem {
  double f, g;
  std::size_t id;
};
struct QGreater {
  bool operator()(const QItem& a, const QItem& b) const
  {
    return std::tie(a.f, a.g, a.id) > std::tie(b.f, b.g, b.id);
  }
};
struct Via {
  P at;
};
struct Route {
  std::vector<std::vector<P>> layerPoints;
  std::vector<int> routeLayers;
  std::vector<Via> vias;
  double cost = 0;
  std::size_t expanded = 0;
};

void need(bool ok, const std::string& message)
{
  if (!ok) throw std::invalid_argument(message);
}
double num(const Json& value, const std::string& name, double max = 1'000'000.0)
{
  need(value.is_number(), name + " must be numeric");
  const double x = value.get<double>();
  need(std::isfinite(x) && std::abs(x) <= max, name + " must be finite and bounded");
  return x;
}
double field(const Json& obj, const char *key, double fallback)
{
  return obj.contains(key) ? num(obj.at(key), key) : fallback;
}
std::string str(const Json& value, const std::string& name)
{
  need(value.is_string(), name + " must be a string");
  const auto s = value.get<std::string>();
  need(!s.empty() && s.size() <= 128, name + " must be non-empty and at most 128 bytes");
  return s;
}
double dist(P a, P b)
{
  return std::hypot(a[0] - b[0], a[1] - b[1]);
}
bool same(P a, P b)
{
  return dist(a, b) <= 1e-9;
}
double cross(P a, P b, P c)
{
  return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}
double pseg(P p, Seg s)
{
  const double dx = s.b[0] - s.a[0], dy = s.b[1] - s.a[1], l = dx * dx + dy * dy;
  if (l <= 1e-24) return dist(p, s.a);
  const double t = std::clamp(((p[0] - s.a[0]) * dx + (p[1] - s.a[1]) * dy) / l, 0.0, 1.0);
  return dist(p, {s.a[0] + t * dx, s.a[1] + t * dy});
}
bool on(P p, Seg s)
{
  return std::abs(cross(s.a, s.b, p)) <= 1e-9 && p[0] >= std::min(s.a[0], s.b[0]) - 1e-9 &&
         p[0] <= std::max(s.a[0], s.b[0]) + 1e-9 && p[1] >= std::min(s.a[1], s.b[1]) - 1e-9 &&
         p[1] <= std::max(s.a[1], s.b[1]) + 1e-9;
}
double segdist(Seg a, Seg b)
{
  const double ac = cross(a.a, a.b, b.a), ad = cross(a.a, a.b, b.b), ca = cross(b.a, b.b, a.a),
               cb = cross(b.a, b.b, a.b);
  if (((ac > 0 && ad < 0) || (ac < 0 && ad > 0)) && ((ca > 0 && cb < 0) || (ca < 0 && cb > 0))) return 0;
  if ((std::abs(ac) <= 1e-9 && on(b.a, a)) || (std::abs(ad) <= 1e-9 && on(b.b, a)) ||
      (std::abs(ca) <= 1e-9 && on(a.a, b)) || (std::abs(cb) <= 1e-9 && on(a.b, b)))
    return 0;
  return std::min({pseg(a.a, b), pseg(a.b, b), pseg(b.a, a), pseg(b.b, a)});
}
double gap(const Shape& a, const Shape& b)
{
  double d = std::numeric_limits<double>::infinity();
  for (const auto& x : a.segments)
    for (const auto& y : b.segments) d = std::min(d, segdist(x, y));
  return d - a.radius - b.radius;
}
struct DSU {
  std::vector<std::size_t> p;
  explicit DSU(std::size_t n = 0) : p(n) { std::ranges::iota(p, 0); }
  std::size_t root(std::size_t x)
  {
    while (p[x] != x) {
      p[x] = p[p[x]];
      x = p[x];
    }
    return x;
  }
  void join(std::size_t a, std::size_t b)
  {
    a = root(a);
    b = root(b);
    if (a != b) p[a] = b;
  }
};

std::vector<std::vector<std::size_t>> connections(
  const std::vector<PadRef>& pads, const std::vector<Shape>& shapes,
  const std::map<std::string, std::vector<std::size_t>>& padShapes, const std::vector<Plane>& planes,
  double boardW, double boardH)
{
  DSU d(shapes.size() + planes.size());
  for (std::size_t i = 0; i < shapes.size(); ++i)
    for (std::size_t j = i + 1; j < shapes.size(); ++j)
      if (shapes[i].net == shapes[j].net && shapes[i].layer == shapes[j].layer &&
          gap(shapes[i], shapes[j]) <= 1e-9)
        d.join(i, j);
  std::map<std::string, std::size_t> barrels;
  for (std::size_t i = 0; i < shapes.size(); ++i)
    if (!shapes[i].barrel.empty()) {
      auto [it, inserted] = barrels.emplace(shapes[i].barrel, i);
      if (!inserted) d.join(i, it->second);
    }
  for (std::size_t pi = 0; pi < planes.size(); ++pi) {
    const auto& plane = planes[pi];
    const double left = plane.inset, bottom = plane.inset, right = boardW - plane.inset,
                 top = boardH - plane.inset;
    for (std::size_t si = 0; si < shapes.size(); ++si) {
      const auto& shape = shapes[si];
      if (shape.net != plane.net || shape.layer != plane.layer) continue;
      bool intersects = false;
      for (const auto& segment : shape.segments) {
        const double minX = std::min(segment.a[0], segment.b[0]) - shape.radius;
        const double maxX = std::max(segment.a[0], segment.b[0]) + shape.radius;
        const double minY = std::min(segment.a[1], segment.b[1]) - shape.radius;
        const double maxY = std::max(segment.a[1], segment.b[1]) + shape.radius;
        intersects = maxX >= left && minX <= right && maxY >= bottom && minY <= top;
        if (intersects) break;
      }
      if (intersects) d.join(si, shapes.size() + pi);
    }
  }
  std::vector<std::vector<std::size_t>> result(pads.size());
  for (const auto& [name, indices] : padShapes) {
    (void)name;
    for (auto pi = std::size_t{0}; pi < pads.size(); ++pi)
      if (pads[pi].name == name) result[pi] = indices;
  }
  for (auto& group : result)
    for (std::size_t i = 1; i < group.size(); ++i) d.join(group[0], group[i]);
  // Return a flattened connectivity component label per pad in a one-element group.
  std::vector<std::vector<std::size_t>> labels(pads.size());
  for (std::size_t i = 0; i < pads.size(); ++i) {
    if (result[i].empty()) continue;
    labels[i].push_back(d.root(result[i][0]));
  }
  return labels;
}

struct Search {
  double width, grid, boardW, boardH, clearance, viaDiameter, viaDrill, viaCost;
  int layerCount;
  std::vector<int> allowed;
  const std::vector<Shape>& shapes;
  const std::vector<Plane>& planes;
  std::size_t& budget;
  std::string net;
  bool viaInPad;
  int nx, ny;
  std::size_t plane;
  // Copper by position, so that a step only looks at its neighbourhood. Each bin lists the segments
  // whose box, grown by the largest distance that matters, touches it.
  struct Item {
    Seg segment;
    double radius;
    int layer;
  };
  static constexpr double binSize = 2;
  int bx, by;
  std::vector<std::vector<Item>> foreign, solder;
  Search(double w, double g, double bw, double bh, double c, double vd, double vdr, double vc, int lc,
         std::vector<int> allow, const std::vector<Shape>& s, const std::vector<Plane>& p,
         std::size_t& searchBudget, std::string n, bool inPad)
    : width(w),
      grid(g),
      boardW(bw),
      boardH(bh),
      clearance(c),
      viaDiameter(vd),
      viaDrill(vdr),
      viaCost(vc),
      layerCount(lc),
      allowed(std::move(allow)),
      shapes(s),
      planes(p),
      budget(searchBudget),
      net(std::move(n)),
      viaInPad(inPad),
      nx(static_cast<int>(std::floor(bw / g + 1e-9)) + 1),
      ny(static_cast<int>(std::floor(bh / g + 1e-9)) + 1),
      plane(static_cast<std::size_t>(nx) * static_cast<std::size_t>(ny)),
      bx(static_cast<int>(bw / binSize) + 1),
      by(static_cast<int>(bh / binSize) + 1),
      foreign(static_cast<std::size_t>(bx) * static_cast<std::size_t>(by)),
      solder(foreign.size())
  {
    const double reach = std::max(width, viaDiameter) / 2 + clearance + 1e-6;
    for (const auto& s : shapes) {
      if (s.net == net && !s.solder) continue;
      auto& bins = s.net == net ? solder : foreign;
      for (const auto& segment : s.segments)
        eachBin(segment, s.radius + reach, [&](std::size_t bin) {
          bins[bin].push_back({.segment = segment, .radius = s.radius, .layer = s.layer});
          return false;
        });
    }
  }
  // Calls visit for the bins under the box of a segment until it returns true. Places off the board
  // count as the nearest bin.
  template <typename Visit>
  bool eachBin(const Seg& s, double grow, Visit&& visit) const
  {
    const auto bin = [](double at, int count) {
      return static_cast<int>(std::clamp(std::floor(at / binSize), 0.0, static_cast<double>(count - 1)));
    };
    const int x1 = bin(std::min(s.a[0], s.b[0]) - grow, bx),
              x2 = bin(std::max(s.a[0], s.b[0]) + grow, bx);
    const int y1 = bin(std::min(s.a[1], s.b[1]) - grow, by),
              y2 = bin(std::max(s.a[1], s.b[1]) + grow, by);
    for (int y = y1; y <= y2; ++y)
      for (int x = x1; x <= x2; ++x)
        if (visit(static_cast<std::size_t>(y) * static_cast<std::size_t>(bx) +
                  static_cast<std::size_t>(x)))
          return true;
    return false;
  }
  std::size_t idx(Node n) const
  {
    return static_cast<std::size_t>(n.layer - 1) * plane + static_cast<std::size_t>(n.y) * nx + n.x;
  }
  Node node(std::size_t id) const
  {
    const int l = static_cast<int>(id / plane) + 1;
    const auto k = id % plane;
    return {.x = static_cast<int>(k % nx), .y = static_cast<int>(k / nx), .layer = l};
  }
  P pos(Node n) const { return {n.x * grid, n.y * grid}; }
  bool layerAllowed(int l) const { return std::ranges::find(allowed, l) != allowed.end(); }
  bool pointClear(P p, double r) const
  {
    return p[0] >= r + clearance - 1e-9 && p[1] >= r + clearance - 1e-9 &&
           p[0] <= boardW - r - clearance + 1e-9 && p[1] <= boardH - r - clearance + 1e-9;
  }
  bool segClear(P a, P b, int l) const
  {
    const double r = width / 2;
    if (!pointClear(a, r) || !pointClear(b, r)) return false;
    for (const auto& pl : planes)
      if (pl.layer == l && pl.net != net) {
        const double m = pl.inset + r + clearance;
        // A foreign plane occupies the board inset rectangle; trace copper cannot enter its clearance
        // envelope.
        const double left = m, bottom = m, right = boardW - m, top = boardH - m;
        if (left <= right && bottom <= top) {
          auto const inside = [&](P p) {
            return p[0] >= left - 1e-9 && p[0] <= right + 1e-9 && p[1] >= bottom - 1e-9 &&
                   p[1] <= top + 1e-9;
          };
          if (inside(a) || inside(b)) return false;
        }
      }
    const Seg seg{.a = a, .b = b};
    return !eachBin(seg, 0, [&](std::size_t bin) {
      return std::ranges::any_of(foreign[bin], [&](const Item& item) {
        return item.layer == l && segdist(seg, item.segment) + 1e-9 < r + item.radius + clearance;
      });
    });
  }
  bool viaClear(P p) const
  {
    const double r = viaDiameter / 2;
    if (!pointClear(p, r)) return false;
    const auto hits = [&](const std::vector<Item>& items, double gap) {
      return std::ranges::any_of(
        items, [&](const Item& item) { return pseg(p, item.segment) + 1e-9 < r + item.radius + gap; });
    };
    if (eachBin({.a = p, .b = p}, 0, [&](std::size_t bin) {
          return hits(foreign[bin], clearance) || (!viaInPad && hits(solder[bin], 0));
        }))
      return false;
    for (const auto& pl : planes)
      if (pl.net != net) {
        const double antipad = viaDiameter / 2 + pl.inset;
        if (p[0] - antipad < pl.inset + clearance - 1e-9 ||
            p[0] + antipad > boardW - pl.inset - clearance + 1e-9 ||
            p[1] - antipad < pl.inset + clearance - 1e-9 ||
            p[1] + antipad > boardH - pl.inset - clearance + 1e-9)
          return false;
      }
    return true;
  }
  Route route(const PadRef& from, const PadRef& to) const
  {
    const auto total = plane * static_cast<std::size_t>(layerCount);
    auto const candidates = [&](const PadRef& pad) {
      std::vector<std::pair<std::size_t, double>> out;
      const int cx = static_cast<int>(std::llround(pad.at[0] / grid)),
                cy = static_cast<int>(std::llround(pad.at[1] / grid));
      for (const int l : allowed)
        if (pad.through || pad.layer == l)
          for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx) {
              const int x = cx + dx, y = cy + dy;
              if (x < 0 || y < 0 || x >= nx || y >= ny) continue;
              const P q{x * grid, y * grid};
              if (dist(q, pad.at) > grid * 1.42 + 1e-9 || !segClear(pad.at, q, l)) continue;
              out.emplace_back(idx({.x = x, .y = y, .layer = l}), dist(q, pad.at));
            }
      return out;
    };
    const auto starts = candidates(from), goals = candidates(to);
    need(!starts.empty() && !goals.empty(), "no safe grid point near a pad endpoint");
    std::vector<double> tail(total, std::numeric_limits<double>::infinity());
    for (const auto& [i, c] : goals) tail[i] = std::min(tail[i], c);
    std::vector<double> best(total, std::numeric_limits<double>::infinity());
    std::vector<std::size_t> prev(total, std::numeric_limits<std::size_t>::max());
    std::vector<bool> closed(total, false);
    std::priority_queue<QItem, std::vector<QItem>, QGreater> open;
    for (const auto& [i, c] : starts)
      if (c < best[i]) {
        best[i] = c;
        const auto n = node(i);
        open.push({.f = c + dist(pos(n), to.at), .g = c, .id = i});
      }
    double solution = std::numeric_limits<double>::infinity();
    std::size_t found = std::numeric_limits<std::size_t>::max();
    Route result;
    constexpr int offsets[8][2]{{0, -1}, {1, 0}, {0, 1}, {-1, 0}, {1, -1}, {1, 1}, {-1, 1}, {-1, -1}};
    while (!open.empty() && budget > 0) {
      const auto cur = open.top();
      open.pop();
      if (cur.g > best[cur.id] + 1e-9 || closed[cur.id]) continue;
      if (cur.f >= solution - 1e-9) break;
      closed[cur.id] = true;
      ++result.expanded;
      --budget;
      if (std::isfinite(tail[cur.id])) {
        const double cost = cur.g + tail[cur.id];
        if (cost < solution) {
          solution = cost;
          found = cur.id;
        }
        continue;
      }
      const Node n = node(cur.id);
      const P p = pos(n);
      for (const auto& o : offsets) {
        const int x = n.x + o[0], y = n.y + o[1];
        if (x < 0 || y < 0 || x >= nx || y >= ny) continue;
        const Node next{.x = x, .y = y, .layer = n.layer};
        const P q = pos(next);
        if (!segClear(p, q, n.layer)) continue;
        const auto ni = idx(next);
        if (closed[ni]) continue;
        const double g = cur.g + dist(p, q);
        if (g + 1e-9 >= best[ni]) continue;
        best[ni] = g;
        prev[ni] = cur.id;
        open.push({.f = g + dist(q, to.at), .g = g, .id = ni});
      }
      if (viaClear(p))
        for (const int l : allowed)
          if (l != n.layer) {
            const Node next{.x = n.x, .y = n.y, .layer = l};
            const auto ni = idx(next);
            if (closed[ni]) continue;
            const double g = cur.g + viaCost;
            if (g + 1e-9 >= best[ni]) continue;
            best[ni] = g;
            prev[ni] = cur.id;
            open.push({.f = g + dist(p, to.at), .g = g, .id = ni});
          }
    }
    need(found != std::numeric_limits<std::size_t>::max(),
         "no DRC-safe multi-layer route found within search bounds");
    std::vector<std::size_t> ids;
    for (auto at = found; at != std::numeric_limits<std::size_t>::max(); at = prev[at]) {
      ids.push_back(at);
      if (prev[at] == std::numeric_limits<std::size_t>::max()) break;
    }
    std::ranges::reverse(ids);
    std::vector<Node> ns;
    ns.reserve(ids.size());
    for (auto const i : ids) ns.push_back(node(i));
    std::vector<P> path{from.at};
    std::vector<int> pathLayers{ns.front().layer};
    for (const auto& n : ns) {
      const P p = pos(n);
      if (!same(path.back(), p) || pathLayers.back() != n.layer) {
        path.push_back(p);
        pathLayers.push_back(n.layer);
      }
    }
    if (!same(path.back(), to.at)) {
      path.push_back(to.at);
      pathLayers.push_back(ns.back().layer);
    }
    // Remove straight grid points without crossing layer-transition markers.
    std::vector<P> clean;
    std::vector<int> cleanL;
    for (std::size_t i = 0; i < path.size(); ++i) {
      if (!clean.empty() && same(clean.back(), path[i]) && cleanL.back() == pathLayers[i]) continue;
      while (clean.size() >= 2 && cleanL.back() == pathLayers[i] &&
             cleanL[cleanL.size() - 2] == cleanL.back() &&
             std::abs(cross(clean[clean.size() - 2], clean.back(), path[i])) <= 1e-9) {
        clean.pop_back();
        cleanL.pop_back();
      }
      clean.push_back(path[i]);
      cleanL.push_back(pathLayers[i]);
    }
    std::vector<P> current{clean.front()};
    int currentLayer = cleanL.front();
    for (std::size_t i = 1; i < clean.size(); ++i) {
      if (cleanL[i] != currentLayer) {
        if (!same(current.back(), clean[i])) current.push_back(clean[i]);
        if (current.size() >= 2) {
          result.layerPoints.push_back(current);
          result.routeLayers.push_back(currentLayer);
        }
        if (result.vias.empty() || !same(result.vias.back().at, clean[i]))
          result.vias.push_back({clean[i]});
        current = {clean[i]};
        currentLayer = cleanL[i];
      } else current.push_back(clean[i]);
    }
    if (current.size() >= 2) {
      result.layerPoints.push_back(current);
      result.routeLayers.push_back(currentLayer);
    }
    result.cost = solution;
    return result;
  }
};

std::string safeId(std::string value)
{
  for (auto& c : value)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' ||
          c == '-'))
      c = '_';
  if (value.empty()) value = "net";
  if (value.size() > 32) value.resize(32);
  return value;
}

}  // namespace

Json boardroute(const Json& args)
{
  need(args.is_object(), "boardroute request must be an object");
  const std::set<std::string> allowed{
    "action",  "project", "expectedRevision", "grid",    "width",   "layers", "diameter", "drill",
    "viaCost", "nets",    "searchBudget",     "fanouts", "viaInPad"};
  for (const auto& [k, v] : args.items()) {
    (void)v;
    need(allowed.contains(k), "unexpected boardroute field: " + k);
  }
  need(args.contains("action") && args.at("action").is_string(), "action is required");
  const auto action = args.at("action").get<std::string>();
  need(action == "preview" || action == "apply", "action must be preview or apply");
  need(args.contains("project") && args.at("expectedRevision").is_number_integer(),
       "project and integer expectedRevision are required");
  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  need(state.contains("design") && state.at("design").contains("board"),
       "project must contain a PCB board");
  const Json& board = state.at("report").at("assembly");
  const int layerCount = board.value("layers", 1);
  need(layerCount >= 1 && layerCount <= 8, "boardroute requires 1-8 copper layers");
  const double bw = num(board.at("width"), "board.width"), bh = num(board.at("height"), "board.height"),
               clearance = field(board, "clearance", 0.2);
  const double grid = args.contains("grid") ? num(args.at("grid"), "grid", 1000) : 1.0;
  const double width = args.contains("width") ? num(args.at("width"), "width", 1000) : 0.6;
  const double diameter = args.contains("diameter") ? num(args.at("diameter"), "diameter", 1000) : 1.2;
  const double drill = args.contains("drill") ? num(args.at("drill"), "drill", 1000) : 0.6;
  const double viaCost = args.contains("viaCost") ? num(args.at("viaCost"), "viaCost", 10000) : 5.0;
  std::size_t budgetLimit = 1'000'000;
  if (args.contains("searchBudget")) {
    need(args.at("searchBudget").is_number_integer() && args.at("searchBudget") > 0 &&
           args.at("searchBudget") <= 1'000'000,
         "searchBudget must be an integer from 1 to 1000000");
    budgetLimit = args.at("searchBudget").get<std::size_t>();
  }
  need(grid >= 0.1 && width > 0 && diameter > 0 && drill > 0 && drill < diameter && viaCost >= 0,
       "grid/width/via dimensions must be positive and viaCost cannot be negative");
  need(!args.contains("viaInPad") || args.at("viaInPad").is_boolean(), "viaInPad must be a boolean");
  const bool viaInPad = args.value("viaInPad", true);
  std::vector<int> layers;
  if (args.contains("layers")) {
    need(args.at("layers").is_array() && !args.at("layers").empty() && args.at("layers").size() <= 8,
         "layers must be a non-empty array with at most eight integers");
    std::set<int> seen;
    for (const auto& x : args.at("layers")) {
      need(x.is_number_integer() && x >= 1 && x <= layerCount,
           "layers must contain valid copper layer numbers");
      const int l = x.get<int>();
      need(l >= 1 && l <= layerCount && seen.insert(l).second,
           "layers must be unique valid copper layers");
      layers.push_back(l);
    }
  } else
    for (int l = 1; l <= layerCount; ++l) layers.push_back(l);

  const auto pcbResult = scadagent::pcb(board);
  const Json& expanded = pcbResult.at("expanded");
  const Json empty = Json::array();
  const Json& padJson = expanded.value("pads", empty);
  const Json& traceJson = board.value("traces", empty);
  const Json& viaJson = board.value("vias", empty);
  const Json& planeJson = board.value("planes", empty);
  std::vector<PadRef> pads;
  std::vector<Shape> shapes;
  std::map<std::string, std::vector<std::size_t>> padShape;
  const auto layerOf = [&](const Json& item) {
    return item.contains("layer") ? item.at("layer").get<int>() : 1;
  };
  for (const auto& p : padJson) {
    const auto net = str(p.at("net"), "pad.net"), name = str(p.at("name"), "pad.name");
    const P at{num(p.at("x"), "pad.x"), num(p.at("y"), "pad.y")};
    const auto copper = pads::capsules(p);
    const double dr =
      p.contains("drill") && p.at("drill").is_number() ? p.at("drill").get<double>() : 0.0;
    const int l = layerOf(p);
    const bool through = dr > 0;
    pads.push_back({.name = name, .net = net, .at = at, .layer = l, .through = through});
    const int first = through ? 1 : l, last = through ? layerCount : l;
    for (int q = first; q <= last; ++q) {
      const auto si = shapes.size();
      shapes.push_back({.net = net,
                        .label = name,
                        .barrel = through ? "pad:" + name : "",
                        .layer = q,
                        .radius = copper.front().radius,
                        .segments = {{.a = copper.front().a, .b = copper.front().b}}});
      shapes.back().solder = !through;
      padShape[name].push_back(si);
      // Further shapes of one pad are joined like the layers of a plated hole.
      if (copper.size() > 1) shapes.back().barrel = "pad:" + name;
      for (std::size_t part = 1; part < copper.size(); ++part)
        shapes.push_back({.net = net,
                          .label = name,
                          .barrel = "pad:" + name,
                          .layer = q,
                          .radius = copper[part].radius,
                          .segments = {{.a = copper[part].a, .b = copper[part].b}},
                          .solder = !through});
    }
  }
  // Unplated holes block every layer and belong to no net.
  for (const auto& hole : pads::unplated(expanded))
    for (int l = 1; l <= layerCount; ++l)
      shapes.push_back({.net = "",
                        .label = hole.name,
                        .barrel = "",
                        .layer = l,
                        .radius = hole.diameter / 2,
                        .segments = {{.a = hole.axis().first, .b = hole.axis().second}}});
  for (const auto& t : traceJson) {
    const auto net = str(t.at("net"), "trace.net"), id = str(t.at("id"), "trace.id");
    const int l = layerOf(t);
    const double r = num(t.at("width"), "trace.width") / 2;
    const auto& ps = t.at("points");
    std::vector<Seg> segs;
    for (std::size_t i = 1; i < ps.size(); ++i)
      segs.push_back({.a = {num(ps[i - 1][0], "x"), num(ps[i - 1][1], "y")},
                      .b = {num(ps[i][0], "x"), num(ps[i][1], "y")}});
    shapes.push_back({.net = net,
                      .label = "trace:" + id,
                      .barrel = "",
                      .layer = l,
                      .radius = r,
                      .segments = std::move(segs)});
  }
  std::map<std::string, std::vector<std::size_t>> viaShapes;
  for (const auto& v : viaJson) {
    const auto net = str(v.at("net"), "via.net"), id = str(v.at("id"), "via.id");
    const P p{num(v.at("x"), "via.x"), num(v.at("y"), "via.y")};
    const double r = num(v.at("diameter"), "via.diameter") / 2;
    const int last = v.value("toLayer", layerCount);
    for (int l = v.value("fromLayer", 1); l <= last; ++l) {
      viaShapes[id].push_back(shapes.size());
      shapes.push_back({.net = net,
                        .label = "via:" + id,
                        .barrel = "via:" + id,
                        .layer = l,
                        .radius = r,
                        .segments = {{.a = p, .b = p}}});
    }
  }
  if (args.contains("fanouts")) {
    need(args.at("fanouts").is_array() && args.at("fanouts").size() <= 512,
         "fanouts must be an array with at most 512 entries");
    std::set<std::string> names;
    for (const auto& fanout : args.at("fanouts")) {
      need(fanout.is_object() && fanout.contains("name") && fanout.contains("net") &&
             fanout.contains("x") && fanout.contains("y") && fanout.contains("layer"),
           "fanout requires name, net, x, y, and layer");
      const auto name = str(fanout.at("name"), "fanout.name");
      const auto net = str(fanout.at("net"), "fanout.net");
      need(names.insert(name).second, "duplicate fanout name: " + name);
      const P at{num(fanout.at("x"), "fanout.x"), num(fanout.at("y"), "fanout.y")};
      need(fanout.at("layer").is_number_integer(), "fanout.layer must be an integer");
      const int layer = fanout.at("layer").get<int>();
      need(layer >= 1 && layer <= layerCount, "fanout.layer is outside the board stack");
      std::vector<std::size_t> linked;
      for (const auto& via : viaJson) {
        if (via.at("net") != net || std::abs(via.at("x").get<double>() - at[0]) > 1e-9 ||
            std::abs(via.at("y").get<double>() - at[1]) > 1e-9)
          continue;
        if (layer < via.value("fromLayer", 1) || layer > via.value("toLayer", layerCount)) continue;
        linked = viaShapes.at(via.at("id").get<std::string>());
        break;
      }
      need(!linked.empty(), "fanout does not match a via on the requested layer: " + name);
      padShape[name] = linked;
      pads.push_back(
        {.name = name, .net = net, .at = at, .layer = layer, .through = false, .fanout = true});
    }
  }
  // Checked here, since a failed search only means that the next pair of pads is tried.
  need((std::floor(bw / grid + 1e-9) + 1) * (std::floor(bh / grid + 1e-9) + 1) * layerCount <= 2'000'000,
       "boardroute grid exceeds 2000000 layer-cells; increase grid spacing");
  std::vector<Plane> planes;
  for (const auto& p : planeJson)
    planes.push_back({.net = str(p.at("net"), "plane.net"),
                      .layer = layerOf(p),
                      .inset = field(p, "clearance", clearance)});

  std::vector<std::string> wanted;
  std::set<std::string> wantedSet;
  if (args.contains("nets")) {
    need(args.at("nets").is_array() && !args.at("nets").empty() && args.at("nets").size() <= 512,
         "nets must be a non-empty array with at most 512 entries");
    for (const auto& n : args.at("nets")) {
      auto name = str(n, "nets item");
      need(wantedSet.insert(name).second, "repeat net in boardroute request");
      wanted.push_back(std::move(name));
    }
  } else {
    for (const auto& p : pads) wantedSet.insert(p.net);
    wanted.assign(wantedSet.begin(), wantedSet.end());
  }
  std::map<std::string, std::vector<std::size_t>> netPads;
  for (std::size_t i = 0; i < pads.size(); ++i)
    if (wantedSet.contains(pads[i].net)) netPads[pads[i].net].push_back(i);
  for (const auto& n : wanted) need(netPads.contains(n), "selected net has no pads: " + n);
  const std::set<std::string> existingTraceIds = [&] {
    std::set<std::string> s;
    for (const auto& x : traceJson) s.insert(x.at("id").get<std::string>());
    return s;
  }();
  const std::set<std::string> existingViaIds = [&] {
    std::set<std::string> s;
    for (const auto& x : viaJson) s.insert(x.at("id").get<std::string>());
    return s;
  }();
  std::set<std::string> usedT = existingTraceIds, usedV = existingViaIds;
  Json changes = Json::array(), newTraces = Json::array(), newVias = Json::array(),
       metadata = Json::array();
  std::size_t generated = 0, searchBudget = budgetLimit;
  double totalCost = 0;
  for (const auto& net : wanted) {
    std::map<std::string, std::vector<std::size_t>> localPadShapes;
    for (const auto& p : pads)
      if (p.net == net) localPadShapes[p.name] = padShape[p.name];
    auto labels = connections(pads, shapes, localPadShapes, planes, bw, bh);
    auto const rootFor = [&](std::size_t i) {
      return labels[i].empty() ? i + shapes.size() + 1 : labels[i][0];
    };
    std::size_t initial = 0;
    {
      std::set<std::size_t> roots;
      for (auto const pi : netPads[net]) roots.insert(rootFor(pi));
      initial = roots.size();
    }
    std::size_t netRoutes = 0, netVias = 0;
    double netCost = 0;
    while (true) {
      std::set<std::size_t> roots;
      for (auto const pi : netPads[net]) roots.insert(rootFor(pi));
      if (roots.size() <= 1) break;
      struct Candidate {
        double d;
        bool fanout;
        std::string a, b;
        std::size_t i, j;
      };
      std::vector<Candidate> candidates;
      const auto& list = netPads[net];
      for (std::size_t ai = 0; ai < list.size(); ++ai)
        for (std::size_t bi = ai + 1; bi < list.size(); ++bi) {
          const auto i = list[ai], j = list[bi];
          if (rootFor(i) == rootFor(j)) continue;
          candidates.push_back({.d = dist(pads[i].at, pads[j].at),
                                .fanout = pads[i].fanout || pads[j].fanout,
                                .a = pads[i].name,
                                .b = pads[j].name,
                                .i = i,
                                .j = j});
        }
      std::ranges::sort(candidates, [](const Candidate& a, const Candidate& b) {
        if (a.fanout != b.fanout) return a.fanout > b.fanout;
        return std::tie(a.d, a.a, a.b) < std::tie(b.d, b.a, b.b);
      });
      bool connected = false;
      for (const auto& c : candidates) {
        Search const search(width, grid, bw, bh, clearance, diameter, drill, viaCost, layerCount, layers,
                            shapes, planes, searchBudget, net, viaInPad);
        Route route;
        try {
          route = search.route(pads[c.i], pads[c.j]);
        } catch (const std::invalid_argument&) {
          continue;
        }
        if (route.layerPoints.empty()) continue;
        for (std::size_t k = 0; k < route.layerPoints.size(); ++k) {
          std::string base = "br_" + safeId(net) + "_" + std::to_string(generated++);
          while (usedT.contains(base)) base += 'x';
          usedT.insert(base);
          Json pts = Json::array();
          for (const auto& p : route.layerPoints[k]) pts.push_back({p[0], p[1]});
          Json trace{{"id", base},
                     {"net", net},
                     {"width", width},
                     {"layer", route.routeLayers[k]},
                     {"points", pts}};
          changes.push_back({{"collection", "traces"}, {"id", base}, {"after", trace}});
          newTraces.push_back(trace);
          for (std::size_t q = 1; q < route.layerPoints[k].size(); ++q)
            shapes.push_back(
              {.net = net,
               .label = "trace:" + base,
               .barrel = "",
               .layer = route.routeLayers[k],
               .radius = width / 2,
               .segments = {{.a = route.layerPoints[k][q - 1], .b = route.layerPoints[k][q]}}});
        }
        for (const auto& via : route.vias) {
          std::string base = "brv_" + safeId(net) + "_" + std::to_string(generated++);
          while (usedV.contains(base)) base += 'x';
          usedV.insert(base);
          Json item{{"id", base},     {"net", net},           {"x", via.at[0]},
                    {"y", via.at[1]}, {"diameter", diameter}, {"drill", drill}};
          changes.push_back({{"collection", "vias"}, {"id", base}, {"after", item}});
          newVias.push_back(item);
          ++netVias;
          for (int l = 1; l <= layerCount; ++l)
            shapes.push_back({.net = net,
                              .label = "via:" + base,
                              .barrel = "via:" + base,
                              .layer = l,
                              .radius = diameter / 2,
                              .segments = {{.a = via.at, .b = via.at}}});
        }
        // Refresh pad component labels after the newly committed candidate route.
        labels = connections(pads, shapes, localPadShapes, planes, bw, bh);
        totalCost += route.cost;
        netCost += route.cost;
        ++netRoutes;
        connected = true;
        break;
      }
      need(connected, "no DRC-safe route found for net '" + net + "'; batch was not applied");
    }
    metadata.push_back({{"net", net},
                        {"componentsBefore", initial},
                        {"componentsAfter", 1},
                        {"routes", netRoutes},
                        {"vias", netVias},
                        {"cost", netCost}});
  }
  if (changes.empty()) {
    Json result = state;
    result["changes"] = changes;
    result["traces"] = newTraces;
    result["vias"] = newVias;
    result["metadata"] = {{"nets", metadata},
                          {"traceCount", 0},
                          {"viaCount", 0},
                          {"expanded", budgetLimit - searchBudget},
                          {"searchBudget", budgetLimit},
                          {"cost", 0},
                          {"grid", grid},
                          {"width", width},
                          {"layers", layers}};
    return result;
  }
  const Json preview = execute({{"action", "preview"},
                                {"project", args.at("project")},
                                {"expectedRevision", args.at("expectedRevision")},
                                {"changes", changes}});
  if (action == "apply")
    need(preview.at("valid") == true, "boardroute batch failed final DRC; no changes applied");
  Json result = action == "preview" ? preview
                                    : execute({{"action", "apply"},
                                               {"project", args.at("project")},
                                               {"expectedRevision", args.at("expectedRevision")},
                                               {"changes", changes}});
  result["changes"] = changes;
  result["traces"] = newTraces;
  result["vias"] = newVias;
  result["metadata"] = {{"nets", metadata},
                        {"traceCount", newTraces.size()},
                        {"viaCount", newVias.size()},
                        {"expanded", budgetLimit - searchBudget},
                        {"searchBudget", budgetLimit},
                        {"cost", totalCost},
                        {"grid", grid},
                        {"width", width},
                        {"layers", layers}};
  return result;
}

}  // namespace scadagent::eda
