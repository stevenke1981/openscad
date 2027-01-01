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
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"
#include "pads/pads.h"

namespace scadagent {
namespace {

constexpr std::size_t none = std::numeric_limits<std::size_t>::max();

// Copper of one item on one layer.
struct Shape {
  std::string net;
  std::string label;
  int layer;
  CopperParts copper;
  bool through;
  std::string barrel;
  std::size_t pad = none;            // index into board.pads
  std::vector<std::size_t> rings{};  // unplated holes that this pad surrounds or abuts
};

struct Hole {
  std::string net;
  std::string label;
  pads::Segment axis;  // both ends are the centre of a round hole
  double diameter;     // width of a slot
  int fromLayer;
  int toLayer;
  std::size_t unplated = none;  // index into the unplated holes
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

bool inBounds(Point p, double radius, double width, double height)
{
  return p[0] - radius >= 0 && p[1] - radius >= 0 && p[0] + radius <= width && p[1] + radius <= height;
}

CopperParts bore(const pads::Segment& axis, double radius)
{
  return {{.edges = {axis}, .radius = radius}};
}

CopperParts grown(CopperParts copper, double margin)
{
  for (auto& part : copper) part.radius += margin;
  return copper;
}

std::array<double, 4> copperBounds(const CopperParts& copper)
{
  std::array<double, 4> bounds{
    std::numeric_limits<double>::infinity(), std::numeric_limits<double>::infinity(),
    -std::numeric_limits<double>::infinity(), -std::numeric_limits<double>::infinity()};
  for (const auto& part : copper) {
    for (const auto& segment : part.edges) {
      for (const Point p : {segment.first, segment.second}) {
        bounds[0] = std::min(bounds[0], p[0] - part.radius);
        bounds[1] = std::min(bounds[1], p[1] - part.radius);
        bounds[2] = std::max(bounds[2], p[0] + part.radius);
        bounds[3] = std::max(bounds[3], p[1] + part.radius);
      }
    }
  }
  return bounds;
}

// Whether the parts surround an area that they do not cover. A flood fill from outside on a grid of 512
// cells along the longer side: narrower openings count as closed, areas below 4 cells are ignored.
bool encloses(const CopperParts& copper, std::size_t& work)
{
  const auto bounds = copperBounds(copper);
  const double cell = std::max(bounds[2] - bounds[0], bounds[3] - bounds[1]) / 512;
  const auto cells = [cell](double length) {
    return static_cast<std::size_t>(std::max(0.0, length / cell));
  };
  const std::size_t columns = cells(bounds[2] - bounds[0]) + 3, rows = cells(bounds[3] - bounds[1]) + 3;
  std::vector<char> seen(columns * rows, 0);  // covered by copper or already visited
  for (const auto& part : copper) {
    const auto own = copperBounds({part});
    const std::size_t right = std::min(columns, cells(own[2] - bounds[0]) + 3),
                      top = std::min(rows, cells(own[3] - bounds[1]) + 3);
    for (std::size_t row = cells(own[1] - bounds[1]); row < top; ++row) {
      for (std::size_t column = cells(own[0] - bounds[0]); column < right; ++column) {
        if (seen[row * columns + column] != 0) continue;
        work += part.edges.size();
        if (work > 100'000'000)
          throw std::invalid_argument("plane topology check exceeds supported geometric workload");
        const Point p{bounds[0] + (static_cast<double>(column) - 0.5) * cell,
                      bounds[1] + (static_cast<double>(row) - 0.5) * cell};
        if (pads::coreDistance(part.edges, part.filled, {{p, p}}, false) <= part.radius + 1e-9)
          seen[row * columns + column] = 1;
      }
    }
  }
  std::vector<std::size_t> stack;
  const auto fill = [&](std::size_t start) {
    std::size_t size = 1;
    seen[start] = 1;
    stack.push_back(start);
    while (!stack.empty()) {
      const std::size_t row = stack.back() / columns, column = stack.back() % columns;
      stack.pop_back();
      for (std::size_t y = row == 0 ? 0 : row - 1; y < std::min(rows, row + 2); ++y)
        for (std::size_t x = column == 0 ? 0 : column - 1; x < std::min(columns, column + 2); ++x) {
          if (seen[y * columns + x] != 0) continue;
          seen[y * columns + x] = 1;
          stack.push_back(y * columns + x);
          ++size;
        }
    }
    return size;
  };
  fill(0);  // the first cell lies outside
  for (std::size_t i = 0; i < seen.size(); ++i)
    if (seen[i] == 0 && fill(i) >= 4) return true;
  return false;
}

// 2D OpenSCAD circle or slot, moved by -shift in both axes.
std::string holeShape(const pads::Segment& axis, double diameter, double shift)
{
  const auto at = [shift](Point p) { return "[" + fmt(p[0] - shift) + "," + fmt(p[1] - shift) + "]"; };
  if (axis.first == axis.second)
    return "translate(" + at(axis.first) + ") circle(d=" + fmt(diameter) + ");";
  return "hull() for(p=[" + at(axis.first) + "," + at(axis.second) +
         "]) translate(p) circle(d=" + fmt(diameter) + ");";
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

CopperParts copperParts(const pads::Outline& shape)
{
  if (shape.shapes.empty()) return {pads::core(shape)};
  CopperParts result;
  for (const auto& item : shape.shapes)
    result.push_back(pads::core({.center = shape.center, .shapes = {item}}));
  return result;
}

double copperGap(const CopperParts& a, const CopperParts& b)
{
  double result = std::numeric_limits<double>::infinity();
  for (const auto& x : a)
    for (const auto& y : b)
      result =
        std::min(result, pads::coreDistance(x.edges, x.filled, y.edges, y.filled) - x.radius - y.radius);
  return result;
}

std::size_t edgeCount(const CopperParts& copper)
{
  std::size_t result = 0;
  for (const auto& part : copper) result += part.edges.size();
  return result;
}

std::optional<pads::Hole> platedHole(const Json& pad, const pads::Outline& shape)
{
  const auto hole = pads::hole(pad);
  if (!hole && pad.contains("oblong"))
    throw std::invalid_argument("pad " + pad.value("name", std::string("?")) +
                                " has oblong but no drill. Give the slot width as drill");
  // Callers compare a round hole in a simple pad with the shorter side.
  if (hole && (!shape.shapes.empty() || hole->slot()) &&
      pads::depth(pads::shapes(shape), hole->axis()) <= hole->diameter / 2)
    throw std::invalid_argument("pad " + pad.value("name", std::string("?")) +
                                ": the plated hole breaks out of the copper. Widen the copper around "
                                "the hole or make the drill smaller");
  return hole;
}

CopperRings copperRings(const Json& board, const std::vector<pads::Hole>& unplated)
{
  const Json empty = Json::array();
  const Json& list = board.contains("pads") ? board.at("pads") : empty;
  CopperRings result{.around = std::vector<std::vector<std::size_t>>(list.size()), .mechanical = {}};
  struct Net {
    std::set<std::string> terminals;  // pad names without the @n of further pads of one number
    std::set<std::size_t> holes;
    bool other = false;  // has copper besides the rings
  };
  std::map<std::string, Net> nets;
  for (const auto& hole : unplated)
    if (!hole.net.empty()) nets.try_emplace(hole.net);
  if (nets.empty()) return result;
  for (std::size_t i = 0; i < list.size(); ++i) {
    const auto& pad = list.at(i);
    const auto net = nets.find(pad.value("net", std::string{}));
    if (net == nets.end()) continue;
    const auto copper = pads::shapes(pads::outline(pad));
    bool surrounds = false;
    for (std::size_t h = 0; h < unplated.size(); ++h) {
      if (unplated[h].net != net->first) continue;
      const bool ring = pads::depth(copper, unplated[h].axis()) >= unplated[h].diameter / 2 - 1e-9;
      surrounds = surrounds || ring;
      if (ring || pads::abuts(copper, unplated[h])) result.around[i].push_back(h);
    }
    if (!surrounds || pads::hole(pad)) {
      net->second.other = true;
      continue;
    }
    const auto name = pad.value("name", std::string{});
    net->second.terminals.insert(name.substr(0, name.rfind('@')));
    net->second.holes.insert(result.around[i].begin(), result.around[i].end());
  }
  for (const auto *group : {"traces", "vias", "planes"})
    for (const auto& item : board.contains(group) ? board.at(group) : empty) {
      const auto net = nets.find(item.value("net", std::string{}));
      if (net != nets.end()) net->second.other = true;
    }
  for (const auto& [name, net] : nets)
    if (!net.other && (net.terminals.size() == 1 || net.holes.size() == 1))
      result.mechanical.insert(name);
  return result;
}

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
  for (std::size_t index = 0; index < pads_json.size(); ++index) {
    const auto& value = pads_json[index];
    if (!value.is_object()) throw std::invalid_argument("each pad must be an object");
    const auto name = stringField(value, "name");
    const auto net = stringField(value, "net");
    if (!pad_names.insert(name).second) throw std::invalid_argument("pad names must be unique");
    const double drill = number(value, "drill", 0);
    const auto outline = pads::outline(value);
    if (drill < 0 || (outline.shapes.empty() && drill >= outline.narrow()))
      throw std::invalid_argument("pad diameter must be positive; drill must be smaller than pad");
    const auto hole = platedHole(value, outline);
    const int pad_layer = layer(value, layers);
    if (!pads::inBounds(outline, width, height))
      violations.push_back({{"type", "out_of_bounds"}, {"item", name}});
    const auto copper = copperParts(outline);
    const int first = drill > 0 ? 1 : pad_layer;
    const int last = drill > 0 ? layers : pad_layer;
    if (shapes.size() + static_cast<std::size_t>(last - first + 1) > 8192)
      throw std::invalid_argument("multilayer board exceeds 8192 copper shapes");
    for (int current = first; current <= last; ++current)
      shapes.push_back({.net = net,
                        .label = name,
                        .layer = current,
                        .copper = copper,
                        .through = drill > 0,
                        .barrel = drill > 0 ? "pad:" + name : "",
                        .pad = index});
    if (hole)
      holes.push_back({.net = net,
                       .label = name,
                       .axis = hole->axis(),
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
                .copper = {{.edges = {}, .radius = line_width / 2}},
                .through = false,
                .barrel = ""};
    for (std::size_t j = 1; j < points.size(); ++j)
      trace.copper.front().edges.emplace_back(points[j - 1], points[j]);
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
    if (value.contains("oblong"))
      throw std::invalid_argument(label + ": a via hole is round. Remove oblong or use a pad");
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
                        .copper = bore({center, center}, diameter / 2),
                        .through = true,
                        .barrel = "via:" + std::to_string(i)});
    holes.push_back({.net = net,
                     .label = label,
                     .axis = {center, center},
                     .diameter = drill,
                     .fromLayer = from_layer,
                     .toLayer = to_layer});
  }

