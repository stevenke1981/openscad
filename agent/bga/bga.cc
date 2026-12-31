#include "bga.h"

#include "../multilayer/multilayer.h"
#include "agent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

void need(bool ok, const std::string& message)
{
  if (!ok) throw std::invalid_argument(message);
}

double number(const Json& object, const char *key, double fallback, bool required = false)
{
  if (!object.contains(key)) {
    if (required) throw std::invalid_argument(std::string("missing numeric field: ") + key);
    return fallback;
  }
  need(object.at(key).is_number(), std::string(key) + " must be numeric");
  const double value = object.at(key).get<double>();
  need(std::isfinite(value) && std::abs(value) <= 1'000'000,
       std::string(key) + " must be finite and bounded");
  return value;
}

std::string text(const Json& object, const char *key)
{
  need(object.is_object() && object.contains(key) && object.at(key).is_string(),
       std::string("missing string field: ") + key);
  const auto result = object.at(key).get<std::string>();
  need(!result.empty() && result.size() <= 64, std::string(key) + " must contain 1-64 characters");
  return result;
}

int integer(const Json& object, const char *key, int fallback, int low, int high)
{
  if (!object.contains(key)) return fallback;
  need(object.at(key).is_number_integer(), std::string(key) + " must be an integer");
  if (object.at(key).is_number_unsigned()) {
    const auto value = object.at(key).get<std::uint64_t>();
    need(std::cmp_greater_equal(value, low) && std::cmp_less_equal(value, high),
         std::string(key) + " is out of range");
    return static_cast<int>(value);
  }
  const auto value = object.at(key).get<std::int64_t>();
  need(value >= low && value <= high, std::string(key) + " is out of range");
  return static_cast<int>(value);
}

struct Shape {
  std::string net;
  int layer;
  double radius;
  Point a, b;
};

std::string rowName(int row)
{
  std::string result;
  for (int value = row + 1; value > 0; value = (value - 1) / 26)
    result.insert(result.begin(), static_cast<char>('A' + (value - 1) % 26));
  return result;
}

std::vector<Shape> existingShapes(const Json& board, int layers)
{
  std::vector<Shape> result;
  for (const auto& pad : board.value("pads", Json::array())) {
    const std::string net = text(pad, "net");
    const Point at{number(pad, "x", 0, true), number(pad, "y", 0, true)};
    const double radius = number(pad, "diameter", 0, true) / 2;
    const bool through = number(pad, "drill", 0) > 0;
    const int first = through ? 1 : integer(pad, "layer", 1, 1, layers);
    const int last = through ? layers : first;
    for (int layer = first; layer <= last; ++layer)
      result.push_back({.net = net, .layer = layer, .radius = radius, .a = at, .b = at});
  }
  for (const auto& trace : board.value("traces", Json::array())) {
    const int layer = integer(trace, "layer", 1, 1, layers);
    const auto& points = trace.at("points");
    need(points.is_array() && points.size() >= 2 && points.size() <= 4096,
         "board trace needs 2-4096 points");
    for (std::size_t i = 1; i < points.size(); ++i) {
      need(points[i - 1].is_array() && points[i].is_array() && points[i - 1].size() == 2 &&
             points[i].size() == 2,
           "board trace point must be [x,y]");
      result.push_back({.net = text(trace, "net"),
                        .layer = layer,
                        .radius = number(trace, "width", 0, true) / 2,
                        .a = {points[i - 1][0].get<double>(), points[i - 1][1].get<double>()},
                        .b = {points[i][0].get<double>(), points[i][1].get<double>()}});
    }
  }
  for (const auto& via : board.value("vias", Json::array())) {
    const std::string net = text(via, "net");
    const Point at{number(via, "x", 0, true), number(via, "y", 0, true)};
    const int first = integer(via, "fromLayer", 1, 1, layers);
    const int last = integer(via, "toLayer", layers, first, layers);
    for (int layer = first; layer <= last; ++layer)
      result.push_back(
        {.net = net, .layer = layer, .radius = number(via, "diameter", 0, true) / 2, .a = at, .b = at});
  }
  need(result.size() <= 12000, "base board exceeds 12000 copper shapes");
  return result;
}

bool safe(Point a, Point b, int layer, const std::string& net, double radius, double clearance,
          double width, double height, const std::vector<Shape>& shapes)
{
  if (std::min(a[0], b[0]) < radius + clearance - 1e-9 ||
      std::min(a[1], b[1]) < radius + clearance - 1e-9 ||
      std::max(a[0], b[0]) > width - radius - clearance + 1e-9 ||
      std::max(a[1], b[1]) > height - radius - clearance + 1e-9)
    return false;
  for (const auto& shape : shapes)
    if (shape.layer == layer && shape.net != net &&
        segmentDistance(a, b, shape.a, shape.b) + 1e-9 < radius + shape.radius + clearance)
      return false;
  return true;
}

}  // namespace

