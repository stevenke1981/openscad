#include "layout.h"

#include "agent.h"
#include "eda/land.h"
#include "electrical/library.h"
#include "footprints/footprints.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <format>
#include <iomanip>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

std::string requiredText(const Json& object, const char *key, const std::string& context)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_string() ||
      object.at(key).get_ref<const std::string&>().empty())
    throw std::invalid_argument(context + ": expected non-empty string '" + key + "'");
  return object.at(key).get<std::string>();
}

std::string canonicalType(const Json& component)
{
  std::string type = requiredText(component, "type", "component");
  for (char& c : type) {
    const auto u = static_cast<unsigned char>(c);
    if (u >= 'a' && u <= 'z') c = static_cast<char>(u - 'a' + 'A');
  }
  return type;
}

double requiredNumber(const Json& object, const char *key, const std::string& context)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_number())
    throw std::invalid_argument(context + ": expected numeric '" + key + "'");
  const double value = object.at(key).get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument(context + ": '" + key + "' must be finite");
  return value;
}

std::vector<std::string> terminalNets(const Json& component)
{
  const auto type = canonicalType(component);
  std::vector<const char *> pins;
  if (type == "R" || type == "C" || type == "L" || type == "V" || type == "I" || type == "D")
    pins = {"a", "b"};
  else if (type == "Q") pins = {"c", "b", "e"};
  else if (type == "M") pins = {"d", "g", "s", "bulk"};
  else if (type == "X") pins = {"plus", "minus", "out"};
  else throw std::invalid_argument("Unsupported component type: " + type);

  std::vector<std::string> nets;
  nets.reserve(pins.size());
  for (const auto *pin : pins) nets.push_back(requiredText(component, pin, "component terminal"));
  return nets;
}

std::vector<std::string> physicalNets(const Json& component, std::size_t padCount)
{
  const auto electricalNets = terminalNets(component);
  std::vector<std::size_t> pinMap;
  if (component.contains("pinMap")) {
    const auto& source = component.at("pinMap");
    if (!source.is_array() || source.size() != electricalNets.size())
      throw std::invalid_argument(requiredText(component, "name", "component") +
                                  ": pinMap needs one pad number per terminal");
    pinMap.reserve(source.size());
    for (const auto& item : source) {
      if (!item.is_number_integer() || item < 1 || item > padCount)
        throw std::invalid_argument(requiredText(component, "name", "component") +
                                    ": pinMap contains a pad outside the selected footprint");
      pinMap.push_back(item.get<std::size_t>());
    }
  } else {
    if (electricalNets.size() != padCount)
      throw std::invalid_argument(requiredText(component, "name", "component") +
                                  ": terminal count does not match footprint; provide pinMap");
    for (std::size_t i = 0; i < electricalNets.size(); ++i) pinMap.push_back(i + 1);
  }

  std::vector<std::string> result(padCount);
  for (std::size_t i = 0; i < electricalNets.size(); ++i) {
    const std::size_t target = pinMap[i] - 1;
    if (!result[target].empty() && result[target] != electricalNets[i])
      throw std::invalid_argument(requiredText(component, "name", "component") +
                                  ": pinMap connects different nets to one physical pad");
    result[target] = electricalNets[i];
  }
  const auto name = requiredText(component, "name", "component");
  for (std::size_t i = 0; i < result.size(); ++i)
    if (result[i].empty()) result[i] = "NC_" + name + "_" + std::to_string(i + 1);
  return result;
}

std::string numberText(double value)
{
  if (!std::isfinite(value)) throw std::invalid_argument("part value must be finite");
  std::ostringstream output;
  output.imbue(std::locale::classic());
  output << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
  return output.str();
}