  // Unplated holes have no barrel, so nothing is joined through them. The checks below keep all copper
  // away from them except the rings and planes of their own net.
  const auto unplated = pads::unplated(board);
  for (std::size_t i = 0; i < unplated.size(); ++i) {
    const auto& hole = unplated[i];
    const auto axis = hole.axis();
    if (!inBounds(axis.first, hole.diameter / 2, width, height) ||
        !inBounds(axis.second, hole.diameter / 2, width, height))
      violations.push_back({{"type", "out_of_bounds"}, {"item", hole.name}});
    holes.push_back({.net = hole.net,
                     .label = hole.name,
                     .axis = axis,
                     .diameter = hole.diameter,
                     .fromLayer = 1,
                     .toLayer = layers,
                     .unplated = i});
  }
  const auto rings = copperRings(board, unplated);
  for (auto& shape : shapes)
    if (shape.pad != none) shape.rings = rings.around[shape.pad];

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
      const std::size_t work = edgeCount(shapes[i].copper) * edgeCount(shapes[j].copper);
      if (work > 40'000'000 - distance_budget)
        throw std::invalid_argument("multilayer board exceeds supported geometric DRC workload");
      distance_budget += work;
      const double gap = copperGap(shapes[i].copper, shapes[j].copper);
      if (shapes[i].net == shapes[j].net) {
        if (gap <= (shapes[i].pad != none && shapes[j].pad != none ? pads::gridGap : 1e-9)) join(i, j);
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
      const std::size_t work = edgeCount(shape.copper);
      if (work > 40'000'000 - drill_work)
        throw std::invalid_argument("multilayer board exceeds supported drill-clearance workload");
      drill_work += work;
    }
  }
  for (const auto& hole : holes) {
    for (const auto& shape : shapes) {
      if (shape.layer < hole.fromLayer || shape.layer > hole.toLayer) continue;
      if (hole.unplated == none ? shape.label == hole.label || shape.net == hole.net
                                : std::ranges::contains(shape.rings, hole.unplated))
        continue;
      const double gap = copperGap(shape.copper, bore(hole.axis, hole.diameter / 2));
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
    std::vector<CopperParts> obstacles;
    bool unsupported_trace = false;
    for (const auto& shape : shapes) {
      if (shape.layer == plane.layer && shape.net != plane.net) {
        if (shape.label.starts_with("trace ")) unsupported_trace = true;
        else obstacles.push_back(grown(shape.copper, plane.clearance));
      }
    }
    for (const auto& hole : holes) {
      if (hole.net == plane.net && plane.layer >= hole.fromLayer && plane.layer <= hole.toLayer) {
        // Only the drill cuts a plane of the net of a hole, plated or not.
        obstacles.push_back(bore(hole.axis, hole.diameter / 2));
      } else if (hole.unplated != none) {
        // The antipad of a ring of another net already covers that of its hole.
        if (std::ranges::none_of(shapes, [&](const Shape& shape) {
              return shape.layer == plane.layer && shape.net != plane.net &&
                     std::ranges::contains(shape.rings, hole.unplated);
            }))
          obstacles.push_back(bore(hole.axis, hole.diameter / 2 + plane.clearance));
      }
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
    std::vector<std::size_t> cycles;  // one obstacle of each
    for (std::size_t i = 0; i < obstacles.size(); ++i) {
      for (std::size_t j = i + 1; j < obstacles.size(); ++j) {
        const std::size_t work = edgeCount(obstacles[i]) * edgeCount(obstacles[j]);
        if (work > 2'000'000 - obstacle_work)
          throw std::invalid_argument("plane topology check exceeds supported geometric workload");
        obstacle_work += work;
        if (copperGap(obstacles[i], obstacles[j]) <= 1e-9) {
          const auto ri = root(i);
          const auto rj = root(j);
          if (ri == rj) cycles.push_back(i);
          else parent[ri] = rj;
        }
      }
    }
    std::map<std::size_t, std::array<bool, 4>> touches;
    for (std::size_t i = 0; i < obstacles.size(); ++i) {
      const auto bounds = copperBounds(obstacles[i]);
      const auto r = root(i);
      auto& edge = touches[r];
      const bool overlaps_y = bounds[3] >= bottom && bounds[1] <= top;
      const bool overlaps_x = bounds[2] >= left && bounds[0] <= right;
      edge[0] = edge[0] || (overlaps_y && bounds[0] <= left);
      edge[1] = edge[1] || (overlaps_y && bounds[2] >= right);
      edge[2] = edge[2] || (overlaps_x && bounds[1] <= bottom);
      edge[3] = edge[3] || (overlaps_x && bounds[3] >= top);
    }
    if (unsupported_trace)
      violations.push_back({{"type", "plane_split"},
                            {"net", plane.net},
                            {"layer", plane.layer},
                            {"reason", "foreign trace topology is not supported"}});
    // Antipads in a loop can surround plane copper, unless they are so close that they cover it. The
    // antipad of a pad with several shapes can surround plane copper without forming a loop of
    // obstacles, alone or together with its neighbours.
    std::map<std::size_t, CopperParts> groups;
    std::map<std::size_t, std::string> several;
    for (std::size_t i = 0; i < obstacles.size(); ++i) {
      auto& group = groups[root(i)];
      group.insert(group.end(), obstacles[i].begin(), obstacles[i].end());
      if (obstacles[i].size() > 1) several[root(i)] = "antipad encloses plane copper";
    }
    for (const auto i : cycles) several.try_emplace(root(i), "antipad loop");
    std::size_t raster_work = 0;
    for (const auto& [component, reason] : several)
      if (encloses(groups.at(component), raster_work))
        violations.push_back({{"type", "plane_split"},
                              {"net", plane.net},
                              {"layer", plane.layer},
                              {"obstacle_component", component},
                              {"reason", reason}});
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
      for (const auto& part : shape.copper) {
        for (const auto& segment : part.edges) {
          const double r = part.radius;
          intersects =
            segmentHitsRect(segment.first, segment.second, left - r, bottom - r, right + r, top + r);
          if (intersects) break;
        }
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
    if (components.size() > 1 && !rings.mechanical.contains(net))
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
          scad << "        " << holeShape(pads::hole(pad).value().axis(), drill, plane.clearance)
               << "\n";
        } else if (pad_net != plane.net && (drill > 0 || layer(pad, layers) == plane.layer)) {
          auto antipad = pads::outline(pad);
          for (auto& coordinate : antipad.center) coordinate -= plane.clearance;
          scad << "        " << pads::scad(antipad, plane.clearance) << "\n";
        }
      }
      // A plane runs up to an unplated hole of its net, where the drill below cuts it.
      for (const auto& hole : holes)
        if (hole.unplated != none && hole.net != plane.net)
          scad << "        "
               << holeShape(hole.axis, hole.diameter + 2 * plane.clearance, plane.clearance) << "\n";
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
    const auto at = [](Point p) { return "[" + fmt(p[0]) + "," + fmt(p[1]) + "]"; };
    if (hole.axis.first == hole.axis.second)
      scad << "  translate([" << fmt(hole.axis.first[0]) << "," << fmt(hole.axis.first[1]) << ",";
    else
      scad << "  hull() for(p=[" << at(hole.axis.first) << "," << at(hole.axis.second)
           << "]) translate([p[0],p[1],";
    scad << "min(" << fmt(first_z) << "+" << first_explode << "*explode_layers," << fmt(last_z) << "+"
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
