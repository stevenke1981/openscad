#include "eda/project.h"
#include "agent.h"
#include "eda/connectivity.h"
#include "eda/layout.h"
#include "rules/rules.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {
constexpr auto format = "openscad.eda/1";
Json units()
{
  return {{"length", "mm"}, {"angle", "deg"}, {"electrical", "SI"}};
}

void require(bool ok, const std::string& what)
{
  if (!ok) throw std::invalid_argument(what);
}

void checkSchematicPosition(const Json& item, const std::string& context)
{
  const bool hasX = item.contains("x"), hasY = item.contains("y");
  require(hasX == hasY, context + " must provide x and y together");
  if (!hasX) return;
  for (const auto *axis : {"x", "y"}) {
    require(item.at(axis).is_number(), context + " " + axis + " must be numeric");
    const double value = item.at(axis).get<double>();
    require(std::isfinite(value) && std::abs(value) <= 1'000'000.0,
            context + " " + axis + " must be finite and within +/-1000000");
  }
}

void fields(const Json& object, std::initializer_list<std::string_view> names)
{
  require(object.is_object(), "Expected EDA object");
  for (const auto& [key, value] : object.items())
    require(std::ranges::find(names, key) != names.end(), "Unexpected EDA field: " + key);
}

std::string identifier(const Json& item)
{
  const auto id = item.at("id").get<std::string>();
  require(!id.empty() && id.size() <= 64 &&
            id.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
              std::string::npos,
          "Use 1-64 ASCII letters, digits, _ or - for id");
  return id;
}

Json& collection(Json& design, const std::string& key)
{
  const bool physical = key == "placements" || key == "traces" || key == "vias" || key == "planes";
  require(physical || key == "parts" || key == "wires" || key == "sheets" || key == "junctions" ||
            key == "netClasses",
          "Unknown EDA collection: " + key);
  auto& owner = physical ? design.at("board") : design;
  if (!owner.contains(key)) owner[key] = Json::array();
  auto& items = owner.at(key);
  require(items.is_array(), "Expected array: " + key);
  return items;
}

// Changes address stable IDs, never array offsets. A batch is evaluated on a copy.
Json edit(Json& design, const Json& changes)
{
  require(changes.is_array() && !changes.empty() && changes.size() <= 1024,
          "Use 1-1024 changes per routing edit");
  if (changes.size() > 128) {
    for (const auto& change : changes) {
      const auto& key = change.at("collection");
      require(key == "traces" || key == "vias", "Only routing edits may exceed 128 changes");
    }
  }
  Json diff = Json::array();
  std::set<std::string> touched;
  for (const auto& change : changes) {
    fields(change, {"collection", "id", "after"});
    const auto id = identifier(change);
    const auto key = change.at("collection").get<std::string>();
    require(touched.insert(std::string(key).append("/").append(id)).second,
            "Duplicate target in edit: " + id);
    auto next = change.at("after");
    Json before;
    if (key == "references") {
      // PCB back-annotation operates on a placement ID. Net ownership stays in the schematic.
      fields(next, {"name"});
      auto& placements = design.at("board").at("placements");
      const auto placement =
        std::ranges::find_if(placements, [&](const Json& item) { return item.at("id") == id; });
      require(placement != placements.end(), "Missing placement: " + id);
      const auto partId = placement->at("part").get<std::string>();
      require(touched.insert("parts/" + partId).second, "Duplicate back-annotation: " + id);
      auto& parts = design.at("parts");
      const auto part =
        std::ranges::find_if(parts, [&](const Json& item) { return item.at("id") == partId; });
      require(part != parts.end(), "Missing part: " + partId);
      before = {{"name", part->at("name")}};
      part->at("name") = next.at("name");
    } else if (key == "board") {
      require(id == "outline" && next.is_object() && !next.empty(),
              "Use outline for board parameter changes");
      fields(next, {"width", "height", "thickness", "clearance", "layers", "rules"});
      auto& board = design.at("board");
      for (const auto& [field, value] : next.items()) {
        before[field] = board.value(field, Json(nullptr));
        board[field] = value;
      }
    } else {
      auto& items = collection(design, key);
      const auto it = std::ranges::find_if(items, [&](const Json& item) { return item.at("id") == id; });
      if (it != items.end()) before = *it;
      if (next.is_null()) {
        require(it != items.end(), "Cannot delete missing ID: " + id);
        items.erase(it);
      } else {
        require(next.is_object() && identifier(next) == id,
                "Replacement must contain the same id: " + id);
        if (it == items.end()) items.push_back(next);
        else *it = next;
      }
    }
    require(before != next, "Edit has no effect: " + id);
    diff.push_back({{"collection", key}, {"id", id}, {"before", before}, {"after", next}});
  }
  return diff;
}