Json bga(const Json& args)
{
  need(args.is_object(), "bga request must be an object");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    need(std::set<std::string>{"board", "bga", "via", "traceWidth", "escapeRadius", "maxCandidates"}
           .contains(key),
         "unsupported bga request field: " + key);
  }
  need(args.contains("board") && args.at("board").is_object(), "board must be an expanded board");
  need(args.contains("bga") && args.at("bga").is_object(), "bga grid is required");
  need(args.contains("via") && args.at("via").is_object(), "via geometry is required");
  const Json& boardIn = args.at("board");
  need(!boardIn.contains("placements"), "bga requires an expanded board");
  need(boardIn.contains("layers"), "board.layers is required");
  const int layers = integer(boardIn, "layers", 0, 4, 8);
  need(layers % 2 == 0, "bga requires an even 4-8 layer board");
  const double boardWidth = number(boardIn, "width", 0, true);
  const double boardHeight = number(boardIn, "height", 0, true);
  const double clearance = number(boardIn, "clearance", 0.2);
  need(boardWidth > 0 && boardHeight > 0 && clearance >= 0, "board dimensions or clearance are invalid");
  const Json& footprint = args.at("bga");
  const std::string ref = text(footprint, "name");
  need(footprint.contains("origin") && footprint.at("origin").is_array() &&
         footprint.at("origin").size() == 2,
       "bga.origin must be [x,y]");
  need(footprint.contains("rows") && footprint.contains("cols"), "bga.rows and bga.cols are required");
  const Point origin{number(Json{{"v", footprint.at("origin")[0]}}, "v", 0, true),
                     number(Json{{"v", footprint.at("origin")[1]}}, "v", 0, true)};
  const int rows = integer(footprint, "rows", 0, 1, 32), cols = integer(footprint, "cols", 0, 1, 32);
  need(static_cast<std::size_t>(rows) * cols <= 1024, "BGA matrix exceeds 1024 positions");
  const double pitch = number(footprint, "pitch", 0, true);
  const double padDiameter = number(footprint, "padDiameter", 0, true);
  const double viaDiameter = number(args.at("via"), "diameter", 0, true);
  const double viaDrill = number(args.at("via"), "drill", 0, true);
  const double traceWidth = number(args, "traceWidth", 0, true);
  const double radius = number(args, "escapeRadius", pitch * 0.5);
  const int candidates = integer(args, "maxCandidates", 8, 1, 8);
  need(pitch > 0 && padDiameter > 0 && padDiameter < pitch, "BGA pitch/pad geometry invalid");
  need(viaDiameter > viaDrill && viaDrill > 0 && traceWidth > 0 && traceWidth < pitch,
       "via or trace geometry invalid");
  need(radius >= (padDiameter + viaDiameter) / 2 + clearance, "escapeRadius is too short for clearance");
  need(footprint.contains("nets") && footprint.at("nets").is_array() && !footprint.at("nets").empty() &&
         footprint.at("nets").size() <= 1024 &&
         footprint.at("nets").size() <= static_cast<std::size_t>(rows) * cols,
       "bga.nets must map 1..min(rows*cols,1024) pins");

  Json board = boardIn;
  if (!board.contains("pads")) board["pads"] = Json::array();
  if (!board.contains("traces")) board["traces"] = Json::array();
  if (!board.contains("vias")) board["vias"] = Json::array();
  need(board["pads"].is_array() && board["traces"].is_array() && board["vias"].is_array(),
       "board pads, traces, vias must be arrays");
  const auto boardShapes = existingShapes(board, layers);
  std::set<std::string> padNames, itemIds;
  for (const auto& pad : board["pads"]) padNames.insert(text(pad, "name"));
  for (const auto& trace : board["traces"]) itemIds.insert(text(trace, "id"));
  for (const auto& via : board["vias"]) itemIds.insert(text(via, "id"));
  static constexpr std::array<Point, 8> dirs{{{1, 0},
                                              {0.7071067811865476, 0.7071067811865476},
                                              {0, 1},
                                              {-0.7071067811865476, 0.7071067811865476},
                                              {-1, 0},
                                              {-0.7071067811865476, -0.7071067811865476},
                                              {0, -1},
                                              {0.7071067811865476, -0.7071067811865476}}};
  Json madePads = Json::array(), madeTraces = Json::array(), madeVias = Json::array();
  std::set<std::pair<int, int>> mapped;
  std::vector<Shape> shapes = boardShapes;
  for (const auto& pin : footprint.at("nets")) {
    need(pin.is_object() && pin.contains("row") && pin.contains("col") && pin.contains("net"),
         "BGA pin needs row, col, and net");
    const int row = integer(pin, "row", -1, 0, rows - 1), col = integer(pin, "col", -1, 0, cols - 1);
    need(mapped.emplace(row, col).second, "BGA position is mapped more than once");
    const std::string net = text(pin, "net");
    const std::string suffix = rowName(row) + std::to_string(col + 1);
    const std::string name = std::string(ref).append(".").append(suffix);
    const std::string traceId = std::string(ref).append("_dogbone_").append(suffix);
    const std::string via12Id = std::string(ref).append("_mv12_").append(suffix);
    const std::string via23Id = std::string(ref).append("_mv23_").append(suffix);
    need(traceId.size() <= 64 && via12Id.size() <= 64 && via23Id.size() <= 64,
         "BGA reference is too long for generated IDs");
    need(padNames.insert(name).second, "BGA pad name already exists: " + name);
    need(
      itemIds.insert(traceId).second && itemIds.insert(via12Id).second && itemIds.insert(via23Id).second,
      "BGA generated ID collides with existing board item");
    const Point center{origin[0] + col * pitch, origin[1] + row * pitch};
    const Json pad{
      {"name", name}, {"net", net}, {"x", center[0]}, {"y", center[1]}, {"diameter", padDiameter},
      {"layer", 1}};
    bool placed = false;
    const int rotation = (row * cols + col) % static_cast<int>(dirs.size());
    for (int attempt = 0; attempt < candidates && !placed; ++attempt) {
      const auto dir = dirs[static_cast<std::size_t>((rotation + attempt) % dirs.size())];
      const Point viaAt{center[0] + dir[0] * radius, center[1] + dir[1] * radius};
      if (!safe(center, viaAt, 1, net, traceWidth / 2, clearance, boardWidth, boardHeight, shapes))
        continue;
      bool viaOk = true;
      for (int layer = 1; layer <= 3 && viaOk; ++layer)
        viaOk =
          safe(viaAt, viaAt, layer, net, viaDiameter / 2, clearance, boardWidth, boardHeight, shapes);
      if (!viaOk) continue;
      const Json trace{{"id", traceId},
                       {"net", net},
                       {"width", traceWidth},
                       {"layer", 1},
                       {"points", Json::array({{center[0], center[1]}, {viaAt[0], viaAt[1]}})}};
      const Json via12{{"id", via12Id},
                       {"net", net},
                       {"x", viaAt[0]},
                       {"y", viaAt[1]},
                       {"diameter", viaDiameter},
                       {"drill", viaDrill},
                       {"kind", "blind"},
                       {"fromLayer", 1},
                       {"toLayer", 2}};
      const Json via23{{"id", via23Id},
                       {"net", net},
                       {"x", viaAt[0]},
                       {"y", viaAt[1]},
                       {"diameter", viaDiameter},
                       {"drill", viaDrill},
                       {"kind", "buried"},
                       {"fromLayer", 2},
                       {"toLayer", 3}};
      board["pads"].push_back(pad);
      board["traces"].push_back(trace);
      board["vias"].push_back(via12);
      board["vias"].push_back(via23);
      madePads.push_back(pad);
      madeTraces.push_back(trace);
      madeVias.push_back(via12);
      madeVias.push_back(via23);
      shapes.push_back({.net = net, .layer = 1, .radius = padDiameter / 2, .a = center, .b = center});
      shapes.push_back({.net = net, .layer = 1, .radius = traceWidth / 2, .a = center, .b = viaAt});
      shapes.push_back({.net = net, .layer = 1, .radius = viaDiameter / 2, .a = viaAt, .b = viaAt});
      shapes.push_back({.net = net, .layer = 2, .radius = viaDiameter / 2, .a = viaAt, .b = viaAt});
      shapes.push_back({.net = net, .layer = 3, .radius = viaDiameter / 2, .a = viaAt, .b = viaAt});
      placed = true;
    }
    need(placed, "no DRC-safe BGA dogbone site at " + name);
  }
  const Json drc = scadagent::multilayer(board);
  return {{"valid", drc.at("valid")},
          {"violations", drc.at("violations")},
          {"board", board},
          {"pads", madePads},
          {"traces", madeTraces},
          {"vias", madeVias},
          {"summary",
           {{"bga", ref},
            {"mappedPads", madePads.size()},
            {"dogboneTraces", madeTraces.size()},
            {"microvias", madeVias.size()},
            {"escapeLayer", 1},
            {"routeLayer", 3},
            {"candidatesPerPad", candidates}}}};
}

}  // namespace scadagent::eda
