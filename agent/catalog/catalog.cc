#include "catalog.h"

#include "agent.h"
#include "eda/project.h"
#include "footprints/footprints.h"
#include "models/models.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace scadagent::eda {
namespace {

constexpr std::string_view libraryFormat = "openscad.components/1";
constexpr std::int64_t maxRevision = 1'000'000;
constexpr std::size_t maxItems = 2048;

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

void fields(const Json& object, std::initializer_list<std::string_view> allowed,
            const std::string& context)
{
  require(object.is_object(), context + " must be an object");
  for (const auto& [key, value] : object.items()) {
    (void)value;
    require(std::ranges::find(allowed, key) != allowed.end(),
            std::string(context).append(" has unsupported field: ").append(key));
  }
}

std::string upperAscii(std::string value)
{
  for (char& character : value) {
    const auto byte = static_cast<unsigned char>(character);
    if (byte >= 'a' && byte <= 'z') character = static_cast<char>(byte - 'a' + 'A');
  }
  return value;
}

std::string lowerAscii(std::string value)
{
  for (char& character : value) {
    const auto byte = static_cast<unsigned char>(character);
    if (byte >= 'A' && byte <= 'Z') character = static_cast<char>(byte - 'A' + 'a');
  }
  return value;
}

std::string text(const Json& object, const char *key, const std::string& context)
{
  require(object.contains(key) && object.at(key).is_string(),
          context + " requires string '" + key + "'");
  const auto value = object.at(key).get<std::string>();
  require(!value.empty() && value.size() <= 128, context + "." + key + " must have 1-128 characters");
  return value;
}

bool idToken(const std::string& value)
{
  if (value.empty() || value.size() > 64) return false;
  return value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
         std::string::npos;
}

std::string idField(const Json& object, const char *key, const std::string& context)
{
  const auto value = text(object, key, context);
  require(idToken(value), context + "." + key + " must use ASCII letters, digits, _ or -");
  return value;
}

std::string_view defaultFootprint(const std::string& type)
{
  if (type == "R" || type == "L") return "AXIAL_10";
  if (type == "C") return "CHIP_0805";
  if (type == "V" || type == "I") return "HEADER_2";
  if (type == "D") return "DO_35";
  if (type == "Q" || type == "M") return "TO_92";
  if (type == "X") return "DIP_8";
  throw std::invalid_argument("Unsupported catalog component type: " + type);
}

std::string_view defaultModel(const std::string& type)
{
  if (type == "D") return "DIODE";
  if (type == "Q") return "NPN";
  if (type == "M") return "NMOS";
  if (type == "X") return "OPAMP";
  return {};
}

double defaultValue(const std::string& type)
{
  if (type == "R") return 1000.0;
  if (type == "C") return 1e-7;
  if (type == "L") return 1e-3;
  if (type == "V") return 5.0;
  if (type == "I") return 0.001;
  throw std::invalid_argument("Model device has no numeric default value");
}

Json dummyDevice(const Json& component)
{
  const std::string type = component.at("type").get<std::string>();
  Json device{{"name", "LIB"}, {"type", type}};
  if (type == "Q") {
    device["c"] = "C";
    device["b"] = "B";
    device["e"] = "E";
  } else if (type == "M") {
    device["d"] = "DRAIN";
    device["g"] = "GATE";
    device["s"] = "SOURCE";
    device["bulk"] = "BULK";
  } else if (type == "X") {
    device["plus"] = "PLUS";
    device["minus"] = "MINUS";
    device["out"] = "OUT";
  } else {
    device["a"] = "A";
    device["b"] = "B";
  }
  if (component.contains("model")) device["model"] = component.at("model");
  if (component.contains("value")) device["value"] = component.at("value");
  if (component.contains("pinMap")) device["pinMap"] = component.at("pinMap");
  return device;
}

std::size_t footprintPinCount(const std::string& id)
{
  const auto all = footprints(Json{{"id", id}}).at("footprints");
  require(all.size() == 1, "Footprint lookup did not return a unique definition: " + id);
  return all.at(0).at("pins").size();
}

Json normalizeComponent(const Json& input)
{
  fields(
    input,
    {"id", "name", "type", "value", "symbol", "footprint", "model", "pinMap", "ac", "phase", "waveform"},
    "component template");
  const auto id = idField(input, "id", "component template");
  const auto type = upperAscii(input.contains("type") ? text(input, "type", "component template") : "R");
  require(type == "R" || type == "L" || type == "C" || type == "V" || type == "I" || type == "D" ||
            type == "Q" || type == "M" || type == "X",
          "Unsupported catalog component type: " + type);
  const auto name = input.contains("name") ? text(input, "name", "component template") : id;
  const auto symbol =
    upperAscii(input.contains("symbol") ? text(input, "symbol", "component template") : type);
  require(symbol == type, "Catalog symbol must match the supported schematic symbol type " + type);
  const auto footprint = input.contains("footprint") ? text(input, "footprint", "component template")
                                                     : std::string(defaultFootprint(type));
  const std::size_t padCount = footprintPinCount(footprint);

  const bool modelDevice = type == "D" || type == "Q" || type == "M" || type == "X";
  Json result{{"id", id}, {"name", name}, {"type", type}, {"symbol", symbol}, {"footprint", footprint}};
  if (modelDevice) {
    require(!input.contains("value"), "Model component template must not contain numeric value");
    const auto model = input.contains("model") ? text(input, "model", "component template")
                                               : std::string(defaultModel(type));
    result["model"] = upperAscii(model);
  } else {
    require(!input.contains("model"), "Linear component template must use value, not model");
    if (input.contains("value")) {
      require(input.at("value").is_number(), "component template.value must be numeric");
      const double value = input.at("value").get<double>();
      require(std::isfinite(value), "component template.value must be finite");
      result["value"] = value;
    } else result["value"] = defaultValue(type);
  }

  if (input.contains("pinMap")) result["pinMap"] = input.at("pinMap");
  else {
    const std::size_t electricalCount = type == "Q" ? 3 : type == "M" ? 4 : type == "X" ? 3 : 2;
    if (electricalCount > padCount)
      throw std::invalid_argument("Footprint has fewer pads than the catalog component terminals");
    if (type == "M" && padCount == 3) result["pinMap"] = Json::array({1, 2, 3, 3});
    else if (padCount > electricalCount) {
      Json mapping = Json::array();
      for (std::size_t pin = 1; pin <= electricalCount; ++pin) mapping.push_back(pin);
      result["pinMap"] = std::move(mapping);
    }
  }

  const Json emitted = device(dummyDevice(result));
  const auto pins = emitted.at("pins").size();
  if (result.contains("pinMap")) {
    const auto& map = result.at("pinMap");
    require(map.is_array() && map.size() == pins,
            "component template.pinMap must match electrical terminal count");
    for (const auto& item : map)
      require(item.is_number_integer() && item >= 1 && item <= padCount,
              "component template.pinMap refers to a missing physical pad");
  } else require(padCount == pins, "Component template footprint pin count mismatch; provide pinMap");

  for (const auto *key : {"ac", "phase", "waveform"}) {
    if (!input.contains(key)) continue;
    require(type == "V" || type == "I",
            std::string("component template.") + key + " is only valid for V/I");
    result[key] = input.at(key);
  }
  return result;
}

Json defaultLibrary()
{
  return {{"format", libraryFormat},
          {"revision", 0},
          {"components", Json::array({{{"id", "resistor_1k"},
                                       {"name", "1 kΩ resistor"},
                                       {"type", "R"},
                                       {"value", 1000.0},
                                       {"symbol", "R"},
                                       {"footprint", "AXIAL_10"}}})}};
}

Json normalizeLibrary(const Json& input)
{
  fields(input, {"format", "revision", "components"}, "component library");
  require(input.contains("format") && input.at("format") == Json(libraryFormat),
          "Unsupported component library format");
  require(input.contains("revision") && input.at("revision").is_number_integer(),
          "Component library revision must be an integer");
  const auto revision = input.at("revision").get<std::int64_t>();
  require(revision >= 0 && revision <= maxRevision,
          "Component library revision is outside supported range");
  require(input.contains("components") && input.at("components").is_array(),
          "Component library requires a components array");
  require(input.at("components").size() <= maxItems, "Component library exceeds 2048 records");
  Json components = Json::array();
  std::set<std::string> ids;
  for (const auto& entry : input.at("components")) {
    const auto component = normalizeComponent(entry);
    require(ids.insert(component.at("id").get<std::string>()).second,
            "Duplicate component library ID: " + component.at("id").get<std::string>());
    components.push_back(component);
  }
  return {{"format", libraryFormat}, {"revision", revision}, {"components", std::move(components)}};
}

void checkRevision(const Json& request, const Json& library)
{
  require(request.contains("expectedRevision") && request.at("expectedRevision").is_number_integer() &&
            request.at("expectedRevision") == library.at("revision"),
          "Stale component library revision. Refresh the library before retrying");
}

const Json *findComponent(const Json& library, const std::string& id)
{
  const auto& components = library.at("components");
  const auto found = std::ranges::find_if(
    components, [&](const Json& item) { return item.at("id").get<std::string>() == id; });
  return found == components.end() ? nullptr : &*found;
}

std::string searchText(const Json& component)
{
  std::string result;
  for (const auto *key : {"id", "name", "type", "symbol", "footprint", "model", "value"}) {
    if (!component.contains(key)) continue;
    if (!result.empty()) result.push_back(' ');
    if (component.at(key).is_string()) result += component.at(key).get<std::string>();
    else result += component.at(key).dump();
  }
  return lowerAscii(std::move(result));
}

Json previewChanges(const Json& request, const Json& library, const Json& component)
{
  require(component.at("type") == "R" || component.at("type") == "L" || component.at("type") == "C" ||
            component.at("type") == "V" || component.at("type") == "I",
          "EDA project v1 can instantiate only linear R/L/C/V/I parts");
  require(request.contains("project") && request.at("project").is_object(),
          "instantiate requires an EDA project");
  const auto& partRequest = request.at("part");
  fields(partRequest, {"id", "sheet", "name"}, "instantiate part");
  const auto partId = idField(partRequest, "id", "instantiate part");
  const auto sheet = idField(partRequest, "sheet", "instantiate part");
  const auto name = text(partRequest, "name", "instantiate part");

  const Json& suppliedProject = request.at("project");
  require(suppliedProject.contains("id") && suppliedProject.at("id").is_string() &&
            suppliedProject.contains("origin") && suppliedProject.contains("events") &&
            suppliedProject.contains("revision") && suppliedProject.at("revision").is_number_integer(),
          "instantiate requires a versioned EDA project file");
  const auto current = project({{"action", "inspect"}, {"project", suppliedProject}});
  const auto& design = current.at("design");
  for (const auto& existing : design.at("parts")) {
    require(existing.at("id") != partId, "instantiate would replace existing part ID: " + partId);
    require(existing.at("name") != name, "instantiate would duplicate existing part name: " + name);
  }
  if (request.contains("placement")) {
    require(design.contains("board") && design.at("board").contains("placements"),
            "Cannot instantiate a placement into a project without a board");
    const auto placementId = idField(request.at("placement"), "id", "instantiate placement");
    for (const auto& existing : design.at("board").at("placements"))
      require(existing.at("id") != placementId,
              "instantiate would replace existing placement ID: " + placementId);
  }

  Json part{{"id", partId},
            {"sheet", sheet},
            {"name", name},
            {"type", component.at("type")},
            {"value", component.at("value")}};
  for (const auto *key : {"ac", "phase", "waveform"})
    if (component.contains(key)) part[key] = component.at(key);

  Json changes = Json::array({{{"collection", "parts"}, {"id", partId}, {"after", part}}});
  if (request.contains("placement")) {
    require(component.contains("footprint"), "Cannot place a catalog component without a footprint");
    const auto& placementRequest = request.at("placement");
    fields(placementRequest, {"id", "x", "y", "rotation"}, "instantiate placement");
    const auto placementId = idField(placementRequest, "id", "instantiate placement");
    for (const auto *key : {"x", "y"}) {
      require(placementRequest.contains(key) && placementRequest.at(key).is_number() &&
                std::isfinite(placementRequest.at(key).get<double>()),
              std::string("instantiate placement requires finite ") + key);
    }
    const auto rotation = placementRequest.value("rotation", Json(0));
    require(rotation.is_number_integer() &&
              (rotation == 0 || rotation == 90 || rotation == 180 || rotation == 270),
            "instantiate placement rotation must be 0, 90, 180, or 270");
    Json after{{"id", placementId},
               {"part", partId},
               {"footprint", component.at("footprint")},
               {"x", placementRequest.at("x")},
               {"y", placementRequest.at("y")},
               {"rotation", rotation}};
    changes.push_back({{"collection", "placements"}, {"id", placementId}, {"after", std::move(after)}});
  }

  const Json& projectFile = current.at("project");
  const auto expected = request.value("expectedProjectRevision", projectFile.at("revision"));
  require(expected.is_number_integer() && expected == projectFile.at("revision"),
          "Stale EDA project revision. Inspect the project before instantiating");
  const auto preview = project({{"action", "preview"},
                                {"project", projectFile},
                                {"expectedRevision", expected},
                                {"changes", changes}});
  (void)library;
  return {{"changes", changes}, {"preview", preview}};
}

}  // namespace

