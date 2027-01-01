#include "agent.h"
#include "footprints/footprints.h"
#include "models/models.h"
#include "multilayer/multilayer.h"
#include "pads/pads.h"
#include "rules/rules.h"
#include <cstddef>
#include <ios>
#include <utility>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace scadagent {
namespace {

struct Pad {
  std::string name;
  std::string net;
  pads::Outline outline;
  std::optional<pads::Hole> hole{};
};

struct Trace {
  std::string net;
  double width;
  std::vector<Point> points;
};

struct Copper {
  std::string net;
  CopperParts parts;
  std::string label;
};

double number(const Json& object, const char *key, double fallback, bool required = false)
{
  if (!object.contains(key)) {
    if (required) throw std::invalid_argument(std::string("missing numeric field: ") + key);
    return fallback;
  }
  if (!object.at(key).is_number())
    throw std::invalid_argument(std::string("field must be numeric: ") + key);
  const double value = object.at(key).get<double>();
  if (!std::isfinite(value) || std::abs(value) > 1'000'000.0)
    throw std::invalid_argument(std::string("field must be finite and within +/-1000000: ") + key);
  return value;
}

std::string stringField(const Json& object, const char *key)
{
  if (!object.contains(key) || !object.at(key).is_string() || object.at(key).get<std::string>().empty())
    throw std::invalid_argument(std::string("missing non-empty string field: ") + key);
  if (object.at(key).get_ref<const std::string&>().size() > 128)
    throw std::invalid_argument("Pad names and nets are limited to 128 bytes");
  return object.at(key).get<std::string>();
}

Point point(const Json& value)
{
  if (!value.is_array() || value.size() != 2 || !value[0].is_number() || !value[1].is_number())
    throw std::invalid_argument("point must be [x,y]");
  Point result{value[0].get<double>(), value[1].get<double>()};
  if (!std::isfinite(result[0]) || !std::isfinite(result[1]))
    throw std::invalid_argument("point coordinates must be finite");
  if (std::abs(result[0]) > 1'000'000.0 || std::abs(result[1]) > 1'000'000.0)
    throw std::invalid_argument("point coordinates must be within +/-1000000");
  return result;
}

std::string scadNumber(double value)
{
  std::ostringstream out;
  out << std::fixed << std::setprecision(6) << value;
  return out.str();
}

std::string scadPoint(Point p)
{
  return "[" + scadNumber(p[0]) + "," + scadNumber(p[1]) + "]";
}

bool inBounds(Point p, double radius, double width, double height)
{
  return p[0] - radius >= 0.0 && p[1] - radius >= 0.0 && p[0] + radius <= width &&
         p[1] + radius <= height;
}

// Through cut of a round hole or slot.
std::string cut(const pads::Hole& hole)
{
  const auto axis = hole.axis();
  const std::string cylinder =
    ") cylinder(h=board_thickness+copper_thickness+0.2,d=" + scadNumber(hole.diameter) + ");\n";
  if (axis.first == axis.second)
    return "  translate([" + scadNumber(axis.first[0]) + "," + scadNumber(axis.first[1]) + ",-0.1]" +
           cylinder;
  return "  hull() for(p=[" + scadPoint(axis.first) + "," + scadPoint(axis.second) +
         "]) translate([p[0],p[1],-0.1]" + cylinder;
}

Json layout(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("PCB input must be an object");
  const double width = number(args, "width", 0.0, true);
  const double height = number(args, "height", 0.0, true);
  const double thickness = number(args, "thickness", 1.6);
  const double clearance = number(args, "clearance", 0.2);
  if (width < 1e-6 || height < 1e-6 || thickness < 1e-6 || clearance < 0.0)
    throw std::invalid_argument(
      "board dimensions and thickness must be positive; clearance cannot be negative");
  if (thickness > 1000.0 || width > 1'000'000.0 || height > 1'000'000.0)
    throw std::invalid_argument("board dimensions exceed supported limits");

  const Json empty = Json::array();
  const Json& pads_json = args.contains("pads") ? args.at("pads") : empty;
  const Json& traces_json = args.contains("traces") ? args.at("traces") : empty;
  if (!pads_json.is_array() || !traces_json.is_array())
    throw std::invalid_argument("pads and traces must be arrays");
  if (pads_json.size() > 512 || traces_json.size() > 512)
    throw std::invalid_argument("PCB exceeds supported pad or trace count");

  std::vector<Pad> pads;
  std::vector<Trace> traces;
  std::vector<Copper> copper;
  std::set<std::string> pad_names;
  Json violations = Json::array();
  std::size_t total_segments = 0;

  for (const auto& value : pads_json) {
    if (!value.is_object()) throw std::invalid_argument("each pad must be an object");
    Pad pad{.name = stringField(value, "name"),
            .net = stringField(value, "net"),
            .outline = pads::outline(value)};
    const double drill = number(value, "drill", 0.0);
    if (!pad_names.insert(pad.name).second) throw std::invalid_argument("pad names must be unique");
    if ((value.contains("drill") && drill < 1e-6) ||
        (pad.outline.shapes.empty() && drill >= pad.outline.narrow()))
      throw std::invalid_argument(
        "pad diameter must be positive and drill must be smaller than diameter");
    pad.hole = platedHole(value, pad.outline);
    if (!pads::inBounds(pad.outline, width, height))
      violations.push_back({{"type", "out_of_bounds"}, {"item", pad.name}});
    copper.push_back({.net = pad.net, .parts = copperParts(pad.outline), .label = pad.name});
    pads.push_back(std::move(pad));
  }
  for (std::size_t i = 0; i < traces_json.size(); ++i) {
    const auto& value = traces_json[i];
    if (!value.is_object()) throw std::invalid_argument("each trace must be an object");
    Trace trace{
      .net = stringField(value, "net"), .width = number(value, "width", 0.0, true), .points = {}};
    if (trace.width < 1e-6) throw std::invalid_argument("trace width must be positive");
    if (!value.contains("points") || !value.at("points").is_array() || value.at("points").size() < 2)
      throw std::invalid_argument("trace requires at least two points");
    if (value.at("points").size() > 2049 || total_segments + value.at("points").size() - 1 > 2048)
      throw std::invalid_argument("PCB exceeds supported trace segment count");
    total_segments += value.at("points").size() - 1;
    for (const auto& p : value.at("points")) trace.points.push_back(point(p));
    for (const auto& p : trace.points) {
      if (!inBounds(p, trace.width / 2.0, width, height))
        violations.push_back({{"type", "out_of_bounds"}, {"item", "trace " + std::to_string(i)}});
    }
    Copper shape{.net = trace.net,
                 .parts = {{.edges = {}, .radius = trace.width / 2.0}},
                 .label = "trace " + std::to_string(i)};
    for (std::size_t j = 1; j < trace.points.size(); ++j)
      shape.parts.front().edges.emplace_back(trace.points[j - 1], trace.points[j]);
    copper.push_back(std::move(shape));
    traces.push_back(std::move(trace));
  }

  std::size_t distance_budget = 0;
  std::vector<std::vector<double>> copper_gaps(
    copper.size(), std::vector<double>(copper.size(), std::numeric_limits<double>::infinity()));
  for (std::size_t i = 0; i < copper.size(); ++i) {
    for (std::size_t j = i + 1; j < copper.size(); ++j) {
      const std::size_t work = edgeCount(copper[i].parts) * edgeCount(copper[j].parts);
      if (work > 2'000'000 - distance_budget)
        throw std::invalid_argument("PCB exceeds supported geometric DRC workload");
      distance_budget += work;
      copper_gaps[i][j] = copperGap(copper[i].parts, copper[j].parts);
    }
  }

  for (std::size_t i = 0; i < copper.size(); ++i) {
    for (std::size_t j = i + 1; j < copper.size(); ++j) {
      if (copper[i].net == copper[j].net) continue;
      const double gap = copper_gaps[i][j];
      if (violations.size() >= 4096)
        throw std::invalid_argument("Too many DRC violations. Check dimensions and net assignments");
      if (gap <= 1e-9 || gap + 1e-9 < clearance)
        violations.push_back({{"type", "clearance"},
                              {"a", copper[i].label},
                              {"b", copper[j].label},
                              {"nets", Json::array({copper[i].net, copper[j].net})},
                              {"actual", gap},
                              {"required", clearance}});
    }
  }

  const auto unplated = pads::unplated(args);
  const auto rings = copperRings(args, unplated);
  for (std::size_t h = 0; h < unplated.size(); ++h) {
    const auto& hole = unplated[h];
    const auto axis = hole.axis();
    if (!inBounds(axis.first, hole.diameter / 2, width, height) ||
        !inBounds(axis.second, hole.diameter / 2, width, height))
      violations.push_back({{"type", "out_of_bounds"}, {"item", hole.name}});
    const CopperParts bore{{.edges = {axis}, .radius = hole.diameter / 2}};
    // The pads come first in the copper list. A ring may surround the hole of its net.
    for (std::size_t i = 0; i < copper.size(); ++i) {
      const auto& item = copper[i];
      if (i < pads.size() && std::ranges::contains(rings.around[i], h)) continue;
      const double gap = copperGap(item.parts, bore);
      if (gap + 1e-9 >= clearance) continue;
      if (violations.size() >= 4096)
        throw std::invalid_argument("Too many DRC violations. Check dimensions and net assignments");
      violations.push_back({{"type", "drill_clearance"},
                            {"hole", hole.name},
                            {"item", item.label},
                            {"actual", gap},
                            {"required", clearance}});
    }
  }

  // Build same-net connectivity between pad and trace copper shapes.
  std::vector<std::size_t> parent(copper.size());
  for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = i;
  const auto root = [&parent](std::size_t i) {
    while (parent[i] != i) i = parent[i];
    return i;
  };
  for (std::size_t i = 0; i < copper.size(); ++i) {
    for (std::size_t j = i + 1; j < copper.size(); ++j) {
      // The pads come first in the copper list.
      const double reach = j < pads.size() ? pads::gridGap : 1e-9;
      if (copper[i].net == copper[j].net && copper_gaps[i][j] <= reach) parent[root(i)] = root(j);
    }
  }
  std::map<std::string, std::set<std::size_t>> net_components;
  std::map<std::string, std::vector<std::string>> net_items;
  for (std::size_t i = 0; i < copper.size(); ++i) {
    net_components[copper[i].net].insert(root(i));
    net_items[copper[i].net].push_back(copper[i].label);
  }
  for (const auto& [net, components] : net_components) {
    if (components.size() > 1 && !rings.mechanical.contains(net))
      violations.push_back({{"type", "disconnected_net"}, {"net", net}, {"items", net_items.at(net)}});
  }

  std::ostringstream scad;
  scad << "$fn=48;\nboard_width=" << scadNumber(width) << ";\nboard_height=" << scadNumber(height)
       << ";\nboard_thickness=" << scadNumber(thickness) << ";\ncopper_thickness=0.035;\n";
  scad << "difference() {\n  union() {\n    color([0.08,0.32,0.18]) "
          "cube([board_width,board_height,board_thickness]);\n";
  scad << "    color([0.82,0.55,0.16]) translate([0,0,board_thickness]) "
          "linear_extrude(height=copper_thickness) union() {\n";
  for (const auto& pad : pads) scad << "      " << pads::scad(pad.outline) << "\n";
  for (const auto& trace : traces) {
    for (std::size_t i = 1; i < trace.points.size(); ++i)
      scad << "      hull() { translate(" << scadPoint(trace.points[i - 1])
           << ") circle(d=" << scadNumber(trace.width) << "); translate(" << scadPoint(trace.points[i])
           << ") circle(d=" << scadNumber(trace.width) << "); }\n";
  }
  scad << "    }\n  }\n";
  for (const auto& pad : pads)
    if (pad.hole) scad << cut(*pad.hole);
  for (const auto& hole : unplated) scad << cut(hole);
  scad << "}\n";

  return {
    {"scad", scad.str()},
    {"valid", violations.empty()},
    {"violations", violations},
    {"summary", {{"pads", pads.size()}, {"traces", traces.size()}, {"nets", net_components.size()}}}};
}

}  // namespace

