#include "agent.h"
#include <cstddef>
#include "layerchange.h"

#include "../eda/project.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>

namespace scadagent::eda {
namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

void fields(const Json& object, std::initializer_list<std::string_view> allowed, const char *context)
{
  require(object.is_object(), std::string(context) + " must be an object");
  for (const auto& [key, unused] : object.items()) {
    (void)unused;
    require(std::ranges::find(allowed, key) != allowed.end(),
            std::string(context) + " has unsupported field: " + key);
  }
}

std::string token(const Json& object, const char *key)
{
  require(object.contains(key) && object.at(key).is_string(), std::string("requires string ") + key);
  const auto value = object.at(key).get<std::string>();
  require(!value.empty() && value.size() <= 64 &&
            value.find_first_not_of(
              "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos,
          std::string("invalid identifier: ") + key);
  return value;
}

double finite(const Json& value, const char *field, double maximum)
{
  require(value.is_number(), std::string(field) + " must be numeric");
  const double number = value.get<double>();
  require(std::isfinite(number) && number > 0 && number <= maximum,
          std::string(field) + " must be positive, finite, and bounded");
  return number;
}

Json points(const Json& input)
{
  require(input.is_array() && input.size() >= 3 && input.size() <= 256,
          "points must contain 3-256 coordinates around an interior via point");
  for (std::size_t i = 0; i < input.size(); ++i) {
    require(input.at(i).is_array() && input.at(i).size() == 2, "each point must be [x,y]");
    for (const auto& axis : input.at(i)) {
      require(axis.is_number(), "point coordinates must be numeric");
      const double value = axis.get<double>();
      require(std::isfinite(value) && std::abs(value) <= 1'000'000,
              "point coordinates must be finite and bounded");
    }
    if (i > 0) require(input.at(i) != input.at(i - 1), "consecutive route points must differ");
  }
  return input;
}

}  // namespace

Json layerchange(const Json& args)
{
  fields(args,
         {"action", "project", "expectedRevision", "id", "net", "width", "points", "viaIndex", "layer",
          "toLayer", "diameter", "drill", "viaId", "nextId", "kind"},
         "layerchange request");
  require(args.contains("action") && args.at("action").is_string(), "layerchange action is required");
  const auto action = args.at("action").get<std::string>();
  require(action == "preview" || action == "apply", "layerchange action must be preview or apply");
  for (const auto *key : {"project", "expectedRevision", "id", "net", "width", "points", "viaIndex",
                          "layer", "toLayer", "diameter", "drill"})
    require(args.contains(key), std::string("layerchange requires ") + key);
  const auto id = token(args, "id");
  const auto net = token(args, "net");
  require(args.at("expectedRevision").is_number_integer(), "expectedRevision must be an integer");
  const double width = finite(args.at("width"), "width", 1000);
  const Json route = points(args.at("points"));
  require(args.contains("viaIndex") && args.at("viaIndex").is_number_integer(),
          "viaIndex must be an interior point index");
  const auto viaIndex = args.at("viaIndex").get<std::size_t>();
  require(viaIndex > 0 && viaIndex < route.size() - 1, "viaIndex must select an interior point");

  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  require(state.contains("design") && state.at("design").contains("board"), "project has no board");
  const auto& board = state.at("design").at("board");
  require(board.contains("layers") && board.at("layers").is_number_integer() &&
            board.at("layers") >= 2 && board.at("layers") <= 8,
          "layer changes require a 2-8 layer board");
  const auto& layer = args.at("layer");
  const auto& toLayer = args.at("toLayer");
  const auto layerCount = board.at("layers").get<int>();
  require(layer.is_number_integer() && toLayer.is_number_integer() && layer >= 1 && toLayer >= 1 &&
            layer <= layerCount && toLayer <= layerCount && layer != toLayer,
          "layer and toLayer must be distinct valid copper layers");

  const auto traces = board.value("traces", Json::array());
  const auto vias = board.value("vias", Json::array());
  const auto old = std::ranges::find_if(traces, [&](const Json& trace) { return trace.at("id") == id; });
  if (old != traces.end()) require(old->at("net") == net, "trace net does not match requested net");

  const auto viaId = args.contains("viaId") ? token(args, "viaId") : id + "_via";
  const auto nextId = args.contains("nextId") ? token(args, "nextId") : id + "_layer";
  require(nextId != id && viaId != id && viaId != nextId, "trace and via IDs must be distinct");
  for (const auto& trace : traces)
    require(trace.at("id") != nextId && trace.at("id") != viaId,
            "nextId already belongs to another trace: " + nextId);
  for (const auto& via : vias)
    require(via.at("id") != viaId && via.at("id") != nextId && via.at("id") != id,
            "viaId already exists: " + viaId);

  const double diameter = finite(args.at("diameter"), "diameter", 1000);
  const double drill = finite(args.at("drill"), "drill", 1000);
  require(drill < diameter, "via drill must be smaller than diameter");
  const auto& location = route.at(viaIndex);
  Json via{{"id", viaId},         {"net", net},           {"x", location.at(0)},
           {"y", location.at(1)}, {"diameter", diameter}, {"drill", drill}};
  const auto kind = args.value("kind", "through");
  if (kind != "through") {
    const int lo = std::min(layer.get<int>(), toLayer.get<int>());
    const int hi = std::max(layer.get<int>(), toLayer.get<int>());
    const int outer = (lo == 1) + (hi == layerCount);
    require((kind == "blind" && outer == 1) || (kind == "buried" && outer == 0),
            "A blind via needs one outer layer and a buried via needs two internal layers");
    via["kind"] = kind;
    via["fromLayer"] = lo;
    via["toLayer"] = hi;
  }
  Json firstPoints = Json::array(), secondPoints = Json::array();
  for (std::size_t i = 0; i <= viaIndex; ++i) firstPoints.push_back(route.at(i));
  for (std::size_t i = viaIndex; i < route.size(); ++i) secondPoints.push_back(route.at(i));
  Json first{{"id", id}, {"net", net}, {"width", width}, {"layer", layer}, {"points", firstPoints}};
  Json second{
    {"id", nextId}, {"net", net}, {"width", width}, {"layer", toLayer}, {"points", secondPoints}};

  Json changes = Json::array();
  changes.push_back({{"collection", "traces"}, {"id", id}, {"after", first}});
  changes.push_back({{"collection", "traces"}, {"id", nextId}, {"after", second}});
  changes.push_back({{"collection", "vias"}, {"id", viaId}, {"after", via}});
  const auto result = execute({{"action", action},
                               {"project", args.at("project")},
                               {"expectedRevision", args.at("expectedRevision")},
                               {"changes", changes}});
  auto output = result;
  output["changes"] = changes;
  output["via"] = via;
  output["traces"] = Json::array({first, second});
  return output;
}

}  // namespace scadagent::eda
