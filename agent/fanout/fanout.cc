#include "fanout.h"

#include "../multilayer/multilayer.h"
#include "agent.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace scadagent::eda {
namespace {

void need(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

double num(const Json& object, const char *key)
{
  need(object.is_object() && object.contains(key) && object.at(key).is_number(),
       std::string("missing numeric field: ") + key);
  const double value = object.at(key).get<double>();
  need(std::isfinite(value) && std::abs(value) <= 1'000'000.0,
       std::string(key) + " must be finite and bounded");
  return value;
}

int integer(const Json& object, const char *key, int low, int high)
{
  need(object.is_object() && object.contains(key) && object.at(key).is_number_integer(),
       std::string("missing integer field: ") + key);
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

std::string text(const Json& object, const char *key)
{
  need(object.is_object() && object.contains(key) && object.at(key).is_string(),
       std::string("missing string field: ") + key);
  const auto value = object.at(key).get<std::string>();
  need(!value.empty() && value.size() <= 64, std::string(key) + " must contain 1-64 characters");
  return value;
}

void checkFields(const Json& object, const std::set<std::string>& allowed, const std::string& label)
{
  need(object.is_object(), label + " must be an object");
  for (const auto& [key, value] : object.items()) {
    (void)value;
    need(allowed.contains(key), std::string("unexpected ").append(label).append(" field: ").append(key));
  }
}

std::string rowName(int row)
{
  std::string result;
  int value = row + 1;
  while (value > 0) {
    --value;
    result.insert(result.begin(), static_cast<char>('A' + value % 26));
    value /= 26;
  }
  return result;
}

bool hasBlockingViolation(const Json& report)
{
  for (const auto& violation : report.at("violations"))
    if (violation.at("type") != "disconnected_net") return true;
  return false;
}

}  // namespace

Json fanout(const Json& args)
{
  checkFields(args, {"board", "bga", "via", "traceWidth", "escapeRadius", "maxCandidates"},
              "fanout request");
  need(args.contains("board") && args.at("board").is_object(), "board must be an object");
  need(args.contains("bga") && args.at("bga").is_object(), "bga must be an object");
  need(args.contains("via") && args.at("via").is_object(), "via must be an object");
  checkFields(args.at("bga"), {"name", "origin", "rows", "cols", "pitch", "padDiameter", "nets"}, "bga");
  checkFields(args.at("via"), {"diameter", "drill"}, "via");
  const Json& boardInput = args.at("board");
  need(!boardInput.contains("placements"), "fanout requires an expanded board");
  const int layers = integer(boardInput, "layers", 4, 8);
  need(layers % 2 == 0, "fanout requires an even 4-8 layer stack");
  const double boardWidth = num(boardInput, "width"), boardHeight = num(boardInput, "height");
  need(boardWidth > 0 && boardHeight > 0, "board dimensions must be positive");

  const Json& bga = args.at("bga");
  const std::string reference = text(bga, "name");
  need(bga.contains("origin") && bga.at("origin").is_array() && bga.at("origin").size() == 2 &&
         bga.at("origin")[0].is_number() && bga.at("origin")[1].is_number(),
       "bga.origin must be [x,y]");
  const Point origin{bga.at("origin")[0].get<double>(), bga.at("origin")[1].get<double>()};
  need(std::isfinite(origin[0]) && std::isfinite(origin[1]), "BGA origin must be finite");
  const int rows = integer(bga, "rows", 1, 32), cols = integer(bga, "cols", 1, 32);
  need(static_cast<std::size_t>(rows) * static_cast<std::size_t>(cols) <= 512,
       "BGA matrix exceeds 512 positions");
  const double pitch = num(bga, "pitch"), padDiameter = num(bga, "padDiameter");
  const double viaDiameter = num(args.at("via"), "diameter"), viaDrill = num(args.at("via"), "drill");
  const double traceWidth = num(args, "traceWidth");
  const double clearance = boardInput.value("clearance", 0.2);
  const double radius = args.contains("escapeRadius") ? num(args, "escapeRadius") : pitch * 0.5;
  const int maxCandidates = args.contains("maxCandidates") ? integer(args, "maxCandidates", 1, 8) : 8;
  need(pitch > 0 && padDiameter > 0 && padDiameter < pitch, "BGA pitch and pad diameter are invalid");
  need(viaDiameter > viaDrill && viaDrill > 0, "via requires 0 < drill < diameter");
  need(traceWidth > 0 && traceWidth < pitch && radius > 0, "traceWidth or escapeRadius is invalid");
  need(std::isfinite(clearance) && clearance >= 0, "board clearance must be non-negative");
  need(radius + 1e-9 >= (padDiameter + viaDiameter) / 2 + clearance,
       "escapeRadius is too small for pad/via clearance");
  need(bga.contains("nets") && bga.at("nets").is_array() && !bga.at("nets").empty() &&
         bga.at("nets").size() <= static_cast<std::size_t>(rows) * cols,
       "bga.nets must map one or more grid pads");

  Json board = boardInput;
  if (!board.contains("pads")) board["pads"] = Json::array();
  if (!board.contains("traces")) board["traces"] = Json::array();
  if (!board.contains("vias")) board["vias"] = Json::array();
  need(board.at("pads").is_array() && board.at("traces").is_array() && board.at("vias").is_array(),
       "board pads, traces and vias must be arrays");
  std::set<std::string> padNames, traceIds, viaIds;
  for (const auto& pad : board.at("pads"))
    if (pad.contains("name") && pad.at("name").is_string())
      padNames.insert(pad.at("name").get<std::string>());
  for (const auto& trace : board.at("traces"))
    if (trace.contains("id") && trace.at("id").is_string())
      traceIds.insert(trace.at("id").get<std::string>());
  for (const auto& via : board.at("vias"))
    if (via.contains("id") && via.at("id").is_string()) viaIds.insert(via.at("id").get<std::string>());

  const std::array<Point, 8> directions{
    {Point{1, 0}, Point{0, 1}, Point{-1, 0}, Point{0, -1}, Point{0.7071067811865476, 0.7071067811865476},
     Point{-0.7071067811865476, 0.7071067811865476}, Point{-0.7071067811865476, -0.7071067811865476},
     Point{0.7071067811865476, -0.7071067811865476}}};
  Json pads = Json::array(), traces = Json::array(), vias = Json::array();
  std::set<std::pair<int, int>> usedPins;
  const Json initialCheck = scadagent::multilayer(board);
  need(!hasBlockingViolation(initialCheck), "base board has blocking multilayer DRC violations");
  for (const auto& pin : bga.at("nets")) {
    checkFields(pin, {"row", "col", "net"}, "BGA net map");
    const int row = integer(pin, "row", 0, rows - 1), col = integer(pin, "col", 0, cols - 1);
    need(usedPins.emplace(row, col).second, "BGA grid position is mapped more than once");
    const std::string net = text(pin, "net");
    const std::string name = reference + "." + rowName(row) + std::to_string(col + 1);
    need(padNames.insert(name).second, "BGA pad name already exists: " + name);
    const Point center{origin[0] + static_cast<double>(col) * pitch,
                       origin[1] + static_cast<double>(row) * pitch};
    bool placed = false;
    const int rotation = (row * cols + col) % static_cast<int>(directions.size());
    for (int attempt = 0; attempt < maxCandidates && !placed; ++attempt) {
      const Point direction =
        directions[static_cast<std::size_t>((rotation + attempt) % directions.size())];
      const Point at{center[0] + direction[0] * radius, center[1] + direction[1] * radius};
      const std::string suffix = rowName(row) + std::to_string(col + 1);
      const std::string traceId = std::string(reference).append("_fan_").append(suffix);
      const std::string upperId = std::string(reference).append("_mv12_").append(suffix);
      const std::string lowerId = std::string(reference).append("_mv23_").append(suffix);
      need(traceId.size() <= 64 && upperId.size() <= 64 && lowerId.size() <= 64,
           "generated fanout ID exceeds 64 characters");
      need(!traceIds.contains(traceId) && !viaIds.contains(upperId) && !viaIds.contains(lowerId),
           "generated fanout ID collides with existing board item");
      const Json pad{
        {"name", name}, {"net", net}, {"x", center[0]}, {"y", center[1]}, {"diameter", padDiameter},
        {"layer", 1}};
      const Json trace{{"id", traceId},
                       {"net", net},
                       {"width", traceWidth},
                       {"layer", 1},
                       {"points", Json::array({{center[0], center[1]}, {at[0], at[1]}})}};
      const Json upper{{"id", upperId},
                       {"net", net},
                       {"x", at[0]},
                       {"y", at[1]},
                       {"diameter", viaDiameter},
                       {"drill", viaDrill},
                       {"kind", "blind"},
                       {"fromLayer", 1},
                       {"toLayer", 2}};
      const Json lower{{"id", lowerId},
                       {"net", net},
                       {"x", at[0]},
                       {"y", at[1]},
                       {"diameter", viaDiameter},
                       {"drill", viaDrill},
                       {"kind", "buried"},
                       {"fromLayer", 2},
                       {"toLayer", 3}};
      Json trial = board;
      trial["pads"].push_back(pad);
      trial["traces"].push_back(trace);
      trial["vias"].push_back(upper);
      trial["vias"].push_back(lower);
      if (hasBlockingViolation(scadagent::multilayer(trial))) continue;
      board = std::move(trial);
      pads.push_back(pad);
      traces.push_back(trace);
      vias.push_back(upper);
      vias.push_back(lower);
      traceIds.insert(traceId);
      viaIds.insert(upperId);
      viaIds.insert(lowerId);
      placed = true;
    }
    need(placed, "BGA fanout exhausted candidates at " + name + "; no DRC-safe stacked via site");
  }
  const Json finalDrc = scadagent::multilayer(board);
  return {{"valid", finalDrc.at("valid")},
          {"violations", finalDrc.at("violations")},
          {"board", board},
          {"pads", pads},
          {"traces", traces},
          {"vias", vias},
          {"summary",
           {{"bga", reference},
            {"mappedPads", pads.size()},
            {"dogboneTraces", traces.size()},
            {"microviaPairs", pads.size()},
            {"microvias", vias.size()},
            {"escapeLayer", 1},
            {"viaIntermediateLayer", 2},
            {"routeLayer", 3},
            {"candidatesPerPad", maxCandidates}}},
          {"scad", finalDrc.at("scad")}};
}

}  // namespace scadagent::eda