std::string partValue(const Json& part, const Json& component)
{
  const auto name = requiredText(part, "name", "part");
  if (!part.contains("value")) throw std::invalid_argument("part '" + name + "' requires value");
  const auto& value = part.at("value");
  if (component.contains("value") && component.at("value").is_number()) {
    if (!value.is_number() || value.get<double>() != component.at("value").get<double>())
      throw std::invalid_argument("part/component numeric value mismatch for '" + name + "'");
    return numberText(value.get<double>());
  }
  if (component.contains("model") && component.at("model").is_string()) {
    if (!value.is_string() || value.get<std::string>() != component.at("model").get<std::string>())
      throw std::invalid_argument("part/component model mismatch for '" + name + "'");
    return value.get<std::string>();
  }
  throw std::invalid_argument("part value does not match its electrical component: " + name);
}

void validateIdentifiedItems(Json& board, const char *field)
{
  if (!board.contains(field)) return;
  if (!board.at(field).is_array())
    throw std::invalid_argument(std::string("board.") + field + " must be an array");
  std::set<std::string> ids;
  for (auto& item : board[field]) {
    if (!item.is_object())
      throw std::invalid_argument(std::string("board.") + field + " items must be objects");
    const auto id = requiredText(item, "id", std::string("board.") + field + " item");
    if (!ids.insert(id).second)
      throw std::invalid_argument(std::string("duplicate board.") + field + " id: " + id);
    // Existing placement/DRC helpers use `name` in their diagnostics. Preserve
    // the design id as well so the normalized identity remains available.
    if (!item.contains("name")) item["name"] = id;
  }
}

Json netClassViolations(const Json& design, const Json& board)
{
  Json violations = Json::array();
  if (!design.contains("netClasses")) return violations;
  const auto& classes = design.at("netClasses");
  if (!classes.is_array()) throw std::invalid_argument("design.netClasses must be an array");
  const Json empty = Json::array();
  const Json& traces = board.contains("traces") ? board.at("traces") : empty;

  std::set<std::string> ids;
  for (const auto& netClass : classes) {
    const auto id = requiredText(netClass, "id", "net class");
    if (!ids.insert(id).second) throw std::invalid_argument("duplicate net class id: " + id);
    if (!netClass.contains("minWidth") || !netClass.at("minWidth").is_number())
      throw std::invalid_argument("net class '" + id + "' requires numeric minWidth");
    const double minimum = netClass.at("minWidth").get<double>();
    if (!std::isfinite(minimum) || minimum < 0)
      throw std::invalid_argument("net class '" + id + "' minWidth must be finite and non-negative");
    if (!netClass.contains("nets") || !netClass.at("nets").is_array())
      throw std::invalid_argument("net class '" + id + "' requires a nets array");
    std::set<std::string> members;
    for (const auto& net : netClass.at("nets")) {
      if (!net.is_string() || net.get_ref<const std::string&>().empty())
        throw std::invalid_argument("net class '" + id + "' nets must be non-empty strings");
      if (!members.insert(net.get<std::string>()).second)
        throw std::invalid_argument("net class '" + id + "' contains a duplicate net");
    }
    for (const auto& trace : traces) {
      const auto net = requiredText(trace, "net", "trace");
      if (!members.contains(net)) continue;
      if (!trace.contains("width") || !trace.at("width").is_number())
        throw std::invalid_argument("trace on net '" + net + "' requires numeric width");
      const double width = trace.at("width").get<double>();
      if (!std::isfinite(width) || width < 0)
        throw std::invalid_argument("trace width must be finite and non-negative");
      if (width + 1e-12 < minimum) {
        violations.push_back({{"type", "net_class_min_width"},
                              {"class", id},
                              {"id", trace.value("id", std::string{})},
                              {"net", net},
                              {"actual", width},
                              {"required", minimum}});
      }
    }
  }
  return violations;
}

}  // namespace

