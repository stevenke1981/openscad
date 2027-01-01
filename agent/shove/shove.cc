#include "agent.h"
#include "pads/pads.h"
#include <cstddef>
#include "shove.h"

#include "../eda/project.h"
#include "../routing/routing.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <limits>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

constexpr double epsilon = 1e-7;
constexpr std::size_t maxPushSteps = 4096;

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

std::string token(const Json& object, const char *key)
{
  require(object.is_object() && object.contains(key) && object.at(key).is_string(),
          std::string("expected string field: ") + key);
  const auto value = object.at(key).get<std::string>();
  require(!value.empty() && value.size() <= 128, std::string("invalid string field: ") + key);
  for (const unsigned char c : value)
    require(
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-',
      std::string("invalid token in field: ") + key);
  return value;
}

double finite(const Json& value, const std::string& field)
{
  require(value.is_number(), field + " must be numeric");
  const double number = value.get<double>();
  require(std::isfinite(number) && std::abs(number) <= 1'000'000, field + " must be finite and bounded");
  return number;
}

scadagent::Point readPoint(const Json& value)
{
  require(value.is_array() && value.size() == 2, "trace points must be [x,y]");
  return {finite(value.at(0), "point.x"), finite(value.at(1), "point.y")};
}

struct Trace {
  std::string id;
  std::string net;
  double width = 0;
  int layer = 1;
  std::vector<scadagent::Point> points;
  Json json;
};

Trace readTrace(const Json& value)
{
  Trace result;
  result.id = token(value, "id");
  result.net = token(value, "net");
  require(value.contains("width"), "trace requires width");
  result.width = finite(value.at("width"), "trace.width");
  require(result.width > 0 && result.width <= 1000, "trace.width must be in (0,1000]");
  if (value.contains("layer")) {
    require(value.at("layer").is_number_integer() && value.at("layer") >= 1 && value.at("layer") <= 8,
            "trace.layer must be an integer from 1 to 8");
    result.layer = value.at("layer").get<int>();
  }
  require(value.contains("points") && value.at("points").is_array() && value.at("points").size() >= 2 &&
            value.at("points").size() <= 256,
          "trace.points must contain 2-256 points");
  for (const auto& item : value.at("points")) result.points.push_back(readPoint(item));
  result.json = value;
  return result;
}

struct Closest {
  double distance = 0;
  scadagent::Point onA{};
  scadagent::Point onB{};
  std::size_t segmentA = 0;
  std::size_t segmentB = 0;
};

double dot(scadagent::Point a, scadagent::Point b)
{
  return a[0] * b[0] + a[1] * b[1];
}

scadagent::Point add(scadagent::Point a, scadagent::Point b)
{
  return {a[0] + b[0], a[1] + b[1]};
}

scadagent::Point sub(scadagent::Point a, scadagent::Point b)
{
  return {a[0] - b[0], a[1] - b[1]};
}

scadagent::Point scale(scadagent::Point a, double factor)
{
  return {a[0] * factor, a[1] * factor};
}

bool same(scadagent::Point a, scadagent::Point b)
{
  return a[0] == b[0] && a[1] == b[1];
}

scadagent::Point closestOnSegment(scadagent::Point p, scadagent::Point a, scadagent::Point b)
{
  const auto ab = sub(b, a);
  const double length = dot(ab, ab);
  if (length <= epsilon * epsilon) return a;
  const double t = std::clamp(dot(sub(p, a), ab) / length, 0.0, 1.0);
  return add(a, scale(ab, t));
}

std::pair<scadagent::Point, scadagent::Point> segmentClosest(scadagent::Point a0, scadagent::Point a1,
                                                             scadagent::Point b0, scadagent::Point b1)
{
  const auto u = sub(a1, a0);
  const auto v = sub(b1, b0);
  const auto w = sub(a0, b0);
  const double aa = dot(u, u);
  const double bb = dot(u, v);
  const double cc = dot(v, v);
  const double dd = dot(u, w);
  const double ee = dot(v, w);
  if (aa <= epsilon * epsilon && cc <= epsilon * epsilon) return {a0, b0};
  if (aa <= epsilon * epsilon) return {a0, closestOnSegment(a0, b0, b1)};
  if (cc <= epsilon * epsilon) return {closestOnSegment(b0, a0, a1), b0};

  const double denominator = aa * cc - bb * bb;
  double s =
    denominator > epsilon * epsilon ? std::clamp((bb * ee - cc * dd) / denominator, 0.0, 1.0) : 0.0;
  double t = (bb * s + ee) / cc;
  if (t < 0) {
    t = 0;
    s = std::clamp(-dd / aa, 0.0, 1.0);
  } else if (t > 1) {
    t = 1;
    s = std::clamp((bb - dd) / aa, 0.0, 1.0);
  }
  return {add(a0, scale(u, s)), add(b0, scale(v, t))};
}