Json pcb(const Json& input)
{
  const auto assembly = input.contains("placements") ? place(input) : Json::object();
  const auto& args = assembly.empty() ? input : assembly.at("board");
  if (!args.contains("layers")) {
    if (args.contains("planes") || args.contains("vias"))
      throw std::invalid_argument("Specify layers for vias or planes");
    for (const auto *group : {"pads", "traces"})
      if (args.contains(group))
        for (const auto& item : args.at(group))
          if (item.contains("layer") && (!item.at("layer").is_number_integer() || item.at("layer") != 1))
            throw std::invalid_argument("Specify layers for non-top copper");
  }
  auto result = args.contains("layers") ? multilayer(args) : layout(args);
  if (args.contains("rules") || args.contains("layers")) {
    const auto report = designRules(args);
    result["rules"] = report.at("rules");
    for (const auto& item : report.at("violations")) result.at("violations").push_back(item);
    result["valid"] = result.at("violations").empty();
  }
  if (!assembly.empty()) {
    auto& violations = result.at("violations");
    for (const auto& violation : assembly.at("violations")) violations.push_back(violation);
    result["valid"] = violations.empty();
    auto& scad = result.at("scad").get_ref<std::string&>();
    scad += '\n';
    if (args.contains("layers")) scad += "translate([0,0,layers*explode_layers]) {\n";
    scad += assembly.at("bodies").get_ref<const std::string&>();
    if (args.contains("layers")) scad += "\n}\n";
    result["bom"] = assembly.at("bom");
    result["expanded"] = args;
  }
  if (args.contains("components")) {
    std::map<std::string, std::string> nets;
    if (args.contains("pads"))
      for (const auto& pad : args.at("pads"))
        nets.emplace(pad.at("name").get<std::string>(), pad.at("net").get<std::string>());
    if (!args.at("components").is_array()) throw std::invalid_argument("components must be an array");
    std::set<std::string> references;
    for (const auto& part : args.at("components")) {
      const auto ref = part.at("name").get<std::string>();
      if (!references.insert(ref).second) throw std::invalid_argument("Duplicate reference: " + ref);
      // Preserve existing two-terminal board data, including non-SPICE net names.
      const auto type = part.value("type", std::string{});
      const Json pins = (type.empty() || type == "R" || type == "C" || type == "I" || type == "V")
                          ? Json::array({part.at("a"), part.at("b")})
                          : device(part).at("pins");
      const auto mapping = part.value("pinMap", Json::array());
      if (part.contains("pinMap") && (!mapping.is_array() || mapping.size() != pins.size()))
        throw std::invalid_argument(ref + ": pinMap needs one pad number per terminal");
      for (std::size_t i = 0; i < pins.size(); ++i) {
        if (!mapping.empty() && (!mapping[i].is_number_integer() || mapping[i] < 1 || mapping[i] > 512))
          throw std::invalid_argument(ref + ": invalid pinMap number");
        const auto pin =
          ref + "." + std::to_string(mapping.empty() ? i + 1 : mapping[i].get<std::size_t>());
        const auto expected = pins[i].get<std::string>();
        if (!nets.contains(pin) || nets.at(pin) != expected) {
          result["valid"] = false;
          result["violations"].push_back(
            {{"type", "pin_net_mismatch"}, {"pin", pin}, {"expected", expected}});
        }
      }
    }
  }
  return result;
}
}  // namespace scadagent
