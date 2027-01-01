#include "subckt.h"

#include "flatten.h"
#include "../transient/transient.h"
#include "agent.h"

#include <cmath>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

std::string upper(std::string value)
{
  for (char& c : value)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return value;
}

std::string lower(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

constexpr std::size_t kMaxExpanded = 2048;

void push(Json& output, Json item)
{
  if (output.size() >= kMaxExpanded)
    throw std::invalid_argument("expanded SPICE circuit exceeds 2048 components");
  output.push_back(std::move(item));
}

std::vector<std::string> jsonPins(const Json& input, std::size_t expected)
{
  if (!input.is_array() || input.size() != expected)
    throw std::invalid_argument("pins must be an array matching the .SUBCKT port count");
  std::vector<std::string> result;
  for (const auto& pin : input) {
    if (!pin.is_string() || pin.get<std::string>().empty() || pin.get<std::string>().size() > 128)
      throw std::invalid_argument("each pin must be a non-empty string of at most 128 bytes");
    const std::string value = pin.get<std::string>();
    if (value.find_first_of("\r\n") != std::string::npos || value.find('\0') != std::string::npos)
      throw std::invalid_argument("pin names cannot contain control characters");
    result.push_back(value);
  }
  return result;
}

}  // namespace

Json subckt(const Json& args)
{
  if (!args.is_object() || !args.contains("action") || !args["action"].is_string() ||
      !args.contains("text") || !args["text"].is_string())
    throw std::invalid_argument("subckt requires action and raw SPICE text");
  const std::string action = lower(args["action"].get<std::string>());
  const SpiceDeck deck = parseSubcircuits(args["text"].get<std::string>());
  if (action == "inspect") return inspectSubcircuits(deck);
  if (action != "expand" && action != "simulate")
    throw std::invalid_argument("subckt action must be inspect, expand, or simulate");

  Json output = Json::array(), assumptions = Json::array();
  Json subcktNames = Json::array();
  if (action == "expand") {
    if (!args.contains("name") || !args["name"].is_string())
      throw std::invalid_argument("expand requires subcircuit name");
    const std::string key = upper(args["name"].get<std::string>());
    const auto it = deck.definitions.find(key);
    if (it == deck.definitions.end()) throw std::invalid_argument("unknown .SUBCKT '" + key + "'");
    const auto pins = jsonPins(args.value("pins", Json()), it->second.pins.size());
    std::string instance = key;
    if (args.contains("instance")) {
      if (!args["instance"].is_string() || args["instance"].get<std::string>().empty())
        throw std::invalid_argument("instance must be a non-empty string");
      instance = upper(args["instance"].get<std::string>());
    }
    std::map<std::string, double> params;
    if (args.contains("params")) {
      if (!args["params"].is_object()) throw std::invalid_argument("params must be an object");
      for (const auto& [name, value] : args["params"].items()) {
        if (!value.is_number() || !std::isfinite(value.get<double>()))
          throw std::invalid_argument("subcircuit parameter values must be finite numbers");
        if (!params.emplace(upper(name), value.get<double>()).second)
          throw std::invalid_argument("Duplicate parameter override");
      }
    }
    flattenSubcircuit(deck, key, instance, pins, params, output, assumptions);
    return Json{{"subcircuit", lower(key)},
                {"components", std::move(output)},
                {"assumptions", std::move(assumptions)}};
  }

  if (!args.contains("components") || !args["components"].is_array())
    throw std::invalid_argument(
      "simulate requires a components array containing top-level parts and X instances");
  for (std::size_t i = 0; i < args["components"].size(); ++i) {
    const Json& component = args["components"][i];
    if (!component.is_object() || !component.contains("type") || !component["type"].is_string())
      throw std::invalid_argument("top-level components must be objects with a type");
    if (upper(component["type"].get<std::string>()) != "X") {
      push(output, component);
      continue;
    }
    if (!component.contains("subckt") || !component["subckt"].is_string() || !component.contains("pins"))
      throw std::invalid_argument("top-level X component requires subckt and ordered pins");
    const std::string key = upper(component["subckt"].get<std::string>());
    const auto it = deck.definitions.find(key);
    if (it == deck.definitions.end()) throw std::invalid_argument("unknown .SUBCKT '" + key + "'");
    const std::string instance = component.contains("name") && component["name"].is_string()
                                   ? upper(component["name"].get<std::string>())
                                   : "X" + std::to_string(i + 1);
    const auto pins = jsonPins(component["pins"], it->second.pins.size());
    std::map<std::string, double> params;
    if (component.contains("params")) {
      if (!component["params"].is_object()) throw std::invalid_argument("X params must be an object");
      for (const auto& [name, value] : component["params"].items()) {
        if (!value.is_number() || !std::isfinite(value.get<double>()))
          throw std::invalid_argument("X parameter values must be finite numbers");
        if (!params.emplace(upper(name), value.get<double>()).second)
          throw std::invalid_argument("Duplicate parameter override");
      }
    }
    flattenSubcircuit(deck, key, instance, pins, params, output, assumptions);
    subcktNames.push_back(lower(key));
  }
  Json transientArgs = args;
  transientArgs.erase("action");
  transientArgs.erase("text");
  transientArgs["components"] = std::move(output);
  Json result = transient(transientArgs);
  result["subcircuits"] = std::move(subcktNames);
  result["assumptions"] = std::move(assumptions);
  return result;
}

}  // namespace scadagent::eda