Closest closest(const Trace& a, const Trace& b)
{
  Closest result{.distance = std::numeric_limits<double>::infinity()};
  for (std::size_t i = 1; i < a.points.size(); ++i) {
    for (std::size_t j = 1; j < b.points.size(); ++j) {
      const auto [pa, pb] = segmentClosest(a.points[i - 1], a.points[i], b.points[j - 1], b.points[j]);
      const double distance =
        scadagent::segmentDistance(a.points[i - 1], a.points[i], b.points[j - 1], b.points[j]);
      if (distance < result.distance)
        result = {.distance = distance, .onA = pa, .onB = pb, .segmentA = i - 1, .segmentB = j - 1};
    }
  }
  return result;
}

bool inBounds(const Trace& trace, double width, double height, double clearance)
{
  const double margin = clearance + trace.width / 2;
  return std::ranges::all_of(trace.points, [&](const scadagent::Point& p) {
    return p[0] >= margin - epsilon && p[1] >= margin - epsilon && p[0] <= width - margin + epsilon &&
           p[1] <= height - margin + epsilon;
  });
}

double pointTraceDistance(scadagent::Point point, const Trace& trace)
{
  double best = std::numeric_limits<double>::infinity();
  for (std::size_t i = 1; i < trace.points.size(); ++i) {
    const auto closest = closestOnSegment(point, trace.points[i - 1], trace.points[i]);
    best = std::min(best, std::hypot(point[0] - closest[0], point[1] - closest[1]));
  }
  return best;
}

// Each original segment expanded by the allowed displacement is convex.
// A chord is safe if both ends are in the same capsule. Subdivide at bends
// and conservatively reject any span we cannot certify within the budget.
bool covered(Point a, Point b, const Trace& reference, double limit, std::size_t& work, int depth)
{
  bool containsA = false;
  bool containsB = false;
  for (std::size_t i = 1; i < reference.points.size(); ++i) {
    require(work > 0, "Shove search limit exceeded. Shorten the route");
    --work;
    const auto inside = [&](Point p) {
      const auto delta = sub(p, closestOnSegment(p, reference.points[i - 1], reference.points[i]));
      return dot(delta, delta) <= limit * limit;
    };
    const bool first = inside(a);
    const bool second = inside(b);
    if (first && second) return true;
    containsA |= first;
    containsB |= second;
  }
  if (!containsA || !containsB || depth == 0) return false;
  const auto middle = scale(add(a, b), 0.5);
  return covered(a, middle, reference, limit, work, depth - 1) &&
         covered(middle, b, reference, limit, work, depth - 1);
}

bool withinPush(const Trace& path, const Trace& reference, double limit, std::size_t& work)
{
  for (std::size_t i = 1; i < path.points.size(); ++i)
    if (!covered(path.points[i - 1], path.points[i], reference, limit + epsilon, work, 24)) return false;
  return true;
}

double traceLength(const Trace& trace)
{
  double result = 0;
  for (std::size_t i = 1; i < trace.points.size(); ++i) {
    const auto delta = sub(trace.points[i], trace.points[i - 1]);
    result += std::hypot(delta[0], delta[1]);
  }
  return result;
}

