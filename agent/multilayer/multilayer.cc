#include "multilayer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <ios>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <utility>
#include <vector>
#include "agent.h"
#include "pads/pads.h"

namespace scadagent {
namespace {

struct Shape {
  std::string net;
  std::string label;
  int layer;
  double radius;
  std::vector<std::pair<Point, Point>> segments;
  bool through;
  std::string barrel;
  bool filled = false;
};

struct Hole {
  std::string net;
  std::string label;
  Point center;
  double diameter;
  int fromLayer;
  int toLayer;
};

int layerValue(const Json& object, const char *key, int count, int fallback)
{
  if (!object.contains(key)) return fallback;
  if (!object.at(key).is_number_integer())
    throw std::invalid_argument(std::string(key) + " must be an integer");
  if (object.at(key).is_number_unsigned()) {
    const auto raw = object.at(key).get<std::uint64_t>();
    if (raw < 1 || std::cmp_greater(raw, count))
      throw std::invalid_argument(std::string(key) + " is outside the board stack");
    return static_cast<int>(raw);
  }
  const auto raw = object.at(key).get<std::int64_t>();
  if (raw < 1 || raw > count)
    throw std::invalid_argument(std::string(key) + " is outside the board stack");
  return static_cast<int>(raw);
}

struct Plane {
  std::string net;
  int layer;
  double clearance;
};

double number(const Json& object, const char *key, double fallback, bool required = false)
{
  if (!object.contains(key)) {
    if (required) throw std::invalid_argument(std::string("missing numeric field: ") + key);
    return fallback;
  }
  if (!object.at(key).is_number())
    throw std::invalid_argument(std::string("field must be numeric: ") + key);
  const double result = object.at(key).get<double>();
  if (!std::isfinite(result) || std::abs(result) > 1'000'000.0)
    throw std::invalid_argument(std::string("field must be finite and within +/-1000000: ") + key);
  return result;
}

std::string stringField(const Json& object, const char *key)
{
  if (!object.contains(key) || !object.at(key).is_string() || object.at(key).get<std::string>().empty())
    throw std::invalid_argument(std::string("missing non-empty string field: ") + key);
  const auto& value = object.at(key).get_ref<const std::string&>();
  if (value.size() > 128) throw std::invalid_argument(std::string(key) + " exceeds 128 bytes");
  return value;
}

int layer(const Json& object, int count, const char *key = "layer")
{
  if (!object.contains(key)) return 1;
  if (!object.at(key).is_number_integer())
    throw std::invalid_argument(std::string(key) + " must be an integer");
  if (object.at(key).is_number_unsigned()) {
    const std::uint64_t raw = object.at(key).get<std::uint64_t>();
    if (raw < 1 || std::cmp_greater(raw, count))
      throw std::invalid_argument(std::string(key) + " is outside the board stack");
    return static_cast<int>(raw);
  }
  const std::int64_t raw = object.at(key).get<std::int64_t>();
  if (raw < 1 || raw > count)
    throw std::invalid_argument(std::string(key) + " is outside the board stack");
  return static_cast<int>(raw);
}

Point point(const Json& value)
{
  if (!value.is_array() || value.size() != 2 || !value[0].is_number() || !value[1].is_number())
    throw std::invalid_argument("trace point must be [x,y]");
  const Point result{value[0].get<double>(), value[1].get<double>()};
  if (!std::isfinite(result[0]) || !std::isfinite(result[1]) || std::abs(result[0]) > 1'000'000.0 ||
      std::abs(result[1]) > 1'000'000.0)
    throw std::invalid_argument("trace point must be finite and within +/-1000000");
  return result;
}

std::string fmt(double value)
{
  std::ostringstream out;
  out << std::fixed << std::setprecision(6) << value;
  return out.str();
}

double shapeDistance(const Shape& a, const Shape& b)
{
  return pads::coreDistance(a.segments, a.filled, b.segments, b.filled) - a.radius - b.radius;
}

bool inBounds(Point p, double radius, double width, double height)
{
  return p[0] - radius >= 0 && p[1] - radius >= 0 && p[0] + radius <= width && p[1] + radius <= height;
}

double distanceToPoint(const Shape& shape, Point p)
{
  return pads::coreDistance(shape.segments, shape.filled, {{p, p}}, false) - shape.radius;
}

struct Obstacle {
  std::vector<std::pair<Point, Point>> segments;
  double radius;
  bool filled = false;
};

double obstacleDistance(const Obstacle& a, const Obstacle& b)
{
  return pads::coreDistance(a.segments, a.filled, b.segments, b.filled) - a.radius - b.radius;
}

std::array<double, 4> obstacleBounds(const Obstacle& obstacle)
{
  std::array<double, 4> bounds{
    std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
    -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
  for (const auto& segment : obstacle.segments) {
    for (const Point p : {segment.first, segment.second}) {
      bounds[0] = std::min(bounds[0], p[0] - obstacle.radius);
      bounds[1] = std::min(bounds[1], p[1] - obstacle.radius);
      bounds[2] = std::max(bounds[2], p[0] + obstacle.radius);
      bounds[3] = std::max(bounds[3], p[1] + obstacle.radius);
    }
  }
  return bounds;
}

bool segmentHitsRect(Point a, Point b, double left, double bottom, double right, double top)
{
  double t0 = 0.0;
  double t1 = 1.0;
  const double dx = b[0] - a[0];
  const double dy = b[1] - a[1];
  const std::array<double, 4> p{-dx, dx, -dy, dy};
  const std::array<double, 4> q{a[0] - left, right - a[0], a[1] - bottom, top - a[1]};
  for (std::size_t i = 0; i < p.size(); ++i) {
    if (std::abs(p[i]) < 1e-15) {
      if (q[i] < 0) return false;
      continue;
    }
    const double ratio = q[i] / p[i];
    if (p[i] < 0) t0 = std::max(t0, ratio);
    else t1 = std::min(t1, ratio);
    if (t0 > t1) return false;
  }
  return true;
}

}  // namespace

Json multilayer(const Json& board)
{
  if (!board.is_object()) throw std::invalid_argument("board must be an object");
  if (board.contains("placements"))
    throw std::invalid_argument("expand component placements before multilayer validation");
  if (!board.contains("layers") || !board.at("layers").is_number_integer())
    throw std::invalid_argument("layers must be an integer from 2 to 8");
  int layers = 0;
  if (board.at("layers").is_number_unsigned()) {
    const std::uint64_t raw = board.at("layers").get<std::uint64_t>();
    if (raw < 2 || raw > 8 || (raw % 2) != 0)
      throw std::invalid_argument("layers must be an even integer from 2 to 8");
    layers = static_cast<int>(raw);
  } else {
    const std::int64_t raw = board.at("layers").get<std::int64_t>();
    if (raw < 2 || raw > 8 || (raw % 2) != 0)
      throw std::invalid_argument("layers must be an even integer from 2 to 8");
    layers = static_cast<int>(raw);
  }
  const double width = number(board, "width", 0, true);
  const double height = number(board, "height", 0, true);
  const double thickness = number(board, "thickness", 1.6);
  const double clearance = number(board, "clearance", 0.2);
  if (width <= 0 || height <= 0 || thickness <= 0 || clearance < 0)
    throw std::invalid_argument(
      "board dimensions and thickness must be positive; clearance cannot be negative");
  if (width > 1'000'000 || height > 1'000'000 || thickness > 1000)
    throw std::invalid_argument("board dimensions exceed supported limits");

  const Json empty = Json::array();
  const Json& pads_json = board.contains("pads") ? board.at("pads") : empty;
  const Json& traces_json = board.contains("traces") ? board.at("traces") : empty;
  const Json& vias_json = board.contains("vias") ? board.at("vias") : empty;
  const Json& planes_json = board.contains("planes") ? board.at("planes") : empty;
  if (!pads_json.is_array() || !traces_json.is_array() || !vias_json.is_array() ||
      !planes_json.is_array())
    throw std::invalid_argument("pads, traces, vias and planes must be arrays");
  if (pads_json.size() > 2048 || traces_json.size() > 2048 || vias_json.size() > 4096 ||
      planes_json.size() > 8)
    throw std::invalid_argument("multilayer board exceeds supported item counts");

  std::vector<Shape> shapes;
  std::vector<Hole> holes;
  std::vector<Plane> planes;
  std::set<std::string> pad_names;
  Json violations = Json::array();
  std::size_t total_segments = 0;
  for (const auto& value : pads_json) {
    if (!value.is_object()) throw std::invalid_argument("each pad must be an object");
    const auto name = stringField(value, "name");
    const auto net = stringField(value, "net");
    if (!pad_names.insert(name).second) throw std::invalid_argument("pad names must be unique");
    const Point center{number(value, "x", 0, true), number(value, "y", 0, true)};
    const double drill = number(value, "drill", 0);
    const auto outline = pads::outline(value);
    if (drill < 0 || drill >= outline.narrow())
      throw std::invalid_argument("pad diameter must be positive; drill must be smaller than pad");
    const int pad_layer = layer(value, layers);
    if (!pads::inBounds(outline, width, height))
      violations.push_back({{"type", "out_of_bounds"}, {"item", name}});
    const auto core = pads::core(outline);
    const int first = drill > 0 ? 1 : pad_layer;
    const int last = drill > 0 ? layers : pad_layer;
    if (shapes.size() + static_cast<std::size_t>(last - first + 1) > 8192)
      throw std::invalid_argument("multilayer board exceeds 8192 copper shapes");
    for (int current = first; current <= last; ++current)
      shapes.push_back({.net = net,
                        .label = name,
                        .layer = current,
                        .radius = core.radius,
                        .segments = core.edges,
                        .through = drill > 0,
                        .barrel = drill > 0 ? "pad:" + name : "",
                        .filled = core.filled});
    if (drill > 0)
      holes.push_back({.net = net,
                       .label = name,
                       .center = center,
                       .diameter = drill,
                       .fromLayer = 1,
                       .toLayer = layers});
  }

  for (std::size_t i = 0; i < traces_json.size(); ++i) {
    const auto& value = traces_json[i];
    if (!value.is_object()) throw std::invalid_argument("each trace must be an object");
    const auto net = stringField(value, "net");
    const int trace_layer = layer(value, layers);
    const double line_width = number(value, "width", 0, true);
    if (line_width <= 0) throw std::invalid_argument("trace width must be positive");
    if (!value.contains("points") || !value.at("points").is_array() || value.at("points").size() < 2)
      throw std::invalid_argument("trace requires at least two points");
    if (value.at("points").size() > 4097 || total_segments + value.at("points").size() - 1 > 8192)
      throw std::invalid_argument("multilayer board exceeds supported trace segment count");
    total_segments += value.at("points").size() - 1;
    std::vector<Point> points;
    for (const auto& raw : value.at("points")) points.push_back(point(raw));
    for (const Point p : points)
      if (!inBounds(p, line_width / 2, width, height))
        violations.push_back({{"type", "out_of_bounds"}, {"item", "trace " + std::to_string(i)}});
    if (shapes.size() >= 8192)
      throw std::invalid_argument("multilayer board exceeds 8192 copper shapes");
    Shape trace{.net = net,
                .label = "trace " + std::to_string(i),
                .layer = trace_layer,
                .radius = line_width / 2,
                .segments = {},
                .through = false,
                .barrel = ""};
    for (std::size_t j = 1; j < points.size(); ++j)
      trace.segments.emplace_back(points[j - 1], points[j]);
    shapes.push_back(std::move(trace));
  }

  for (std::size_t i = 0; i < vias_json.size(); ++i) {
    const auto& value = vias_json[i];
    if (!value.is_object()) throw std::invalid_argument("each via must be an object");
    const auto net = stringField(value, "net");
    const Point center{number(value, "x", 0, true), number(value, "y", 0, true)};
    const double diameter = number(value, "diameter", 0, true);
    const double drill = number(value, "drill", 0, true);
    if (diameter <= 0 || drill <= 0 || drill >= diameter)
      throw std::invalid_argument("via requires positive diameter and drill smaller than diameter");
    const std::string label = value.contains("id")     ? stringField(value, "id")
                              : value.contains("name") ? stringField(value, "name")
                                                       : "via " + std::to_string(i);
    if (!pad_names.insert(label).second)
      throw std::invalid_argument("via and pad names must be unique: " + label);
    const std::string kind = value.value("kind", std::string("through"));
    if (kind != "through" && kind != "blind" && kind != "buried")
      throw std::invalid_argument("via kind must be through, blind or buried");
    if (value.contains("fromLayer") != value.contains("toLayer"))
      throw std::invalid_argument("via fromLayer and toLayer must be provided together");
    const int from_layer = layerValue(value, "fromLayer", layers, 1);
    const int to_layer = layerValue(value, "toLayer", layers, layers);
    if (from_layer >= to_layer)
      throw std::invalid_argument("via span must have distinct ascending fromLayer and toLayer");
    if (kind == "through" && (from_layer != 1 || to_layer != layers))
      throw std::invalid_argument("through via span must cover layers 1..N");
    if (kind == "blind" &&
        !((from_layer == 1 && to_layer < layers) || (from_layer > 1 && to_layer == layers)))
      throw std::invalid_argument("blind via must connect an outer layer to an inner layer");
    if (kind == "buried" && (from_layer == 1 || to_layer == layers))
      throw std::invalid_argument("buried via endpoints must both be inner layers");
    if (!inBounds(center, diameter / 2, width, height))
      violations.push_back({{"type", "out_of_bounds"}, {"item", label}});
    if (shapes.size() + static_cast<std::size_t>(to_layer - from_layer + 1) > 8192)
      throw std::invalid_argument("multilayer board exceeds 8192 copper shapes");
    for (int current = from_layer; current <= to_layer; ++current)
      shapes.push_back({.net = net,
                        .label = label,
                        .layer = current,
                        .radius = diameter / 2,
                        .segments = {{center, center}},
                        .through = true,
                        .barrel = "via:" + std::to_string(i)});
    holes.push_back({.net = net,
                     .label = label,
                     .center = center,
                     .diameter = drill,
                     .fromLayer = from_layer,
                     .toLayer = to_layer});
  }

  // Unplated holes have no net, so the checks below keep copper of every net away from them.
  for (const auto& hole : pads::unplated(board)) {
    if (!inBounds(hole.center, hole.diameter / 2, width, height))
      violations.push_back({{"type", "out_of_bounds"}, {"item", hole.name}});
    holes.push_back({.net = "",
                     .label = hole.name,
                     .center = hole.center,
                     .diameter = hole.diameter,
                     .fromLayer = 1,
                     .toLayer = layers});
  }

  std::set<int> plane_layers;
  for (const auto& value : planes_json) {
    if (!value.is_object()) throw std::invalid_argument("each plane must be an object");
    const auto net = stringField(value, "net");
    const int plane_layer = layer(value, layers);
    const double plane_clearance = number(value, "clearance", clearance);
    if (plane_clearance < 0 || plane_clearance * 2 >= width || plane_clearance * 2 >= height)
      throw std::invalid_argument("plane clearance leaves no board copper area");
    if (!plane_layers.insert(plane_layer).second)
      throw std::invalid_argument("only one plane is allowed per layer");
    if (plane_clearance + 1e-9 < clearance)
      violations.push_back({{"type", "plane_clearance"},
                            {"layer", plane_layer},
                            {"actual", plane_clearance},
                            {"required", clearance}});
    planes.push_back({.net = net, .layer = plane_layer, .clearance = plane_clearance});
  }

  if (shapes.size() > 8192) throw std::invalid_argument("multilayer board exceeds 8192 copper shapes");
  const std::size_t plane_offset = shapes.size();
  std::vector<std::size_t> net_parent(shapes.size() + planes.size());
  for (std::size_t i = 0; i < net_parent.size(); ++i) net_parent[i] = i;
  const auto netRoot = [&net_parent](std::size_t index) {
    while (net_parent[index] != index) index = net_parent[index];
    return index;
  };
  const auto join = [&net_parent, &netRoot](std::size_t a, std::size_t b) {
    net_parent[netRoot(a)] = netRoot(b);
  };
  std::size_t distance_budget = 0;
  for (std::size_t i = 0; i < shapes.size(); ++i) {
    for (std::size_t j = i + 1; j < shapes.size(); ++j) {
      if (shapes[i].layer != shapes[j].layer) continue;
      const std::size_t work = shapes[i].segments.size() * shapes[j].segments.size();
      if (work > 40'000'000 - distance_budget)
        throw std::invalid_argument("multilayer board exceeds supported geometric DRC workload");
      distance_budget += work;
      const double gap = shapeDistance(shapes[i], shapes[j]);
      if (shapes[i].net == shapes[j].net) {
        if (gap <= 1e-9) join(i, j);
      } else if (gap <= 1e-9 || gap + 1e-9 < clearance) {
        if (violations.size() >= 4096) throw std::invalid_argument("too many multilayer DRC violations");
        violations.push_back({{"type", "clearance"},
                              {"a", shapes[i].label},
                              {"b", shapes[j].label},
                              {"layer", shapes[i].layer},
                              {"nets", Json::array({shapes[i].net, shapes[j].net})},
                              {"actual", gap},
                              {"required", clearance}});
      }
    }
  }
  for (std::size_t i = 0; i < shapes.size(); ++i)
    for (std::size_t j = i + 1; j < shapes.size(); ++j)
      if (shapes[i].net == shapes[j].net && shapes[i].through && shapes[j].through &&
          !shapes[i].barrel.empty() && shapes[i].barrel == shapes[j].barrel)
        join(i, j);
  std::size_t drill_work = 0;
  for (const auto& hole : holes) {
    (void)hole;
    for (const auto& shape : shapes) {
      const std::size_t work = shape.segments.size();
      if (work > 40'000'000 - drill_work)
        throw std::invalid_argument("multilayer board exceeds supported drill-clearance workload");
      drill_work += work;
    }
  }
  for (const auto& hole : holes) {
    for (const auto& shape : shapes) {
      if (shape.layer < hole.fromLayer || shape.layer > hole.toLayer) continue;
      if (shape.label == hole.label || shape.net == hole.net) continue;
      const double gap = distanceToPoint(shape, hole.center) - hole.diameter / 2;
      if (gap + 1e-9 < clearance) {
        if (violations.size() >= 4096) throw std::invalid_argument("too many multilayer DRC violations");
        violations.push_back({{"type", "drill_clearance"},
                              {"hole", hole.label},
                              {"item", shape.label},
                              {"layer", shape.layer},
                              {"actual", gap},
                              {"required", clearance}});
      }
    }
  }

  for (const auto& plane : planes) {
    const double left = plane.clearance;
    const double bottom = plane.clearance;
    const double right = width - plane.clearance;
    const double top = height - plane.clearance;
    std::vector<Obstacle> obstacles;
    bool unsupported_trace = false;
    for (const auto& shape : shapes) {
      if (shape.layer == plane.layer && shape.net != plane.net) {
        if (shape.label.starts_with("trace ")) unsupported_trace = true;
        else
          obstacles.push_back({.segments = shape.segments,
                               .radius = shape.radius + plane.clearance,
                               .filled = shape.filled});
      }
    }
    for (const auto& hole : holes) {
      if (hole.net == plane.net && plane.layer >= hole.fromLayer && plane.layer <= hole.toLayer)
        obstacles.push_back({.segments = {{hole.center, hole.center}}, .radius = hole.diameter / 2});
      else if (hole.net.empty())
        obstacles.push_back(
          {.segments = {{hole.center, hole.center}}, .radius = hole.diameter / 2 + plane.clearance});
    }
    if (obstacles.size() > 2048)
      throw std::invalid_argument("plane obstacle count exceeds supported limit");
    std::vector<std::size_t> parent(obstacles.size());
    for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = i;
    const auto root = [&parent](std::size_t index) {
      while (parent[index] != index) index = parent[index];
      return index;
    };
    std::size_t obstacle_work = 0;
    bool cycle = false;
    for (std::size_t i = 0; i < obstacles.size(); ++i) {
      for (std::size_t j = i + 1; j < obstacles.size(); ++j) {
        const std::size_t work = obstacles[i].segments.size() * obstacles[j].segments.size();
        if (work > 2'000'000 - obstacle_work)
          throw std::invalid_argument("plane topology check exceeds supported geometric workload");
        obstacle_work += work;
        if (obstacleDistance(obstacles[i], obstacles[j]) <= 1e-9) {
          const auto ri = root(i);
          const auto rj = root(j);
          if (ri == rj) cycle = true;
          else parent[ri] = rj;
        }
      }
    }
    std::map<std::size_t, std::array<bool, 4>> touches;
    for (std::size_t i = 0; i < obstacles.size(); ++i) {
      const auto bounds = obstacleBounds(obstacles[i]);
      const auto r = root(i);
      auto& edge = touches[r];
      const bool overlaps_y = bounds[3] >= bottom && bounds[1] <= top;
      const bool overlaps_x = bounds[2] >= left && bounds[0] <= right;
      edge[0] = edge[0] || (overlaps_y && bounds[0] <= left);
      edge[1] = edge[1] || (overlaps_y && bounds[2] >= right);
      edge[2] = edge[2] || (overlaps_x && bounds[1] <= bottom);
      edge[3] = edge[3] || (overlaps_x && bounds[3] >= top);
    }
    if (unsupported_trace || cycle)
      violations.push_back(
        {{"type", "plane_split"},
         {"net", plane.net},
         {"layer", plane.layer},
         {"reason", unsupported_trace ? "foreign trace topology is not supported" : "antipad loop"}});
    for (const auto& [component, edge] : touches) {
      if (edge[0] || edge[1] || edge[2] || edge[3]) {
        violations.push_back({{"type", "plane_split"},
                              {"net", plane.net},
                              {"layer", plane.layer},
                              {"obstacle_component", component},
                              {"reason", "antipad reaches plane edge"}});
      }
    }
  }

  for (std::size_t p = 0; p < planes.size(); ++p) {
    const auto& plane = planes[p];
    const double left = plane.clearance;
    const double bottom = plane.clearance;
    const double right = width - plane.clearance;
    const double top = height - plane.clearance;
    for (std::size_t i = 0; i < shapes.size(); ++i) {
      const auto& shape = shapes[i];
      if (shape.layer != plane.layer || shape.net != plane.net) continue;
      bool intersects = false;
      for (const auto& segment : shape.segments) {
        const double r = shape.radius;
        intersects =
          segmentHitsRect(segment.first, segment.second, left - r, bottom - r, right + r, top + r);
        if (intersects) break;
      }
      if (intersects) join(i, plane_offset + p);
    }
  }
  std::map<std::string, std::set<std::size_t>> net_components;
  for (std::size_t i = 0; i < shapes.size(); ++i) net_components[shapes[i].net].insert(netRoot(i));
  for (std::size_t i = 0; i < planes.size(); ++i)
    net_components[planes[i].net].insert(netRoot(plane_offset + i));
  for (const auto& [net, components] : net_components) {
    if (components.size() > 1)
      violations.push_back(
        {{"type", "disconnected_net"}, {"net", net}, {"components", components.size()}});
  }

  constexpr double copper_thickness = 0.035;
  std::ostringstream scad;
  scad << "$fn=48;\nboard_width=" << fmt(width) << ";\nboard_height=" << fmt(height)
       << ";\nboard_thickness=" << fmt(thickness) << ";\ncopper_thickness=" << fmt(copper_thickness)
       << ";\nlayers=" << layers
       << ";\nexplode_layers=0; // Set positive to separate inner copper layers for inspection.\n";
  scad << "difference() {\n  union() {\n    color([0.08,0.32,0.18]) "
          "cube([board_width,board_height,board_thickness]);\n";
  for (int current = 1; current <= layers; ++current) {
    const double z = current == 1
                       ? thickness
                       : (current == layers ? -copper_thickness
                                            : thickness - static_cast<double>(current - 1) * thickness /
                                                            static_cast<double>(layers - 1));
    const char *color =
      current == 1 ? "[0.82,0.55,0.16]"
                   : (current == layers ? "[0.72,0.43,0.12]"
                                        : ((current % 2) ? "[0.77,0.48,0.15]" : "[0.68,0.38,0.10]"));
    scad << "    color(" << color << ") translate([0,0," << fmt(z) << "+(" << layers - current + 1
         << ")*explode_layers]) linear_extrude(height=copper_thickness) union() {\n";
    for (const auto& pad : pads_json) {
      const double drill =
        pad.contains("drill") && !pad.at("drill").is_null() ? number(pad, "drill", 0) : 0;
      if (drill <= 0 && layer(pad, layers) != current) continue;
      scad << "      " << pads::scad(pads::outline(pad)) << "\n";
    }
    for (const auto& trace : traces_json) {
      if (layer(trace, layers) != current) continue;
      const double trace_width = number(trace, "width", 0, true);
      const auto& points = trace.at("points");
      for (std::size_t i = 1; i < points.size(); ++i)
        scad << "      hull() { translate([" << fmt(points[i - 1][0].get<double>()) << ","
             << fmt(points[i - 1][1].get<double>()) << "]) circle(d=" << fmt(trace_width)
             << "); translate([" << fmt(points[i][0].get<double>()) << ","
             << fmt(points[i][1].get<double>()) << "]) circle(d=" << fmt(trace_width) << "); }\n";
    }
    for (const auto& via : vias_json) {
      const int from = layerValue(via, "fromLayer", layers, 1);
      const int to = layerValue(via, "toLayer", layers, layers);
      if (current < from || current > to) continue;
      scad << "      translate([" << fmt(number(via, "x", 0, true)) << ","
           << fmt(number(via, "y", 0, true)) << "]) circle(d=" << fmt(number(via, "diameter", 0, true))
           << ");\n";
    }
    for (const auto& plane : planes) {
      if (plane.layer != current) continue;
      scad << "      translate([" << fmt(plane.clearance) << "," << fmt(plane.clearance)
           << "]) difference() { square([board_width-2*" << fmt(plane.clearance) << ",board_height-2*"
           << fmt(plane.clearance) << "]); union() {\n";
      for (const auto& pad : pads_json) {
        const auto pad_net = stringField(pad, "net");
        const double drill =
          pad.contains("drill") && !pad.at("drill").is_null() ? number(pad, "drill", 0) : 0;
        if (pad_net == plane.net && drill > 0) {
          scad << "        translate([" << fmt(number(pad, "x", 0, true) - plane.clearance) << ","
               << fmt(number(pad, "y", 0, true) - plane.clearance) << "]) circle(d=" << fmt(drill)
               << ");\n";
        } else if (pad_net != plane.net && (drill > 0 || layer(pad, layers) == plane.layer)) {
          auto antipad = pads::outline(pad);
          for (auto& coordinate : antipad.center) coordinate -= plane.clearance;
          scad << "        " << pads::scad(antipad, plane.clearance) << "\n";
        }
      }
      for (const auto& hole : holes)
        if (hole.net.empty())
          scad << "        translate([" << fmt(hole.center[0] - plane.clearance) << ","
               << fmt(hole.center[1] - plane.clearance)
               << "]) circle(d=" << fmt(hole.diameter + 2 * plane.clearance) << ");\n";
      for (const auto& via : vias_json) {
        const int via_from = layerValue(via, "fromLayer", layers, 1);
        const int via_to = layerValue(via, "toLayer", layers, layers);
        if (current < via_from || current > via_to) continue;
        const auto via_net = stringField(via, "net");
        if (via_net == plane.net) {
          scad << "        translate([" << fmt(number(via, "x", 0, true) - plane.clearance) << ","
               << fmt(number(via, "y", 0, true) - plane.clearance)
               << "]) circle(d=" << fmt(number(via, "drill", 0, true)) << ");\n";
        } else {
          scad << "        translate([" << fmt(number(via, "x", 0, true) - plane.clearance) << ","
               << fmt(number(via, "y", 0, true) - plane.clearance)
               << "]) circle(d=" << fmt(number(via, "diameter", 0, true) + 2 * plane.clearance)
               << ");\n";
        }
      }
      for (const auto& trace : traces_json) {
        if (layer(trace, layers) != plane.layer || stringField(trace, "net") == plane.net) continue;
        const double trace_width = number(trace, "width", 0, true) + 2 * plane.clearance;
        const auto& points = trace.at("points");
        for (std::size_t i = 1; i < points.size(); ++i)
          scad << "        hull() { translate([" << fmt(points[i - 1][0].get<double>() - plane.clearance)
               << "," << fmt(points[i - 1][1].get<double>() - plane.clearance)
               << "]) circle(d=" << fmt(trace_width) << "); translate(["
               << fmt(points[i][0].get<double>() - plane.clearance) << ","
               << fmt(points[i][1].get<double>() - plane.clearance) << "]) circle(d=" << fmt(trace_width)
               << "); }\n";
      }
      scad << "      } }\n";
    }
    scad << "    }\n";
  }
  scad << "  }\n";
  for (const auto& hole : holes) {
    const int top_layer = hole.fromLayer;
    const int bottom_layer = hole.toLayer;
    const auto layerZ = [&](int copperLayer) {
      if (copperLayer == 1) return thickness;
      if (copperLayer == layers) return -copper_thickness;
      return thickness -
             static_cast<double>(copperLayer - 1) * thickness / static_cast<double>(layers - 1);
    };
    const double first_z = layerZ(top_layer);
    const double last_z = layerZ(bottom_layer);
    const int first_explode = layers - top_layer + 1;
    const int last_explode = layers - bottom_layer + 1;
    scad << "  translate([" << fmt(hole.center[0]) << "," << fmt(hole.center[1]) << ",min("
         << fmt(first_z) << "+" << first_explode << "*explode_layers," << fmt(last_z) << "+"
         << last_explode << "*explode_layers)-0.1]) cylinder(h=abs((" << fmt(first_z) << "+"
         << first_explode << "*explode_layers)-(" << fmt(last_z) << "+" << last_explode
         << "*explode_layers))"
         << "+copper_thickness+0.2,d=" << fmt(hole.diameter) << ");\n";
  }
  scad << "}\n";

  Json layer_info = Json::array();
  for (int current = 1; current <= layers; ++current) {
    Json info{{"layer", current},
              {"side", current == 1 ? "top" : (current == layers ? "bottom" : "inner")}};
    for (const auto& plane : planes)
      if (plane.layer == current) info["plane"] = plane.net;
    layer_info.push_back(std::move(info));
  }
  return {{"valid", violations.empty()},
          {"violations", violations},
          {"scad", scad.str()},
          {"layers", layers},
          {"layer_info", layer_info},
          {"summary",
           {{"layers", layers},
            {"pads", pads_json.size()},
            {"traces", traces_json.size()},
            {"vias", vias_json.size()},
            {"planes", planes.size()},
            {"nets", net_components.size()}}}};
}

}  // namespace scadagent
