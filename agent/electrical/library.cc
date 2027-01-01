#include "electrical/library.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
#include "agent.h"
#include "component/component.h"
#include "electrical/model.h"

namespace scadagent::electrical {
namespace {

void require(bool ok, const std::string& what)
{
  if (!ok) throw std::invalid_argument(what);
}

void checkEntry(const Json& entry)
{
  const auto id = entry.at("id").get<std::string>();
  for (const auto& [key, value] : entry.items()) {
    (void)value;
    require(key == "id" || key == "component" || key == "height" || key == "model" || key == "mesh",
            std::format("Library entry '{}' has unexpected field: {}", id, key));
  }
  require(entry.contains("component"), "Library entry '" + id + "' needs a component document");
  if (entry.contains("mesh")) checkMesh(entry.at("mesh"), id);
  if (entry.contains("height")) {
    const auto& height = entry.at("height");
    require(height.is_number() && std::isfinite(height.get<double>()) && height > 0 && height <= 1000,
            "Library entry '" + id + "' height must be in (0,1000] mm");
  }
  const auto& component = entry.at("component");
  const auto report = component::check(component);
  if (report.at("valid") != true) {
    const auto& first = report.at("violations").at(0);
    throw std::invalid_argument("Library component '" + id + "' is invalid at " +
                                first.at("item").get<std::string>() + ": " +
                                first.at("message").get<std::string>());
  }
  const auto pins = componentPins(component);
  require(!pins.empty() && pins.size() <= 512, "Library component '" + id + "' needs 1-512 pins");
  for (const auto& pin : pins) {
    // Pin numbers are part of wire endpoints and net names.
    require(!pin.number.empty() && pin.number.size() <= 32 &&
              std::ranges::all_of(pin.number, [](char c) { return c > ' ' && c < 127; }),
            "Library component '" + id + "' needs printable ASCII pin numbers of 1-32 characters");
  }
  if (entry.contains("model")) checkModel(entry);
}

void checkPart(const Json& design, const Json& part)
{
  const auto name = part.at("name").get<std::string>();
  const auto type = part.at("type").get<std::string>();
  const bool custom = type == "U" || type == "u";
  if (!part.contains("component")) {
    require(!custom, name + ": type U needs component, the id of a library entry");
    require(!part.contains("noConnect") && !part.contains("excludeFromSim"),
            name + ": noConnect and excludeFromSim need type U");
    return;
  }
  require(part.at("component").is_string(), name + ": component must be a library id");
  const auto pins =
    componentPins(libraryEntry(design, part.at("component").get<std::string>()).at("component"));
  const auto known = [&](const std::string& number) {
    return std::ranges::any_of(pins, [&](const Pin& pin) { return pin.number == number; });
  };
  if (!custom) {
    require(pins.size() == 2 && known("1") && known("2"),
            name + ": a component for type " + type + " needs exactly the pins 1 and 2. Use type U");
    require(!part.contains("noConnect") && !part.contains("excludeFromSim"),
            name + ": noConnect and excludeFromSim need type U");
    return;
  }
  if (part.contains("value"))
    require(part.at("value").is_string() && part.at("value").get_ref<const std::string&>().size() <= 128,
            name + ": value of type U must be a text of at most 128 bytes");
  if (part.contains("excludeFromSim"))
    require(part.at("excludeFromSim").is_boolean(), name + ": excludeFromSim must be a boolean");
  if (part.contains("noConnect")) {
    require(part.at("noConnect").is_array(), name + ": noConnect must be an array of pin numbers");
    std::set<std::string> seen;
    for (const auto& number : part.at("noConnect"))
      require(number.is_string() && known(number.get<std::string>()) &&
                seen.insert(number.get<std::string>()).second,
              name + ": noConnect names an unknown or repeated pin: " + number.dump());
  }
}
}  // namespace

void checkMesh(const Json& mesh, const std::string& id)
{
  require(mesh.is_object(), "Library entry '" + id + "' mesh must be an object");
}

const Json& libraryEntry(const Json& design, const std::string& id)
{
  if (design.contains("library"))
    for (const auto& entry : design.at("library"))
      if (entry.at("id") == id) return entry;
  throw std::invalid_argument("Unknown library component: " + id);
}

std::vector<Pin> componentPins(const Json& component)
{
  std::vector<Pin> result;
  std::set<std::string> numbers;
  for (const auto& pin : component.at("symbol").at("pins")) {
    const auto number = pin.at("number").get<std::string>();
    if (numbers.insert(number).second)
      result.push_back({.number = number,
                        .name = pin.at("name").get<std::string>(),
                        .type = pin.at("type").get<std::string>()});
  }
  return result;
}

void checkLibrary(const Json& design)
{
  if (design.contains("library")) {
    const auto& library = design.at("library");
    require(library.is_array() && library.size() <= 256,
            "library must be an array of at most 256 items");
    for (const auto& entry : library) checkEntry(entry);
  }
  if (!design.contains("parts")) return;
  for (const auto& part : design.at("parts")) {
    // Connectivity reports parts without a usable name or type.
    if (part.is_object() && part.contains("name") && part.at("name").is_string() &&
        part.contains("type") && part.at("type").is_string())
      checkPart(design, part);
  }
}

}  // namespace scadagent::electrical