std::optional<Trace> endpointPreservingDetour(const Trace& stationary, const Trace& movable,
                                              const Trace& original, const Json& pads,
                                              const std::vector<pads::Hole>& holes, double required,
                                              double boardWidth, double boardHeight, double clearance,
                                              double maxPush, std::size_t& work)
{
  double minX = std::numeric_limits<double>::infinity();
  double maxX = -minX;
  double minY = minX;
  double maxY = -minX;
  for (const auto& p : stationary.points) {
    minX = std::min(minX, p[0]);
    maxX = std::max(maxX, p[0]);
    minY = std::min(minY, p[1]);
    maxY = std::max(maxY, p[1]);
  }
  const auto start = movable.points.front();
  const auto finish = movable.points.back();
  std::optional<Trace> best;
  double bestCost = std::numeric_limits<double>::infinity();
  const std::vector<double> extraOffsets{0, 0.5, 1, 2, 4, 8};
  for (const double extra : extraOffsets) {
    const double margin = required + extra + 1e-5;
    const double left = minX - margin;
    const double right = maxX + margin;
    const double top = minY - margin;
    const double bottom = maxY + margin;
    std::vector<std::vector<scadagent::Point>> candidates{
      {start, {start[0], top}, {finish[0], top}, finish},
      {start, {start[0], bottom}, {finish[0], bottom}, finish},
      {start, {left, start[1]}, {left, finish[1]}, finish},
      {start, {right, start[1]}, {right, finish[1]}, finish}};
    // A jog can leave a channel inside the overall bounding box.
    if (extra == 0) {
      for (const auto& p : stationary.points) {
        for (const double sign : {-1.0, 1.0}) {
          const double row = p[1] + sign * margin;
          const double col = p[0] + sign * margin;
          candidates.push_back({start, {start[0], row}, {finish[0], row}, finish});
          candidates.push_back({start, {col, start[1]}, {col, finish[1]}, finish});
        }
      }
    }
    for (const auto& points : candidates) {
      std::vector<scadagent::Point> compact;
      for (const auto& p : points)
        if (compact.empty() || !same(compact.back(), p)) compact.push_back(p);
      if (compact.size() < 2) continue;
      Trace proposed = movable;
      proposed.points = std::move(compact);
      if (!inBounds(proposed, boardWidth, boardHeight, clearance)) continue;
      bool safe = true;
      for (std::size_t i = 1; i < proposed.points.size() && safe; ++i)
        for (std::size_t j = 1; j < stationary.points.size(); ++j)
          if (scadagent::segmentDistance(proposed.points[i - 1], proposed.points[i],
                                         stationary.points[j - 1], stationary.points[j]) +
                epsilon <
              required) {
            safe = false;
            break;
          }
      for (std::size_t i = 1; i < proposed.points.size() && safe; ++i)
        for (const auto& pad : pads) {
          if (pad.at("net") == movable.net) continue;
          const auto copper = pads::capsules(pad);
          safe = std::ranges::none_of(copper, [&](const pads::Capsule& shape) {
            const double radius = shape.radius + movable.width / 2 + clearance;
            return scadagent::segmentDistance(proposed.points[i - 1], proposed.points[i], shape.a,
                                              shape.b) +
                     epsilon <
                   radius;
          });
          if (!safe) break;
        }
      for (std::size_t i = 1; i < proposed.points.size() && safe; ++i)
        for (const auto& hole : holes)
          if (scadagent::segmentDistance(proposed.points[i - 1], proposed.points[i], hole.axis().first,
                                         hole.axis().second) +
                epsilon <
              hole.diameter / 2 + movable.width / 2 + clearance)
            safe = false;
      if (!safe) continue;
      double deviation = 0;
      for (const auto& p : proposed.points)
        deviation = std::max(deviation, pointTraceDistance(p, original));
      if (deviation > maxPush + epsilon) continue;
      if (!withinPush(proposed, original, maxPush, work) ||
          !withinPush(original, proposed, maxPush, work))
        continue;
      const double cost = traceLength(proposed) + 2 * deviation;
      if (cost < bestCost) {
        proposed.json["points"] = Json::array();
        for (const auto& p : proposed.points) proposed.json["points"].push_back({p[0], p[1]});
        bestCost = cost;
        best = std::move(proposed);
      }
    }
  }
  return best;
}

}  // namespace