void checkIds(const Json& design)
{
  fields(design, {"sheets", "parts", "wires", "junctions", "board", "netClasses"});
  const auto check = [](const Json& owner, const char *key) {
    if (!owner.contains(key)) return;
    std::set<std::string> ids;
    const auto& items = owner.at(key);
    require(items.is_array() && items.size() <= 4096, "Expected a bounded array: " + std::string(key));
    for (const auto& item : items)
      require(ids.insert(identifier(item)).second, "Duplicate ID in " + std::string(key));
  };
  for (const auto *name : {"sheets", "parts", "wires", "junctions", "netClasses"}) check(design, name);
  for (const auto& item : design.at("parts")) {
    fields(item, {"id", "name", "sheet", "type", "value", "ac", "phase", "waveform", "x", "y"});
    checkSchematicPosition(item, "part '" + identifier(item) + "'");
  }
  for (const auto& item : design.at("junctions")) {
    fields(item, {"id", "name", "sheet", "x", "y"});
    checkSchematicPosition(item, "junction '" + identifier(item) + "'");
  }
  for (const auto& item : design.at("wires")) fields(item, {"id", "sheet", "from", "to"});
  for (const auto& item : design.at("sheets")) {
    fields(item, {"id", "name", "parent", "ports"});
    if (item.contains("ports"))
      for (const auto& port : item.at("ports")) fields(port, {"id", "name", "parent_port"});
  }
  if (design.contains("netClasses"))
    for (const auto& item : design.at("netClasses")) fields(item, {"id", "nets", "minWidth"});
  if (design.contains("board")) {
    const auto& board = design.at("board");
    fields(board, {"width", "height", "thickness", "clearance", "layers", "rules", "placements",
                   "traces", "vias", "planes"});
    for (const auto *name : {"placements", "traces", "vias", "planes"}) check(board, name);
    if (board.contains("traces"))
      for (const auto& item : board.at("traces"))
        fields(item, {"id", "net", "width", "points", "layer"});
    if (board.contains("planes"))
      for (const auto& item : board.at("planes")) fields(item, {"id", "net", "clearance", "layer"});
    if (board.contains("vias"))
      for (const auto& item : board.at("vias"))
        fields(item, {"id", "net", "diameter", "drill", "x", "y", "kind", "fromLayer", "toLayer"});
  } else require(!design.contains("netClasses"), "Net classes require a board");
}

// Rebuild from a bounded journal. Undo/redo move event references, never duplicate designs.
Json replay(const Json& file)
{
  fields(file, {"format", "units", "id", "revision", "origin", "events"});
  (void)identifier(file);
  require(file.at("format") == format && file.at("units") == units(), "Unsupported EDA format or units");
  const auto& events = file.at("events");
  require(events.is_array() && events.size() <= 256 && file.at("revision").is_number_integer() &&
            file.at("revision") == events.size(),
          "Invalid EDA revision or history exceeds 256 events");
  require(file.dump().size() <= 900uz * 1024,
          "Project exceeds 900 KiB. Start a new project from the current design");
  std::vector<const Json *> active, undone;
  for (const auto& event : events) {
    const auto& action = event.at("action");
    if (action == "apply") {
      fields(event, {"action", "changes"});
      active.push_back(&event.at("changes"));
      undone.clear();
    } else {
      fields(event, {"action"});
      require(action == "undo" || action == "redo", "Unknown history event");
      auto& source = action == "undo" ? active : undone;
      auto& target = action == "undo" ? undone : active;
      require(!source.empty(), "No change to " + action.get<std::string>());
      target.push_back(source.back());
      source.pop_back();
    }
  }
  auto design = file.at("origin");
  checkIds(design);
  for (const auto *changes : active) edit(design, *changes);
  return design;
}
}  // namespace

