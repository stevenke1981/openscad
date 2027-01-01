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
    double x, y, r;
    std::string id;
  };
  std::vector<Hole> holes;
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
        const auto reach = shape.extent();
        if (std::string_view(group) == "vias") check("minVia", id, diameter);
        check("minEdge", id, std::min({x - reach[0], w - x - reach[0], y - reach[1], h - y - reach[1]}));
        const double drill = item.value("drill", 0.0);
        if (drill == 0) continue;
        check("minDrill", id, drill);
        check("minAnnular", id, (diameter - drill) / 2);
        for (const auto& other : holes)
          check("minHoleGap", other.id + " / " + id,
                std::hypot(x - other.x, y - other.y) - other.r - drill / 2);
        holes.push_back({.x = x, .y = y, .r = drill / 2, .id = id});
      }
    }
  }
  for (const auto& hole : pads::unplated(board)) {
    const double x = hole.center[0], y = hole.center[1], r = hole.diameter / 2;
    check("minDrill", hole.name, hole.diameter);
    check("minEdge", hole.name, edge(x, y) - r);
    for (const auto& other : holes)
      check("minHoleGap", other.id + " / " + hole.name,
            std::hypot(x - other.x, y - other.y) - other.r - r);
    holes.push_back({.x = x, .y = y, .r = r, .id = hole.name});
  }
  return {
    {"valid", violations.empty()}, {"rules", std::move(limits)}, {"violations", std::move(violations)}};
}
}  // namespace scadagent