Json shove(const Json& args)
{
  require(args.is_object() && args.contains("action") && args.at("action").is_string(),
          "shove action is required");
  const auto action = args.at("action").get<std::string>();
  require(action == "preview" || action == "apply", "action must be preview or apply");
  const std::set<std::string> allowed{"action", "project", "expectedRevision", "id",   "net",
                                      "width",  "layer",   "points",           "mode", "grid",
                                      "locked", "maxPush"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    require(allowed.contains(key), "unexpected shove field: " + key);
  }
  require(args.contains("project") && args.contains("expectedRevision"),
          "shove requires project and expectedRevision");

  const auto id = token(args, "id");
  std::set<std::string> locked;
  if (args.contains("locked")) {
    require(args.at("locked").is_array() && args.at("locked").size() <= 512,
            "locked must be an array with at most 512 trace IDs");
    for (const auto& item : args.at("locked")) {
      Json const wrapper{{"id", item}};
      require(locked.insert(token(wrapper, "id")).second, "locked trace IDs must be unique");
    }
  }
  double maxPush = 10;
  if (args.contains("maxPush")) {
    maxPush = finite(args.at("maxPush"), "maxPush");
    require(maxPush >= 0 && maxPush <= 1000, "maxPush must be in [0,1000]");
  }
  require(!locked.contains(id), "the edited trace cannot be locked");

  Json routeRequest = args;
  routeRequest.erase("locked");
  routeRequest.erase("maxPush");
  routeRequest["action"] = "preview";
  const auto routed = routing(routeRequest);
  const Json& candidate = routed.at("trace");
  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  const auto& board = state.at("design").at("board");
  const auto expanded = scadagent::pcb(state.at("report").at("assembly")).at("expanded");
  const auto pads = expanded.value("pads", Json::array());
  const auto holes = pads::unplated(expanded);
  const double boardWidth = finite(board.at("width"), "board.width");
  const double boardHeight = finite(board.at("height"), "board.height");
  const double clearance =
    board.contains("clearance") ? finite(board.at("clearance"), "board.clearance") : 0.2;
  require(boardWidth > 0 && boardHeight > 0 && clearance >= 0, "invalid board bounds or clearance");
  const auto sourceTraces = board.value("traces", Json::array());
  require(sourceTraces.is_array() && sourceTraces.size() <= 512, "board traces exceed 512 items");
  std::map<std::string, Trace> traces;
  for (const auto& item : sourceTraces) {
    Trace trace = readTrace(item);
    require(traces.emplace(trace.id, std::move(trace)).second, "duplicate board trace ID");
  }
  Trace const edited = readTrace(candidate);
  traces[id] = edited;
  const auto originals = traces;
  std::set<std::string> active{id};
  for (const auto& lockedId : locked)
    require(traces.contains(lockedId), "locked trace does not exist: " + lockedId);
  std::set<std::string> pushed;

  std::size_t workRemaining = 25'000'000;
  bool stable = false;
  for (std::size_t step = 0; step < maxPushSteps; ++step) {
    stable = true;
    for (auto first = traces.begin(); first != traces.end() && stable; ++first) {
      auto second = first;
      ++second;
      for (; second != traces.end(); ++second) {
        if (!active.contains(first->first) && !active.contains(second->first)) continue;
        auto const& a = first->second;
        auto const& b = second->second;
        if (a.layer != b.layer || a.net == b.net) continue;
        const auto pairs = a.points.size() * b.points.size();
        require(pairs <= workRemaining, "Shove search limit exceeded. Shorten the route");
        workRemaining -= pairs;
        const auto near = closest(a, b);
        const double required = (a.width + b.width) / 2 + clearance;
        if (near.distance + epsilon >= required) continue;

        std::string moving;
        if (first->first == id || (active.contains(first->first) && !active.contains(second->first)))
          moving = second->first;
        else if (second->first == id ||
                 (active.contains(second->first) && !active.contains(first->first)))
          moving = first->first;
        else moving = std::max(first->first, second->first);

        if (locked.contains(moving)) {
          const auto alternate = moving == first->first ? second->first : first->first;
          if (alternate == id || locked.contains(alternate))
            throw std::invalid_argument("shove blocked by locked traces: " + first->first + ", " +
                                        second->first);
          moving = alternate;
        }
        require(moving != id, "shove cannot move the edited route");
        auto& movable = traces.at(moving);
        const bool movableIsB = moving == second->first;
        const Trace& stationary = movableIsB ? a : b;
        const auto estimate = (24 + 4 * stationary.points.size()) * 3 *
                              (stationary.points.size() + pads.size() + holes.size());
        require(estimate <= workRemaining, "Shove search limit exceeded. Shorten the route");
        workRemaining -= estimate;
        const auto detour =
          endpointPreservingDetour(stationary, movable, originals.at(moving), pads, holes, required,
                                   boardWidth, boardHeight, clearance, maxPush, workRemaining);
        if (!detour)
          throw std::invalid_argument("no endpoint-preserving detour fits for trace: " + moving);
        movable = *detour;
        active.insert(moving);
        if (moving != id) pushed.insert(moving);
        stable = false;
        break;
      }
    }
    if (stable) break;
  }
  require(stable, "shove propagation exceeded the bounded iteration limit");

  Json changes = Json::array();
  changes.push_back({{"collection", "traces"}, {"id", id}, {"after", traces.at(id).json}});
  for (const auto& pushedId : pushed)
    changes.push_back({{"collection", "traces"}, {"id", pushedId}, {"after", traces.at(pushedId).json}});
  const auto result = execute({{"action", action},
                               {"project", args.at("project")},
                               {"expectedRevision", args.at("expectedRevision")},
                               {"changes", changes}});
  Json pushedIds = Json::array();
  for (const auto& pushedId : pushed) pushedIds.push_back(pushedId);
  auto output = result;
  output["changes"] = std::move(changes);
  output["trace"] = traces.at(id).json;
  output["pushed"] = std::move(pushedIds);
  return output;
}

}  // namespace scadagent::eda
