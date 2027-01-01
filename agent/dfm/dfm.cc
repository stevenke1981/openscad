#include "dfm.h"
#include "agent.h"
#include "eda/project.h"
#include "multilayer/multilayer.h"
#include "multilayer/factory.h"
#include "pads/pads.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace scadagent::eda {
namespace {
struct Hole {
  Point center;
  double radius;
  std::string id;
  int low, high;
};
void expect(bool ok, const char *message)
{
  if (!ok) throw std::invalid_argument(message);
}
double dimension(const Json& n)
{
  expect(n.is_number() && n >= 0 && n <= 1000, "DFM dimension outside 0..1000 mm");
  return n.get<double>();
}
}  // namespace
Json fabricationBoard(const Json& args)
{
  expect(args.contains("project") != args.contains("board"),
         "Provide one PCB project or expanded board");
  auto board =
    args.contains("board")
      ? args.at("board")
      : pcb(
          execute({{"action", "inspect"}, {"project", args.at("project")}}).at("report").at("assembly"))
          .at("expanded");
  expect(board.value("planes", Json::array()).empty(),
         "Use explicit polygon zones instead of full-plane artwork");
  expect(board.value("placements", Json::array()).empty() || board.contains("pads"),
         "Expand PCB placements first or provide a project");
  pads::requireRound(board, "dfm");
  (void)multilayerFiles(board);
  return board;
}
Json dfm(const Json& args)
{
  auto board = fabricationBoard(args);
  const int count = board.at("layers");
  const double w = board.at("width"), h = board.at("height");
  const double thickness = board.value("thickness", 1.6);
  expect(thickness > 0 && thickness <= 100, "Invalid board thickness");
  Json rules{{"minTrackMm", 0.1},    {"minGapMm", 0.1},        {"minDrillMm", 0.15},
             {"minRingMm", 0.075},   {"minEdgeMm", 0.2},       {"minHoleGapMm", 0.15},
             {"minMaskWebMm", 0.08}, {"maxAspect", 10.0},      {"maxBlindAspect", 1.5},
             {"minSilkMm", 0.1},     {"maskClearanceMm", 0.05}};
  if (args.contains("rules")) {
    const auto& supplied = args.at("rules");
    expect(supplied.is_object(), "Expected DFM rules object");
    for (const auto& [key, value] : supplied.items()) {
      expect(rules.contains(key), "Unknown DFM rule");
      rules[key] = dimension(value);
    }
  }
  auto tested = board;
  tested["clearance"] = std::max(board.value("clearance", 0.2), rules.at("minGapMm").get<double>());
  const auto checked = multilayer(tested);
  Json issues = Json::array();
  for (const auto& v : checked.at("violations")) {
    if (v.at("type") == "clearance")
      issues.push_back({{"code", "minGapMm"},
                        {"id", v.at("a").get<std::string>() + "/" + v.at("b").get<std::string>()},
                        {"actualMm", v.at("actual")},
                        {"requiredMm", v.at("required")},
                        {"layer", v.at("layer")}});
    else
      issues.push_back({{"code", "drc." + v.at("type").get<std::string>()},
                        {"id", v.value("item", "board")},
                        {"detail", v}});
  }
  std::size_t checks = 1;
  const auto check = [&](const char *key, const std::string& id, double actual, bool maximum = false) {
    ++checks;
    const double limit = rules.at(key);
    if (maximum ? actual > limit + 1e-10 : actual + 1e-10 < limit) {
      expect(issues.size() < 4096, "Too many DFM issues");
      Json item{{"code", key}, {"id", id}};
      item[maximum ? "actualRatio" : "actualMm"] = actual;
      item[maximum ? "maxRatio" : "requiredMm"] = limit;
      issues.push_back(item);
    }
  };
  auto const edge = [&](const Point& p, double r) {
    return std::min({p[0], w - p[0], p[1], h - p[1]}) - r;
  };
  const auto empty = Json::array();
  std::vector<Hole> holes, openings;
  const double expansion = rules.at("maskClearanceMm");
  for (const bool via : {false, true}) {
    std::size_t index = 0;
    for (const auto& item : board.value(via ? "vias" : "pads", empty)) {
      const auto name =
        via ? item.value("id", "via" + std::to_string(++index)) : item.at("name").get<std::string>();
      const double drill = item.value("drill", 0.), radius = item.at("diameter").get<double>() / 2;
      const Point c{item.at("x"), item.at("y")};
      check("minEdgeMm", name, edge(c, radius));
      const int low = drill > 0 ? item.value("fromLayer", 1) : item.value("layer", 1);
      const int high = drill > 0 ? item.value("toLayer", count) : low;
      if (drill > 0) {
        check("minDrillMm", name, drill);
        check("minRingMm", name, radius - drill / 2);
        check(high - low == count - 1 ? "maxAspect" : "maxBlindAspect", name,
              thickness * (high - low) / ((count - 1) * drill), true);
        holes.push_back({.center = c, .radius = drill / 2, .id = name, .low = low, .high = high});
      }
      if (low == 1 || high == count)
        openings.push_back(
          {.center = c, .radius = radius + expansion, .id = name, .low = low, .high = high});
    }
  }
  expect(openings.size() + holes.size() <= 4096, "Too many mask and drill features");
  const auto spacing = [&](const std::vector<Hole>& items, bool mask) {
    for (std::size_t i = 0; i < items.size(); ++i)
      for (std::size_t j = 0; j < i; ++j) {
        const auto& a = items[i];
        const auto& b = items[j];
        if (mask) {
          if (!(a.low == 1 && b.low == 1) && !(a.high == count && b.high == count)) continue;
        } else if (a.low >= b.high || a.high <= b.low) continue;
        const double gap =
          std::hypot(a.center[0] - b.center[0], a.center[1] - b.center[1]) - a.radius - b.radius;
        check(mask ? "minMaskWebMm" : "minHoleGapMm", a.id + "/" + b.id, gap);
      }
  };
  spacing(holes, false);
  spacing(openings, true);
  for (const auto& trace : board.value("traces", empty)) {
    const auto id = trace.value("id", trace.value("net", "trace"));
    const double width = trace.at("width");
    check("minTrackMm", id, width);
    for (const auto& p : trace.at("points")) check("minEdgeMm", id, edge(p.get<Point>(), width / 2));
  }
  std::size_t silkCount = 0;
  const auto silk = args.value("silk", Json::object());
  const auto strokes = silk.value("strokes", empty);
  expect(strokes.is_array(), "Expected silk strokes array");
  for (const auto& stroke : strokes) {
    const auto side = stroke.at("layer").get<std::string>();
    expect(side == "top" || side == "bottom", "Silk layer must be top or bottom");
    const auto id = "ink" + std::to_string(++silkCount);
    const double width = dimension(stroke.at("widthMm"));
    check("minSilkMm", id, width);
    const auto line = stroke.at("points").get<std::vector<Point>>();
    expect(line.size() >= 2 && line.size() <= 4096, "Invalid silk polyline");
    for (std::size_t i = 1; i < line.size(); ++i) {
      expect(checks + openings.size() <= 4000000, "Too many silk comparisons");
      for (const auto& pad : openings) {
        if (side == "top" ? pad.low != 1 : pad.high != count) continue;
        ++checks;
        if (segmentDistance(line[i - 1], line[i], pad.center, pad.center) < pad.radius + width / 2) {
          expect(issues.size() < 4096, "Too many silk conflicts");
          issues.push_back({{"code", "silkOnOpening"}, {"id", id}, {"pad", pad.id}, {"layer", side}});
        }
      }
    }
  }
  return {{"valid", issues.empty()},
          {"issues", std::move(issues)},
          {"checks", checks},
          {"rules", rules},
          {"board", std::move(board)},
          {"holeCount", holes.size()},
          {"assumption",
           "Aspect ratio uses equally spaced copper layers. Review actual process limits with your "
           "fabricator."}};
}
}  // namespace scadagent::eda
