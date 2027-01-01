#include "dfm.h"
#include "agent.h"
#include "eda/project.h"
#include "multilayer/multilayer.h"
#include "multilayer/factory.h"
#include "pads/pads.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace scadagent::eda {
namespace {
std::vector<pads::Shape> disc(const Point& center, double radius)
{
  std::vector<pads::Shape> result(1);
  result.front().points.push_back(center);
  result.front().radius = radius;
  return result;
}
struct Hole {
  Point center;
  double radius;  // half of the width of a slot
  std::string id;
  int low, high;
  pads::Segment axis{};  // from end to end of a slot, both ends on the centre otherwise
};
// Solder mask opening: the outline of a pad or unplated hole widened by the mask clearance.
struct Opening {
  Point center;
  double radius;  // of a round opening
  std::string id;
  int low, high;
  std::vector<pads::Shape> shapes{};  // set for every other opening
  std::string ring{};                 // unplated hole that this opening belongs to
  std::vector<pads::Shape> copper() const { return shapes.empty() ? disc(center, radius) : shapes; }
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
  (void)multilayerFiles(board);
  return board;
}
namespace {
Json ruleSet(const Json& args)
{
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
  return rules;
}
// Appends the issues of drills, rings, mask, silk and edges. Returns the number of holes.
std::size_t geometry(const Json& board, const Json& args, const Json& rules, Json& issues,
                     std::size_t& checks)
{
  const int count = board.at("layers");
  const double w = board.at("width"), h = board.at("height");
  const double thickness = board.value("thickness", 1.6);
  expect(thickness > 0 && thickness <= 100, "Invalid board thickness");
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
  const auto nearestEdge = [&](const std::vector<pads::Shape>& copper) {
    double result = std::numeric_limits<double>::infinity();
    for (const auto& shape : copper)
      for (const auto& p : shape.points) result = std::min(result, edge(p, shape.radius));
    return result;
  };
  const auto widened = [](std::vector<pads::Shape> copper, double grow) {
    for (auto& shape : copper) shape.radius += grow;
    return copper;
  };
  const auto empty = Json::array();
  std::vector<Hole> holes;
  std::vector<Opening> openings;
  const double expansion = rules.at("maskClearanceMm");
  const auto unplated = pads::unplated(board);
  for (const bool via : {false, true}) {
    std::size_t index = 0;
    for (const auto& item : board.value(via ? "vias" : "pads", empty)) {
      const auto name =
        via ? item.value("id", "via" + std::to_string(++index)) : item.at("name").get<std::string>();
      const double drill = item.value("drill", 0.), radius = item.at("diameter").get<double>() / 2;
      const Point c{item.at("x"), item.at("y")};
      // Vias and plain discs need their radius only.
      std::vector<pads::Shape> copper;
      if (!via) {
        const auto outline = pads::outline(item);
        if (!outline.round()) copper = pads::shapes(outline);
      }
      check("minEdgeMm", name, copper.empty() ? edge(c, radius) : nearestEdge(copper));
      const int low = drill > 0 ? item.value("fromLayer", 1) : item.value("layer", 1);
      const int high = drill > 0 ? item.value("toLayer", count) : low;
      if (drill > 0) {
        const auto slot = via ? std::nullopt : pads::hole(item);
        const auto axis = slot ? slot->axis() : pads::Segment{c, c};
        check("minDrillMm", name, drill);
        if (copper.empty() && !(slot && slot->slot())) check("minRingMm", name, radius - drill / 2);
        else {
          // Never more than the real ring: a hole across two shapes counts its depth in one of them.
          const auto around = copper.empty() ? disc(c, radius) : copper;
          check("minRingMm", name, pads::depth(around, axis) - drill / 2);
        }
        check(high - low == count - 1 ? "maxAspect" : "maxBlindAspect", name,
              thickness * (high - low) / ((count - 1) * drill), true);
        holes.push_back(
          {.center = c, .radius = drill / 2, .id = name, .low = low, .high = high, .axis = axis});
      }
      std::string ring;
      if (!via && drill == 0)
        for (const auto& hole : unplated) {
          if (hole.net.empty() || hole.net != item.value("net", std::string{}) ||
              std::hypot(hole.center[0] - c[0], hole.center[1] - c[1]) > 1e-6)
            continue;
          ring = hole.name;
          const auto around = copper.empty() ? disc(c, radius) : copper;
          check("minRingMm", name + "/" + hole.name,
                pads::depth(around, hole.axis()) - hole.diameter / 2);
        }
      if (low == 1 || high == count)
        openings.push_back({.center = c,
                            .radius = radius + expansion,
                            .id = name,
                            .low = low,
                            .high = high,
                            .shapes = widened(copper, expansion),
                            .ring = ring});
    }
  }
  for (const auto& hole : unplated) {
    const std::vector<pads::Shape> bore{pads::bore(hole)};
    check("minDrillMm", hole.name, hole.diameter);
    check("minEdgeMm", hole.name, nearestEdge(bore));
    holes.push_back({.center = hole.center,
                     .radius = hole.diameter / 2,
                     .id = hole.name,
                     .low = 1,
                     .high = count,
                     .axis = hole.axis()});
    openings.push_back({.center = hole.center,
                        .radius = hole.diameter / 2 + expansion,
                        .id = hole.name,
                        .low = 1,
                        .high = count,
                        .shapes = hole.slot() ? widened(bore, expansion) : std::vector<pads::Shape>{},
                        .ring = hole.name});
  }
  expect(openings.size() + holes.size() <= 4096, "Too many mask and drill features");
  const auto apart = [](const Point& a, const Point& b) { return std::hypot(a[0] - b[0], a[1] - b[1]); };
  for (std::size_t i = 0; i < holes.size(); ++i)
    for (std::size_t j = 0; j < i; ++j) {
      const auto& a = holes[i];
      const auto& b = holes[j];
      if (a.low >= b.high || a.high <= b.low) continue;
      const bool round = a.axis.first == a.axis.second && b.axis.first == b.axis.second;
      const double between =
        round ? apart(a.center, b.center)
              : segmentDistance(a.axis.first, a.axis.second, b.axis.first, b.axis.second);
      check("minHoleGapMm", a.id + "/" + b.id, between - a.radius - b.radius);
    }
  for (std::size_t i = 0; i < openings.size(); ++i)
    for (std::size_t j = 0; j < i; ++j) {
      const auto& a = openings[i];
      const auto& b = openings[j];
      if (!(a.low == 1 && b.low == 1) && !(a.high == count && b.high == count)) continue;
      // The opening of an unplated hole lies inside the opening of its own ring.
      if (!a.ring.empty() && a.ring == b.ring) continue;
      const double gap = a.shapes.empty() && b.shapes.empty()
                           ? apart(a.center, b.center) - a.radius - b.radius
                           : pads::gap(a.copper(), b.copper());
      check("minMaskWebMm", a.id + "/" + b.id, gap);
    }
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
        bool crosses =
          segmentDistance(line[i - 1], line[i], pad.center, pad.center) < pad.radius + width / 2;
        if (!pad.shapes.empty()) {
          auto stroke = disc(line[i - 1], width / 2);
          stroke.front().points.push_back(line[i]);
          crosses = pads::gap(stroke, pad.shapes) < 0;
        }
        if (crosses) {
          expect(issues.size() < 4096, "Too many silk conflicts");
          issues.push_back({{"code", "silkOnOpening"}, {"id", id}, {"pad", pad.id}, {"layer", side}});
        }
      }
    }
  }
  return holes.size();
}
}  // namespace
Json dfmGeometry(const Json& board, const Json& args)
{
  const Json rules = ruleSet(args);
  Json issues = Json::array();
  std::size_t checks = 0;
  const auto holes = geometry(board, args, rules, issues, checks);
  return {{"issues", std::move(issues)}, {"checks", checks}, {"holeCount", holes}, {"rules", rules}};
}
Json dfm(const Json& args)
{
  auto board = fabricationBoard(args);
  const double thickness = board.value("thickness", 1.6);
  expect(thickness > 0 && thickness <= 100, "Invalid board thickness");
  const Json rules = ruleSet(args);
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
  const auto holes = geometry(board, args, rules, issues, checks);
  return {{"valid", issues.empty()},
          {"issues", std::move(issues)},
          {"checks", checks},
          {"rules", rules},
          {"board", std::move(board)},
          {"holeCount", holes},
          {"assumption",
           "Aspect ratio uses equally spaced copper layers. Review actual process limits with your "
           "fabricator."}};
}
}  // namespace scadagent::eda
