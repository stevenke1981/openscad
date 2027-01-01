#include "editor.h"

#include "../eda/project.h"
#include "agent.h"
#include "schematic/custom.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace scadagent::eda {
namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

void fields(const Json& object, std::initializer_list<std::string_view> allowed)
{
  require(object.is_object(), "Editor operation must be an object");
  for (const auto& [key, value] : object.items()) {
    (void)value;
    require(std::ranges::find(allowed, key) != allowed.end(), "Unexpected editor field: " + key);
  }
}

std::string textField(const Json& object, const char *key)
{
  require(
    object.contains(key) && object.at(key).is_string() && !object.at(key).get<std::string>().empty(),
    std::string("Expected non-empty editor field: ") + key);
  return object.at(key).get<std::string>();
}

Json positioned(Json items, bool parts)
{
  require(items.is_array(), "Editor layout collections must be arrays");
  for (std::size_t i = 0; i < items.size(); ++i) {
    auto& item = items[i];
    if (item.contains("x") || item.contains("y")) {
      require(item.contains("x") && item.contains("y"), "Layout item must have both x and y");
      item["positionGenerated"] = false;
      continue;
    }
    // Give legacy projects a deterministic starting layout. Use collection
    // order so renaming a reference or a net never moves its symbol.
    const auto row = i / 3;
    const auto column = i % 3;
    if (parts) {
      item["x"] = column == 0 ? 80 : 280;
      item["y"] = row * 240 + (column == 0 ? 120 : column == 1 ? 70 : 170);
    } else {
      item["x"] = column == 1 ? 200 : 170;
      item["y"] = row * 240 + 30 + column * 90;
    }
    item["positionGenerated"] = true;
  }
  return items;
}

Json makeLayout(const Json& design)
{
  Json layout{{"sheets", design.value("sheets", Json::array())},
              {"parts", positioned(design.value("parts", Json::array()), true)},
              {"junctions", positioned(design.value("junctions", Json::array()), false)},
              {"wires", design.value("wires", Json::array())}};
  // Drawings of the custom components, by library id.
  if (design.contains("library"))
    for (const auto& entry : design.at("library"))
      layout["symbols"][entry.at("id").get<std::string>()] =
        custom_symbol::lines(entry.at("component").at("symbol"));
  return layout;
}

Json toChanges(const Json& design, const Json& operations)
{
  require(operations.is_array() && !operations.empty() && operations.size() <= 128,
          "Use 1-128 editor operations");
  Json changes = Json::array();
  for (const auto& operation : operations) {
    require(operation.is_object() && operation.contains("op") && operation.at("op").is_string(),
            "Editor operation requires an op string");
    const std::string op = operation.at("op").get<std::string>();
    if (op == "move") {
      fields(operation, {"op", "collection", "id", "x", "y"});
      const std::string collection = textField(operation, "collection");
      require(collection == "parts" || collection == "junctions", "move supports parts and junctions");
      const std::string id = textField(operation, "id");
      require(operation.contains("x") && operation.at("x").is_number() && operation.contains("y") &&
                operation.at("y").is_number(),
              "move requires numeric x and y");
      const double x = operation.at("x").get<double>(), y = operation.at("y").get<double>();
      require(
        std::isfinite(x) && std::isfinite(y) && std::abs(x) <= 1'000'000.0 && std::abs(y) <= 1'000'000.0,
        "move coordinates must be finite and within +/-1000000");
      const auto& items = design.at(collection);
      const auto found =
        std::ranges::find_if(items, [&](const Json& item) { return item.at("id") == id; });
      require(found != items.end(),
              std::string("Cannot move missing ").append(collection).append(" item: ").append(id));
      Json after = *found;
      after["x"] = x;
      after["y"] = y;
      changes.push_back({{"collection", collection}, {"id", id}, {"after", std::move(after)}});
    } else if (op == "connect") {
      fields(operation, {"op", "id", "sheet", "from", "to"});
      const std::string id = textField(operation, "id");
      Json after{{"id", id},
                 {"sheet", textField(operation, "sheet")},
                 {"from", textField(operation, "from")},
                 {"to", textField(operation, "to")}};
      changes.push_back({{"collection", "wires"}, {"id", id}, {"after", std::move(after)}});
    } else if (op == "delete") {
      fields(operation, {"op", "collection", "id"});
      const std::string collection = textField(operation, "collection");
      require(collection == "parts" || collection == "junctions" || collection == "wires",
              "delete supports parts, junctions, and wires");
      changes.push_back(
        {{"collection", collection}, {"id", textField(operation, "id")}, {"after", nullptr}});
    } else if (op == "put") {
      fields(operation, {"op", "collection", "item"});
      const std::string collection = textField(operation, "collection");
      require(collection == "parts" || collection == "junctions", "put supports parts and junctions");
      const Json& item = operation.at("item");
      require(item.is_object(), "put item must be an object");
      const std::string id = textField(item, "id");
      Json after = item;
      after.erase("positionGenerated");
      changes.push_back({{"collection", collection}, {"id", id}, {"after", std::move(after)}});
    } else throw std::invalid_argument("Unsupported editor operation: " + op);
  }
  return changes;
}

}  // namespace

Json editor(const Json& args)
{
  fields(args, {"action", "project", "expectedRevision", "operations"});
  const std::string action = textField(args, "action");
  require(args.contains("project") && args.at("project").is_object(),
          "editor requires a project object");
  const Json& projectFile = args.at("project");
  const Json state = project(Json{{"action", "inspect"}, {"project", projectFile}});
  if (action == "view") {
    require(args.size() == 2, "view takes only action and project");
    return {{"project", state.at("project")},
            {"layout", makeLayout(state.at("design"))},
            {"changes", Json::array()}};
  }
  require(action == "preview" || action == "apply", "editor action must be view, preview, or apply");
  require(args.contains("expectedRevision") && args.at("expectedRevision").is_number_integer(),
          "editor requires integer expectedRevision");
  require(args.contains("operations"), "editor requires operations");
  const Json changes = toChanges(state.at("design"), args.at("operations"));
  Json result = execute({{"action", action},
                         {"project", projectFile},
                         {"expectedRevision", args.at("expectedRevision")},
                         {"changes", changes}});
  result["changes"] = changes;
  result["layout"] = makeLayout(result.at("design"));
  return result;
}

}  // namespace scadagent::eda