Json project(const Json& request)
{
  const auto action = request.at("action").get<std::string>();
  if (action == "create") {
    require(!request.contains("project"), "Create takes id and design only");
    Json file{
      {"id", identifier(request)},      {"format", format},       {"revision", 0}, {"units", units()},
      {"origin", request.at("design")}, {"events", Json::array()}};
    return {{"design", replay(file)}, {"project", file}};
  }
  auto file = request.at("project");
  auto design = replay(file);
  Json result;
  if (action == "preview" || action == "apply" || action == "undo" || action == "redo") {
    const auto& base = request.at("expectedRevision");
    require(base.is_number_integer() && base == file.at("revision"),
            "Stale EDA revision. Inspect the latest project and preview again");
    Json event{{"action", action == "preview" ? "apply" : action}};
    if (action == "preview" || action == "apply") {
      event["changes"] = request.at("changes");
      auto proposed = design;
      result["delta"] = edit(proposed, request.at("changes"));
    }
    auto next = file;
    auto& events = next.at("events");
    events.push_back(event);
    next["revision"] = events.size();
    auto proposed = replay(next);
    if (!result.contains("delta")) result["delta"] = Json::diff(design, proposed);
    result["previous"] = inspect(design);
    design = std::move(proposed);
    if (action != "preview") file = std::move(next);
  }
  result["design"] = std::move(design);
  result["project"] = std::move(file);
  return result;
}

Json inspect(const Json& design)
{
  checkIds(design);
  auto report = connectivity(design);
  // An empty sheet is a valid editing base but cannot pass electrical checks.
  if (report.at("components").empty())
    report["erc"] = {{"valid", false}, {"violations", Json::array({Json{{"type", "empty_circuit"}}})}};
  else report["erc"] = erc({{"components", report.at("components")}});
  bool valid = report.at("valid").get<bool>() && report.at("erc").at("valid").get<bool>();
  if (design.contains("board")) {
    std::set<std::string> nets;
    for (const auto& component : report.at("components"))
      for (const auto *pin : {"a", "b"}) nets.insert(component.at(pin).get<std::string>());
    const auto checkNet = [&](const Json& name) {
      require(name.is_string() && nets.contains(name.get<std::string>()),
              "Unknown electrical net: " + name.dump());
    };
    if (design.contains("netClasses"))
      for (const auto& group : design.at("netClasses"))
        for (const auto& net : group.at("nets")) checkNet(net);
    for (const auto *group : {"traces", "planes", "vias"})
      if (design.at("board").contains(group))
        for (const auto& item : design.at("board").at(group)) checkNet(item.at("net"));
    auto placed = layout(design, report.at("components"));
    auto& assembly = placed.at("assembly");
    if (!assembly.contains("rules")) assembly["rules"] = Json::object();
    auto checks = pcb(assembly);
    checks.erase("scad");
    checks.erase("expanded");
    for (const auto& issue : placed.at("violations"))
      if (std::ranges::find(checks.at("violations"), issue) == checks.at("violations").end())
        checks.at("violations").push_back(issue);
    checks["valid"] = checks.at("violations").empty();
    valid = valid && checks.at("valid").get<bool>();
    report["drc"] = std::move(checks);
    report["assembly"] = std::move(assembly);
  }
  report["valid"] = valid;
  return report;
}
}  // namespace scadagent::eda
