#include "rules.h"
#include "agent.h"
#include "pads/pads.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scadagent {
Json designRules(const Json& board)
{
  Json limits{{"minTrace", 0.15}, {"minDrill", 0.20},   {"minAnnular", 0.10},
              {"minEdge", 0.20},  {"minHoleGap", 0.25}, {"minVia", 0.45}};
  if (board.contains("rules")) {
    const auto& rules = board.at("rules");
    if (!rules.is_object()) throw std::invalid_argument("rules must be an object");
    for (const auto& [key, value] : rules.items()) {
      if (!limits.contains(key) || !value.is_number() || !std::isfinite(value.get<double>()) ||
          value < 0)
        throw std::invalid_argument("Unknown or invalid DRC limit in millimeters: " + key);
      limits[key] = value;
    }
  }
  Json violations = Json::array();
  const auto check = [&](const char *rule, const std::string& item, double actual) {
    const double required = limits.at(rule);
    if (actual + 1e-9 >= required) return;
    if (violations.size() >= 4096) throw std::invalid_argument("Too many manufacturing violations");
    violations.push_back({{"type", rule}, {"item", item}, {"actual", actual}, {"required", required}});
  };
  const double w = board.at("width"), h = board.at("height");
  const auto edge = [&](double x, double y) { return std::min({x, w - x, y, h - y}); };
  struct Hole {
    pads::Segment axis;  // both ends are the centre of a round hole
    double r;
    std::string id;
  };
  std::vector<Hole> holes;
  const auto apart = [](const pads::Segment& a, const pads::Segment& b) {
    if (a.first == a.second && b.first == b.second)
      return std::hypot(b.first[0] - a.first[0], b.first[1] - a.first[1]);
    return segmentDistance(a.first, a.second, b.first, b.second);
  };
  const auto drilled = [&](const pads::Hole& hole, const std::string& id) {
    const auto axis = hole.axis();
    for (const auto& other : holes)
      check("minHoleGap", other.id + " / " + id, apart(other.axis, axis) - other.r - hole.diameter / 2);
    holes.push_back({.axis = axis, .r = hole.diameter / 2, .id = id});
  };
  for (const auto *group : {"pads", "vias", "traces", "planes"}) {
    if (!board.contains(group)) continue;
    std::size_t index = 0;
    for (const auto& item : board.at(group)) {
      const auto id = item.value("name", std::string(group) + "[" + std::to_string(index++) + "]");
      if (std::string_view(group) == "traces") {
        const double width = item.at("width");
        check("minTrace", id, width);
        double gap = std::min(w, h);
        for (const auto& p : item.at("points")) gap = std::min(gap, edge(p.at(0), p.at(1)) - width / 2);
        check("minEdge", id, gap);
      } else if (std::string_view(group) == "planes") {
        check("minEdge", id, item.value("clearance", board.value("clearance", 0.2)));
      } else {
        const double x = item.at("x"), y = item.at("y");
        // Measure the real outline of pads, vias are always round.
        const auto shape = pads::outline(item);
        const double diameter = shape.narrow();
        if (std::string_view(group) == "vias") check("minVia", id, diameter);
        if (shape.shapes.empty()) {
          const auto reach = shape.extent();
          check("minEdge", id,
                std::min({x - reach[0], w - x - reach[0], y - reach[1], h - y - reach[1]}));
        } else {
          // Shapes may reach further to one side of the pad position than to the other.
          double margin = std::min(w, h);
          for (const auto& part : pads::shapes(shape))
            for (const auto& p : part.points) margin = std::min(margin, edge(p[0], p[1]) - part.radius);
          check("minEdge", id, margin);
        }
        const auto hole = pads::hole(item);
        if (!hole) continue;
        check("minDrill", id, hole->diameter);
        check("minAnnular", id,
              shape.shapes.empty() && !hole->slot()
                ? (diameter - hole->diameter) / 2
                : pads::depth(pads::shapes(shape), hole->axis()) - hole->diameter / 2);
        drilled(*hole, id);
      }
    }
  }
  // An unplated hole needs no annular ring, also not inside a copper ring.
  for (const auto& hole : pads::unplated(board)) {
    const auto axis = hole.axis();
    check("minDrill", hole.name, hole.diameter);
    check("minEdge", hole.name,
          std::min(edge(axis.first[0], axis.first[1]), edge(axis.second[0], axis.second[1])) -
            hole.diameter / 2);
    drilled(hole, hole.name);
  }
  return {
    {"valid", violations.empty()}, {"rules", std::move(limits)}, {"violations", std::move(violations)}};
}
}  // namespace scadagent
