#include "agent.h"
#include "component/component.h"
#include "component/detail.h"
#include "component/sexpr.h"

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

namespace scadagent::component {
namespace {
constexpr int oldestReadable = 20211014;  // KiCad 6. Older files spell overbars differently.

int integer(std::string_view text, const char *what)
{
  int value = 0;
  const auto *first = text.data();
  const auto *last = first + text.size();
  const auto parsed = std::from_chars(first, last, value);
  if (parsed.ec != std::errc{} || parsed.ptr != last || value < 0)
    throw std::invalid_argument(std::string("Invalid ") + what);
  return value;
}

const Node& need(const Node& node, std::string_view head)
{
  if (const auto *child = node.find(head)) return *child;
  throw std::invalid_argument("Missing (" + std::string(head) + ") in (" + node.atom(0) + ")");
}

double angle(const Node& at)
{
  return at.children.size() > 3 ? at.number(3) : 0.0;
}

// Old files write the bare word hide, newer ones (hide yes).
bool hidden(const Node& node)
{
  return detail::hasWord(node, "hide") || detail::flag(node, "hide", false);
}

std::string kindOf(const Node& parent, std::string_view head, const char *fallback)
{
  const auto *list = parent.find(head);
  const auto *type = list ? list->find("type") : nullptr;
  return type ? type->atom(1) : fallback;
}

// Returns null if the document cannot hold this graphic without loss.
Json parseGraphic(const Node& node, std::string_view text, int unit, int style)
{
  const auto& kind = node.atom(0);
  if (detail::hasWord(node, "private")) return nullptr;
  Json extra = Json::array();
  Json graphic{{"kind", kind}, {"unit", unit}, {"style", style}};
  const auto point = [&](std::string_view head, const char *x, const char *y) {
    const auto& at = need(node, head);
    graphic[x] = at.number(1);
    graphic[y] = at.number(2);
  };
  if (kind == "rectangle") {
    point("start", "x1", "y1");
    point("end", "x2", "y2");
    detail::keepUnknown(extra, text, node, {"start", "end", "stroke", "fill"});
  } else if (kind == "circle") {
    point("center", "x", "y");
    graphic["radius"] = need(node, "radius").number(1);
    detail::keepUnknown(extra, text, node, {"center", "radius", "stroke", "fill"});
  } else if (kind == "arc") {
    if (!node.find("mid")) return nullptr;  // KiCad 5 angle form
    point("start", "x1", "y1");
    point("mid", "xm", "ym");
    point("end", "x2", "y2");
    detail::keepUnknown(extra, text, node, {"start", "mid", "end", "stroke", "fill"});
  } else if (kind == "polyline") {
    Json points = Json::array();
    const auto& list = need(node, "pts");
    for (std::size_t i = 1; i < list.children.size(); ++i) {
      const auto& item = list.children[i];
      if (!item.isList("xy")) return nullptr;
      points.push_back({item.number(1), item.number(2)});
    }
    graphic["points"] = std::move(points);
    detail::keepUnknown(extra, text, node, {"pts", "stroke", "fill"});
  } else if (kind == "text") {
    const auto& at = need(node, "at");
    const auto effects = detail::readEffects(node, text, extra, {}, true);
    if (effects.hidden || hidden(node)) return nullptr;
    graphic["text"] = node.atom(1);
    graphic["x"] = at.number(1);
    graphic["y"] = at.number(2);
    graphic["rotation"] = angle(at) / 10;
    graphic["size"] = effects.size;
    detail::keepUnknown(extra, text, node, {"at", "effects", "stroke", "fill"});
  } else {
    return nullptr;
  }
  const auto *stroke = node.find("stroke");
  const auto *width = stroke ? stroke->find("width") : nullptr;
  const auto fill = kindOf(node, "fill", "none");
  if (fill != "none" && fill != "outline" && fill != "background") return nullptr;
  graphic["strokeWidth"] = width ? width->number(1) : 0.0;
  graphic["strokeType"] = kindOf(node, "stroke", "default");
  graphic["fill"] = fill;
  if (stroke) detail::keepUnknown(extra, text, *stroke, {"width", "type"}, "stroke");
  if (const auto *list = node.find("fill")) detail::keepUnknown(extra, text, *list, {"type"}, "fill");
  graphic["extra"] = std::move(extra);
  return graphic;
}

Json parsePin(const Node& node, std::string_view text, int unit, int style)
{
  const auto& at = need(node, "at");
  Json extra = Json::array();
  Json pin{{"type", node.atom(1)},  {"shape", node.atom(2)},
           {"unit", unit},          {"style", style},
           {"x", at.number(1)},     {"y", at.number(2)},
           {"rotation", angle(at)}, {"length", need(node, "length").number(1)},
           {"hidden", hidden(node)}};
  for (const auto& [head, size] : {std::pair{"name", "nameSize"}, std::pair{"number", "numberSize"}}) {
    const auto& label = need(node, head);
    pin[head] = label.atom(1);
    pin[size] = detail::readEffects(label, text, extra, head, true).size;
    detail::keepUnknown(extra, text, label, {"effects"}, head);
  }
  detail::keepUnknown(extra, text, node, {"at", "length", "name", "number", "hide"});
  pin["extra"] = std::move(extra);
  return pin;
}

void parseProperty(const Node& node, std::string_view text, Json& symbol, Json& document)
{
  if (node.children.size() > 1 && node.children[1].kind == Node::Kind::Word &&
      node.atom(1) == "private") {
    symbol["extra"].push_back(detail::source(text, node));
    return;
  }
  const auto& key = node.atom(1);
  const auto& at = need(node, "at");
  Json extra = Json::array();
  const auto effects = detail::readEffects(node, text, extra, {}, true);
  Json property{{"key", key},           {"x", at.number(1)},
                {"y", at.number(2)},    {"rotation", angle(at)},
                {"size", effects.size}, {"hidden", effects.hidden || hidden(node)}};
  detail::keepUnknown(extra, text, node, {"at", "effects", "hide", "id"});
  property["extra"] = std::move(extra);
  if (const auto *field = detail::mainField(key)) document[field] = node.atom(2);
  else property["value"] = node.atom(2);
  symbol["properties"].push_back(std::move(property));
}

// "Name_UNIT_STYLE"
std::pair<int, int> unitOf(std::string_view text, std::string_view name)
{
  if (!text.starts_with(name) || text.size() <= name.size() || text[name.size()] != '_')
    throw std::invalid_argument("Unexpected unit name " + std::string(text));
  text.remove_prefix(name.size() + 1);
  const auto split = text.find('_');
  if (split == std::string_view::npos)
    throw std::invalid_argument("Unexpected unit name " + std::string(text));
  const std::pair unit{integer(text.substr(0, split), "symbol unit"),
                       integer(text.substr(split + 1), "body style")};
  if (unit.first > detail::largestUnit || unit.second > detail::largestUnit)
    throw std::invalid_argument("Symbol unit or body style above 1000");
  return unit;
}

void parseUnit(const Node& node, std::string_view text, std::string_view name, Json& symbol)
{
  const auto [unit, style] = unitOf(node.atom(1), name);
  const auto prefix = "(symbol " + std::to_string(unit) + " " + std::to_string(style);
  bool empty = true;
  for (const auto& item : node.children) {
    if (item.kind != Node::Kind::List) continue;
    empty = false;
    if (item.isList("pin")) {
      symbol["pins"].push_back(parsePin(item, text, unit, style));
      continue;
    }
    auto graphic = parseGraphic(item, text, unit, style);
    if (graphic.is_null()) symbol["extra"].push_back(prefix + " " + detail::source(text, item) + ")");
    else symbol["graphics"].push_back(std::move(graphic));
  }
  if (empty) symbol["extra"].push_back(prefix + ")");  // an empty unit still counts in KiCad
}

Node library(std::string_view text)
{
  auto root = parse(text);
  if (!root.isList("kicad_symbol_lib")) throw std::invalid_argument("Expected a .kicad_sym library");
  return root;
}
}  // namespace

Json symbolNames(std::string_view text)
{
  Json names = Json::array();
  for (const auto& node : library(text).children)
    if (node.isList("symbol")) names.push_back(node.atom(1));
  return names;
}

Json parseSymbol(std::string_view text, std::string_view name)
{
  const auto root = library(text);
  const auto found = std::ranges::find_if(
    root.children, [&](const Node& node) { return node.isList("symbol") && node.atom(1) == name; });
  if (found == root.children.end()) throw std::invalid_argument("No symbol named " + std::string(name));
  const auto& node = *found;
  if (const auto *parent = node.find("extends"))
    throw std::invalid_argument("This symbol extends " + parent->atom(1) +
                                ". Import that symbol instead");

  const auto *header = root.find("version");
  const int version = header ? integer(header->atom(1), "library version") : 0;
  if (version < oldestReadable)
    throw std::invalid_argument("This library is older than KiCad 6. Save it with a newer KiCad first");
  const auto *names = node.find("pin_names");
  const auto *numbers = node.find("pin_numbers");
  const auto *offset = names ? names->find("offset") : nullptr;
  Json symbol{{"version", std::max(version, detail::oldestVersion)},
              {"hidePinNumbers", numbers && hidden(*numbers)},
              {"hidePinNames", names && hidden(*names)},
              {"pinNameOffset", offset ? offset->number(1) : 0.508},
              {"inBom", detail::flag(node, "in_bom", true)},
              {"onBoard", detail::flag(node, "on_board", true)},
              {"excludeFromSim", detail::flag(node, "exclude_from_sim", false)},
              {"pins", Json::array()},
              {"graphics", Json::array()},
              {"properties", Json::array()},
              {"extra", Json::array()}};
  Json document{{"format", "openscad.component/1"},
                {"name", name},
                {"reference", ""},
                {"value", ""},
                {"footprint", ""},
                {"datasheet", ""},
                {"description", ""},
                {"keywords", ""}};
  for (const auto& child : node.children) {
    if (child.isList("property")) parseProperty(child, text, symbol, document);
    else if (child.isList("symbol")) parseUnit(child, text, name, symbol);
  }
  // KiCad 6 and 7 name the description field ki_description.
  auto& properties = symbol["properties"];
  const auto keyed = [&](std::string_view key) {
    return std::ranges::find_if(properties, [&](const Json& item) { return item.at("key").get_ref<const std::string&>() == key; });
  };
  if (const auto old = keyed("ki_description");
      old != properties.end() && keyed("Description") == properties.end()) {
    document["description"] = old->at("value");
    old->erase("value");
    (*old)["key"] = "Description";
  }
  detail::keepUnknown(
    symbol["extra"], text, node,
    {"pin_names", "pin_numbers", "in_bom", "on_board", "exclude_from_sim", "property", "symbol"});
  document["symbol"] = std::move(symbol);
  return document;
}

}  // namespace scadagent::component