std::vector<std::string> landNets(const std::string& name,
                                  const std::map<std::string, std::string>& pins, const Json& land,
                                  Json& violations)
{
  std::set<std::string> ringed;
  for (const auto& hole : land.at("holes"))
    if (hole.contains("number")) ringed.insert(hole.at("number").get<std::string>());
  std::vector<std::string> nets;
  std::set<std::string> covered;
  std::map<std::string, std::string> rings;
  for (const auto& pad : land.at("pads")) {
    const auto number = pad.at("number").get<std::string>();
    const auto pin = pins.find(number);
    covered.insert(number);
    // Pads without a pin are mechanical. Give each its own net, so nothing may touch it. The copper of
    // one ring and its hole belong together, so they share one.
    auto net = pin == pins.end() ? "NC_" + name + "_" + std::to_string(nets.size() + 1) : pin->second;
    if (pin == pins.end() && ringed.contains(number)) net = rings.emplace(number, net).first->second;
    nets.push_back(std::move(net));
  }
  for (const auto& [number, net] : pins)
    if (!net.empty() && !covered.contains(number))
      violations.push_back(
        {{"type", "pin_without_pad"}, {"pin", std::format("{}.{}", name, number)}, {"net", net}});
  return nets;
}

Json layout(const Json& design, const Json& components, const Json& custom)
{
  if (!design.is_object()) throw std::invalid_argument("design must be an object");
  if (!design.contains("board") || !design.at("board").is_object())
    throw std::invalid_argument("design.board must be an object");
  if (!design.contains("parts") || !design.at("parts").is_array())
    throw std::invalid_argument("design.parts must be an array");
  if (!components.is_array()) throw std::invalid_argument("components must be an array");

  std::map<std::string, const Json *> componentByName;
  for (const auto& component : components) {
    const auto name = requiredText(component, "name", "component");
    if (!componentByName.emplace(name, &component).second)
      throw std::invalid_argument("duplicate component reference: " + name);
  }

  std::map<std::string, const Json *> customByName;
  for (const auto& item : custom) customByName.emplace(requiredText(item, "name", "component"), &item);

  std::map<std::string, const Json *> partById;
  std::map<std::string, const Json *> partByName;
  for (const auto& part : design.at("parts")) {
    const auto id = requiredText(part, "id", "part");
    const auto name = requiredText(part, "name", "part");
    (void)requiredText(part, "sheet", "part");
    if (!partById.emplace(id, &part).second) throw std::invalid_argument("duplicate part id: " + id);
    if (!partByName.emplace(name, &part).second)
      throw std::invalid_argument("duplicate part name: " + name);
    if (customByName.contains(name)) continue;
    const auto type = canonicalType(part);
    const auto found = componentByName.find(name);
    if (found == componentByName.end())
      throw std::invalid_argument("part '" + name + "' has no derived electrical component");
    if (canonicalType(*found->second) != type)
      throw std::invalid_argument("part/component type mismatch for '" + name + "'");
    (void)partValue(part, *found->second);
  }
  for (const auto& [name, component] : componentByName) {
    (void)component;
    if (!partByName.contains(name))
      throw std::invalid_argument("component '" + name + "' has no design part");
  }

  Json assembly = design.at("board");
  if (!assembly.contains("placements") || !assembly.at("placements").is_array())
    throw std::invalid_argument("design.board.placements must be an array");
  for (const auto *field : {"traces", "vias", "planes"}) validateIdentifiedItems(assembly, field);
  assembly["components"] = components;

  std::set<std::string> placementIds;
  std::set<std::string> placedParts;
  Json placements = Json::array();
  Json landViolations = Json::array();
  for (const auto& placement : assembly.at("placements")) {
    if (!placement.is_object()) throw std::invalid_argument("board placements must be objects");
    for (const auto& [key, value] : placement.items()) {
      (void)value;
      if (key != "id" && key != "part" && key != "footprint" && key != "x" && key != "y" &&
          key != "rotation" && key != "side" && key != "overhang")
        throw std::invalid_argument("placement has unexpected field: " + key);
    }
    const auto id = requiredText(placement, "id", "placement");
    const auto partId = requiredText(placement, "part", "placement '" + id + "'");
    if (!placementIds.insert(id).second) throw std::invalid_argument("duplicate placement id: " + id);
    if (!placedParts.insert(partId).second)
      throw std::invalid_argument("part is placed more than once: " + partId);
    const auto partFound = partById.find(partId);
    if (partFound == partById.end())
      throw std::invalid_argument("placement references unknown part id: " + partId);
    const Json& part = *partFound->second;
    const auto name = requiredText(part, "name", "part");
    (void)requiredNumber(placement, "x", "placement '" + id + "'");
    (void)requiredNumber(placement, "y", "placement '" + id + "'");
    if (placement.contains("rotation")) {
      const auto angle = requiredNumber(placement, "rotation", "placement '" + id + "'");
      if (angle < 0 || angle >= 360)
        throw std::invalid_argument("placement '" + id + "' rotation must be in [0,360) degrees");
    }
    if (placement.contains("side") && placement.at("side") != "top" && placement.at("side") != "bottom")
      throw std::invalid_argument("placement '" + id + "' side must be top or bottom");
    if (placement.contains("overhang") && !placement.at("overhang").is_boolean())
      throw std::invalid_argument("placement '" + id + "' overhang must be true or false");
    Json converted{{"name", name},
                   {"x", placement.at("x")},
                   {"y", placement.at("y")},
                   {"rotation", placement.value("rotation", Json(0))}};
    for (const auto *key : {"side", "overhang"})
      if (placement.contains(key)) converted[key] = placement.at(key);
    if (part.contains("component")) {
      const auto library = part.at("component").get<std::string>();
      const auto shape = land(electrical::libraryEntry(design, library));
      const auto& footprint = shape.at("name");
      if (placement.contains("footprint") && placement.at("footprint") != footprint)
        throw std::invalid_argument(
          std::format("placement '{}' takes the footprint {} from library component {}", id,
                      footprint.get<std::string>(), library));
      std::map<std::string, std::string> pins;
      if (const auto own = customByName.find(name); own != customByName.end()) {
        for (const auto& pin : own->second->at("pins"))
          pins[pin.at("number").get<std::string>()] = pin.at("net").get<std::string>();
        converted["value"] = own->second->at("value");
        // An open pin may miss in the footprint.
        for (const auto& pin : own->second->at("pins"))
          if (pin.at("noConnect") == true &&
              std::ranges::none_of(
                shape.at("pads"), [&](const Json& pad) { return pad.at("number") == pin.at("number"); }))
            pins.erase(pin.at("number").get<std::string>());
      } else {
        const auto& component = *componentByName.at(name);
        const auto nets = terminalNets(component);
        pins = {{"1", nets.at(0)}, {"2", nets.at(1)}};
        converted["value"] = partValue(part, component);
      }
      converted["footprint"] = footprint;
      converted["nets"] = landNets(name, pins, shape, landViolations);
      converted["land"] = shape;
      placements.push_back(std::move(converted));
      continue;
    }
    const auto componentFound = componentByName.find(name);
    if (componentFound == componentByName.end())
      throw std::invalid_argument("placement part has no component: " + name);
    const auto footprint = requiredText(placement, "footprint", "placement '" + id + "'");
    const Json catalog = footprints(Json{{"id", footprint}}).at("footprints");
    if (catalog.size() != 1)
      throw std::invalid_argument("footprint lookup did not return one definition");
    const auto padCount = catalog.at(0).at("pins").size();
    const auto nets = physicalNets(*componentFound->second, padCount);
    converted["footprint"] = footprint;
    converted["nets"] = nets;
    converted["value"] = partValue(part, *componentFound->second);
    placements.push_back(std::move(converted));
  }
  assembly["placements"] = placements;

  const Json placed = place(assembly);
  Json violations = placed.at("violations");
  for (const auto& violation : landViolations) violations.push_back(violation);
  const Json widthViolations = netClassViolations(design, assembly);
  for (const auto& violation : widthViolations) violations.push_back(violation);
  return {{"assembly", assembly}, {"valid", violations.empty()}, {"violations", std::move(violations)}};
}

}  // namespace scadagent::eda