Json catalog(const Json& args)
{
  require(args.is_object(), "catalog arguments must be an object");
  const std::string action = args.contains("action") ? text(args, "action", "catalog request") : "list";
  const Json library =
    args.contains("library") ? normalizeLibrary(args.at("library")) : defaultLibrary();

  if (action == "list") {
    fields(args, {"action", "library"}, "catalog list request");
    return {{"library", library}, {"components", library.at("components")}};
  }
  if (action == "search") {
    fields(args, {"action", "library", "query", "type", "footprint", "model"}, "catalog search request");
    std::string query;
    if (args.contains("query")) {
      require(args.at("query").is_string(), "catalog search query must be a string");
      query = lowerAscii(args.at("query").get<std::string>());
    }
    const auto filter = [&](const char *key) -> std::string {
      if (!args.contains(key)) return {};
      require(args.at(key).is_string(), std::string("catalog filter must be a string: ") + key);
      return lowerAscii(args.at(key).get<std::string>());
    };
    const auto type = filter("type"), footprint = filter("footprint"), model = filter("model");
    Json matches = Json::array();
    for (const auto& component : library.at("components")) {
      if (!query.empty() && searchText(component).find(query) == std::string::npos) continue;
      if (!type.empty() && lowerAscii(component.at("type").get<std::string>()) != type) continue;
      if (!footprint.empty() && lowerAscii(component.at("footprint").get<std::string>()) != footprint)
        continue;
      if (!model.empty() && (!component.contains("model") ||
                             lowerAscii(component.at("model").get<std::string>()) != model))
        continue;
      matches.push_back(component);
    }
    return {{"library", library}, {"components", matches}};
  }
  if (action == "upsert") {
    fields(args, {"action", "library", "expectedRevision", "component"}, "catalog upsert request");
    checkRevision(args, library);
    require(library.at("revision").get<std::int64_t>() < maxRevision,
            "Component library revision limit reached");
    const auto component = normalizeComponent(args.at("component"));
    Json next = library;
    auto& items = next.at("components");
    auto const found = std::ranges::find_if(items, [&](const Json& item) {
      return item.at("id").get<std::string>() == component.at("id").get<std::string>();
    });
    if (found != items.end() && *found == component)
      return {{"library", library}, {"component", component}, {"changed", false}};
    if (found == items.end()) {
      require(items.size() < maxItems, "Component library exceeds 2048 records");
      items.push_back(component);
    } else *found = component;
    next["revision"] = library.at("revision").get<std::int64_t>() + 1;
    return {{"library", next}, {"component", component}, {"changed", true}};
  }
  if (action == "remove") {
    fields(args, {"action", "library", "expectedRevision", "id"}, "catalog remove request");
    checkRevision(args, library);
    require(library.at("revision").get<std::int64_t>() < maxRevision,
            "Component library revision limit reached");
    const auto id = idField(args, "id", "catalog remove request");
    Json next = library;
    auto& items = next.at("components");
    const auto found = std::ranges::find_if(
      items, [&](const Json& item) { return item.at("id").get<std::string>() == id; });
    require(found != items.end(), "Unknown component library ID: " + id);
    auto removed = std::move(*found);
    items.erase(found);
    next["revision"] = library.at("revision").get<std::int64_t>() + 1;
    return {{"library", next}, {"removed", std::move(removed)}};
  }
  if (action == "instantiate") {
    fields(args,
           {"action", "library", "expectedRevision", "id", "project", "part", "placement",
            "expectedProjectRevision"},
           "catalog instantiate request");
    if (args.contains("expectedRevision")) checkRevision(args, library);
    const auto id = idField(args, "id", "catalog instantiate request");
    const auto *component = findComponent(library, id);
    require(component != nullptr, "Unknown component library ID: " + id);
    const auto generated = previewChanges(args, library, *component);
    return {{"library", library},
            {"component", *component},
            {"changes", generated.at("changes")},
            {"preview", generated.at("preview")}};
  }
  throw std::invalid_argument(
    "Unknown catalog action. Use list, search, upsert, remove, or instantiate");
}

}  // namespace scadagent::eda
