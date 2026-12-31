#include "escape.h"

#include "../multilayer/multilayer.h"
#include "../agent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <utility>

namespace scadagent::eda {
namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

std::string stringField(const Json& object, const char *key)
{
  require(object.is_object() && object.contains(key) && object.at(key).is_string(),
          std::string("missing string field: ") + key);
  const std::string result = object.at(key).get<std::string>();
  require(!result.empty() && result.size() <= 64, std::string("invalid string field: ") + key);
  return result;
}

double number(const Json& object, const char *key)
{
  require(object.is_object() && object.contains(key) && object.at(key).is_number(),
          std::string("missing numeric field: ") + key);
  const double result = object.at(key).get<double>();
  require(std::isfinite(result) && std::abs(result) <= 1'000'000.0,
          std::string("numeric field is out of range: ") + key);
  return result;
}

int integer(const Json& object, const char *key, int minimum, int maximum)
{
  require(object.is_object() && object.contains(key) && object.at(key).is_number_integer(),
          std::string("missing integer field: ") + key);
  if (object.at(key).is_number_unsigned()) {
    const auto value = object.at(key).get<std::uint64_t>();
    require(std::cmp_greater_equal(value, minimum) && std::cmp_less_equal(value, maximum),
            std::string("integer field is out of range: ") + key);
    return static_cast<int>(value);
  }
  const auto value = object.at(key).get<std::int64_t>();
  require(value >= minimum && value <= maximum, std::string("integer field is out of range: ") + key);
  return static_cast<int>(value);
}

void fields(const Json& object, const std::set<std::string>& allowed, const std::string& label)
{
  require(object.is_object(), label + " must be an object");
  for (const auto& [key, value] : object.items()) {
    (void)value;
    if (!allowed.contains(key))
      throw std::invalid_argument(
        std::string("unexpected ").append(label).append(" field: ").append(key));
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

std::string padName(const std::string& reference, int row, int column)
{
  return reference + "." + rowName(row) + std::to_string(column + 1);
}

Point sideVector(const std::string& side)
{
  if (side == "north") return {0, 1};
  if (side == "east") return {1, 0};
  if (side == "south") return {0, -1};
  if (side == "west") return {-1, 0};
  throw std::invalid_argument("side must be north, east, south or west");
}

std::string nearestSide(int row, int column, int rows, int columns)
{
  const std::array<std::pair<int, std::string>, 4> candidates{
    {{rows - 1 - row, "north"}, {columns - 1 - column, "east"}, {row, "south"}, {column, "west"}}};
  return std::ranges::min_element(candidates, {}, &std::pair<int, std::string>::first)->second;
}

void validateIdentifier(const std::string& value, const std::string& label)
{
  require(!value.empty() && value.size() <= 48, label + " must contain 1-48 characters");
  for (const unsigned char c : value)
    require(
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-',
      label + " must use letters, digits, underscore or hyphen");
}

}  // namespace

Json escape(const Json& args)
{
  fields(args, {"board", "bga", "via", "traceWidth", "escapeLength"}, "escape request");
  require(args.contains("board") && args.at("board").is_object(), "board must be an object");
  require(args.contains("bga") && args.at("bga").is_object(), "bga must be an object");
  require(args.contains("via") && args.at("via").is_object(), "via must be an object");
  fields(args.at("bga"), {"name", "origin", "rows", "cols", "pitch", "padDiameter", "nets"}, "bga");
  fields(args.at("via"), {"diameter", "drill", "layer"}, "via");

  const Json& sourceBoard = args.at("board");
  require(!sourceBoard.contains("placements"), "escape requires an expanded board without placements");
  require(sourceBoard.contains("layers") && sourceBoard.at("layers").is_number_integer(),
          "escape requires a multilayer board");
  const int layers = integer(sourceBoard, "layers", 4, 8);
  require(layers % 2 == 0, "board layers must be even");
  const double boardWidth = number(sourceBoard, "width");
  const double boardHeight = number(sourceBoard, "height");
  require(boardWidth > 0 && boardHeight > 0, "board dimensions must be positive");

  const Json& bga = args.at("bga");
  const std::string reference = stringField(bga, "name");
  validateIdentifier(reference, "bga.name");
  require(bga.contains("origin") && bga.at("origin").is_array() && bga.at("origin").size() == 2,
          "bga.origin must be [x,y]");
  const Point origin{number(Json{{"value", bga.at("origin")[0]}}, "value"),
                     number(Json{{"value", bga.at("origin")[1]}}, "value")};
  const int rows = integer(bga, "rows", 1, 32);
  const int columns = integer(bga, "cols", 1, 32);
  require(static_cast<std::size_t>(rows) * static_cast<std::size_t>(columns) <= 512,
          "BGA grid exceeds 512 positions");
  const double pitch = number(bga, "pitch");
  const double padDiameter = number(bga, "padDiameter");
  const double viaDiameter = number(args.at("via"), "diameter");
  const double drill = number(args.at("via"), "drill");
  const int viaLayer = integer(args.at("via"), "layer", 2, layers - 1);
  const double traceWidth = number(args, "traceWidth");
  const double escapeLength = number(args, "escapeLength");
  require(pitch > 0 && padDiameter > 0 && padDiameter < pitch, "BGA pitch and pad diameter are invalid");
  require(viaDiameter > drill && drill > 0, "via requires 0 < drill < diameter");
  require(traceWidth > 0 && escapeLength > 0, "traceWidth and escapeLength must be positive");
  require(escapeLength >= (padDiameter + viaDiameter) / 2,
          "escapeLength must leave room between pad and via copper");
  require(bga.contains("nets") && bga.at("nets").is_array() && !bga.at("nets").empty() &&
            bga.at("nets").size() <= static_cast<std::size_t>(rows) * static_cast<std::size_t>(columns),
          "bga.nets must map at least one grid position and no more than the grid size");

  Json board = sourceBoard;
  if (!board.contains("pads")) board["pads"] = Json::array();
  if (!board.contains("traces")) board["traces"] = Json::array();
  if (!board.contains("vias")) board["vias"] = Json::array();
  require(board.at("pads").is_array() && board.at("traces").is_array() && board.at("vias").is_array(),
          "board pads, traces and vias must be arrays");
  std::set<std::string> names, traceIds, viaIds;
  for (const auto& pad : board.at("pads"))
    if (pad.contains("name") && pad.at("name").is_string())
      names.insert(pad.at("name").get<std::string>());
  for (const auto& trace : board.at("traces"))
    if (trace.contains("id") && trace.at("id").is_string())
      traceIds.insert(trace.at("id").get<std::string>());
  for (const auto& via : board.at("vias"))
    if (via.contains("id") && via.at("id").is_string()) viaIds.insert(via.at("id").get<std::string>());

  Json newPads = Json::array(), newTraces = Json::array(), newVias = Json::array();
  std::set<std::pair<int, int>> mapped;
  for (const auto& item : bga.at("nets")) {
    fields(item, {"row", "col", "net", "side"}, "BGA net map");
    const int row = integer(item, "row", 0, rows - 1);
    const int column = integer(item, "col", 0, columns - 1);
    require(mapped.emplace(row, column).second, "BGA grid position is mapped more than once");
    const std::string net = stringField(item, "net");
    const std::string pin = padName(reference, row, column);
    require(names.insert(pin).second, "generated BGA pad name already exists: " + pin);
    const std::string direction =
      item.contains("side") ? stringField(item, "side") : nearestSide(row, column, rows, columns);
    const Point vector = sideVector(direction);
    const Point center{origin[0] + static_cast<double>(column) * pitch,
                       origin[1] + static_cast<double>(row) * pitch};
    const Point viaPosition{center[0] + vector[0] * escapeLength, center[1] + vector[1] * escapeLength};
    const std::string traceId = reference + "_esc_" + rowName(row) + std::to_string(column + 1);
    const std::string viaId = reference + "_via_" + rowName(row) + std::to_string(column + 1);
    require(traceIds.insert(traceId).second && traceId.size() <= 64,
            "generated escape trace ID collides or exceeds 64 characters");
    require(viaIds.insert(viaId).second && viaId.size() <= 64,
            "generated escape via ID collides or exceeds 64 characters");
    newPads.push_back({{"name", pin},
                       {"net", net},
                       {"x", center[0]},
                       {"y", center[1]},
                       {"diameter", padDiameter},
                       {"layer", 1}});
    newTraces.push_back(
      {{"id", traceId},
       {"net", net},
       {"width", traceWidth},
       {"layer", 1},
       {"points", Json::array({{center[0], center[1]}, {viaPosition[0], viaPosition[1]}})}});
    newVias.push_back({{"id", viaId},
                       {"net", net},
                       {"x", viaPosition[0]},
                       {"y", viaPosition[1]},
                       {"diameter", viaDiameter},
                       {"drill", drill},
                       {"kind", "blind"},
                       {"fromLayer", 1},
                       {"toLayer", viaLayer}});
  }
  for (const auto& pad : newPads) board["pads"].push_back(pad);
  for (const auto& trace : newTraces) board["traces"].push_back(trace);
  for (const auto& via : newVias) board["vias"].push_back(via);

  require(
    board.at("pads").size() <= 512 && board.at("traces").size() <= 256 && board.at("vias").size() <= 512,
    "escaped board exceeds multilayer item limits");
  std::size_t shapeCount = board.at("traces").size();
  for (const auto& pad : board.at("pads")) {
    const double padDrill =
      pad.contains("drill") && !pad.at("drill").is_null() ? number(pad, "drill") : 0;
    shapeCount += padDrill > 0 ? static_cast<std::size_t>(layers) : 1;
  }
  for (const auto& via : board.at("vias")) {
    const int from = via.value("fromLayer", 1), to = via.value("toLayer", layers);
    require(from >= 1 && to <= layers && from < to, "existing board via has an invalid layer span");
    shapeCount += static_cast<std::size_t>(to - from + 1);
  }
  require(shapeCount <= 1024, "escaped board exceeds 1024 multilayer copper shapes");

  const Json drc = scadagent::multilayer(board);
  return {{"valid", drc.at("valid")},
          {"violations", drc.at("violations")},
          {"board", board},
          {"pads", newPads},
          {"traces", newTraces},
          {"vias", newVias},
          {"summary",
           {{"bga", reference},
            {"escapedPins", newPads.size()},
            {"escapeLayer", 1},
            {"targetLayer", viaLayer},
            {"vias", newVias.size()},
            {"traces", newTraces.size()}}},
          {"scad", drc.at("scad")}};
}

}  // namespace scadagent::eda
