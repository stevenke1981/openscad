#include "agent.h"
#include "component/component.h"
#include "component/detail.h"
#include "component/sexpr.h"

#include <algorithm>
#include <cstddef>
#include <initializer_list>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace scadagent::component {
namespace {
using detail::numberField;
using detail::textField;
constexpr int oldestVersion = 20240108;  // KiCad 8

const Node& need(const Node& node, std::string_view head)
{
  if (const auto *child = node.find(head)) return *child;
  throw std::invalid_argument("Missing (" + std::string(head) + ") in (" + node.atom(0) + ")");
}
std::string textOf(const Node& root, std::string_view head, const char *fallback)
{
  const auto *node = root.find(head);
  return node ? node->atom(1) : fallback;
}
double angle(const Node& at)
{
  return at.children.size() > 3 ? at.number(3) : 0.0;
}
bool hidden(const Node& node)
{
  return detail::hasWord(node, "hide") || detail::flag(node, "hide", false);
}

// One layer without the knockout attribute
bool plainLayer(const Node& node)
{
  const auto *layer = node.find("layer");
  return layer && layer->children.size() == 2;
}
// Older files put `unlocked` into the position
bool plainPosition(const Node& node)
{
  const auto *at = node.find("at");
  return at && (at->children.size() == 3 || at->children.size() == 4) &&
         std::ranges::all_of(at->children, [](const Node& c) { return c.kind == Node::Kind::Word; }) &&
         at->children.back().text != "unlocked";
}

// Each parser returns null if the document cannot hold the item without loss.
Json parseProperty(const Node& node, std::string_view text, const char *key, const std::string& value)
{
  if (!plainLayer(node) || !plainPosition(node)) return nullptr;
  const auto& at = *node.find("at");
  Json extra = Json::array();
  const auto effects = detail::readEffects(node, text, extra);
  detail::keepUnknown(extra, text, node, {"at", "layer", "effects", "hide"});
  return {{"key", key},
          {"value", value},
          {"x", at.number(1)},
          {"y", at.number(2)},
          {"rotation", angle(at)},
          {"layer", node.find("layer")->atom(1)},
          {"size", effects.size},
          {"thickness", effects.thickness},
          {"hidden", effects.hidden || hidden(node)},
          {"extra", std::move(extra)}};
}

Json parseText(const Node& node, std::string_view text)
{
  auto graphic = parseProperty(node, text, "", node.atom(2));
  if (graphic.is_null() || graphic.at("hidden") == true) return nullptr;
  graphic["kind"] = "text";
  graphic["text"] = graphic.at("value");
  for (const auto *name : {"key", "value", "hidden"}) graphic.erase(name);
  graphic["strokeWidth"] = 0.0;
  graphic["strokeType"] = "solid";
  graphic["fill"] = false;
  return graphic;
}

Json parseGraphic(const Node& node, std::string_view text)
{
  static const std::map<std::string, const char *> kinds{{"fp_line", "line"},
                                                         {"fp_rect", "rect"},
                                                         {"fp_circle", "circle"},
                                                         {"fp_arc", "arc"},
                                                         {"fp_poly", "poly"}};
  const std::string kind = kinds.at(node.atom(0));
  if (!plainLayer(node) || (kind == "arc" && !node.find("mid"))) return nullptr;
  Json graphic{{"kind", kind}, {"layer", node.find("layer")->atom(1)}, {"fill", false}};
  const auto point = [&](std::string_view head, const char *x, const char *y) {
    const auto& at = need(node, head);
    graphic[x] = at.number(1);
    graphic[y] = at.number(2);
  };
  if (kind == "circle") {
    point("center", "x", "y");
    point("end", "xe", "ye");
  } else if (kind == "poly") {
    Json points = Json::array();
    const auto& list = need(node, "pts");
    for (std::size_t i = 1; i < list.children.size(); ++i) {
      const auto& item = list.children[i];
      if (!item.isList("xy")) return nullptr;  // outline with arcs
      points.push_back({item.number(1), item.number(2)});
    }
    graphic["points"] = std::move(points);
  } else {
    point("start", "x1", "y1");
    if (kind == "arc") point("mid", "xm", "ym");
    point("end", "x2", "y2");
  }
  if (const auto *fill = node.find("fill")) {
    if (fill->children.size() != 2 || fill->children[1].kind != Node::Kind::Word) return nullptr;
    const auto& value = fill->atom(1);
    if (value == "yes" || value == "solid") graphic["fill"] = true;
    else if (value != "no" && value != "none") return nullptr;  // hatch
  }
  Json extra = Json::array();
  detail::keepUnknown(extra, text, node,
                      {"start", "mid", "end", "center", "pts", "stroke", "width", "fill", "layer"});
  const auto *stroke = node.find("stroke");
  const auto *width = (stroke ? *stroke : node).find("width");  // KiCad 6 has no stroke list
  graphic["strokeWidth"] = width ? width->number(1) : 0.0;
  graphic["strokeType"] = stroke ? textOf(*stroke, "type", "solid") : "solid";
  if (stroke) detail::keepUnknown(extra, text, *stroke, {"width", "type"}, "stroke");
  graphic["extra"] = std::move(extra);
  return graphic;
}

Json parsePad(const Node& node, std::string_view text)
{
  const auto& at = need(node, "at");
  const auto& size = need(node, "size");
  const auto& shape = node.atom(3);
  Json layers = Json::array();
  const auto& list = need(node, "layers");
  for (std::size_t i = 1; i < list.children.size(); ++i) layers.push_back(list.atom(i));
  Json pad{{"number", node.atom(1)},  {"type", node.atom(2)},     {"shape", shape},
           {"x", at.number(1)},       {"y", at.number(2)},        {"rotation", angle(at)},
           {"width", size.number(1)}, {"height", size.number(2)}, {"drill", 0.0},
           {"drillHeight", 0.0},      {"roundness", 0.25},        {"layers", std::move(layers)}};
  Json extra = Json::array();
  if (const auto *drill = node.find("drill")) {
    const std::size_t first = detail::hasWord(*drill, "oval") ? 2 : 1;
    const auto value = [&](std::size_t i) {
      return i < drill->children.size() && drill->children[i].kind != Node::Kind::List ? drill->number(i)
                                                                                       : 0.0;
    };
    pad["drill"] = value(first);
    if (first == 2) pad["drillHeight"] = value(3) > 0 ? value(3) : value(2);
    detail::keepUnknown(extra, text, *drill, {}, "drill");
  }
  const auto *ratio = node.find("roundrect_rratio");
  if (ratio && shape == "roundrect") {
    pad["roundness"] = ratio->number(1);
    detail::keepUnknown(extra, text, node, {"at", "size", "drill", "layers", "roundrect_rratio"});
  } else {
    detail::keepUnknown(extra, text, node, {"at", "size", "drill", "layers"});
  }
  pad["extra"] = std::move(extra);
  return pad;
}

std::string xy(const Json& item, const char *x, const char *y)
{
  return number(numberField(item, x)) + " " + number(numberField(item, y));
}
std::string children(const Json& extra, std::initializer_list<std::string_view> wrappers)
{
  std::string text;
  for (const auto& entry : detail::direct(extra, wrappers)) text += " " + entry;
  return text;
}

// Position, layer and text effects are the same for fields and free text.
std::string labelText(const Json& item, const std::string& head, bool hide)
{
  const auto& extra = detail::arrayField(item, "extra");
  return "(" + head + " (at " + xy(item, "x", "y") + " " + number(numberField(item, "rotation")) +
         ") (layer " + quote(textField(item, "layer")) + ")" + (hide ? " (hide yes)" : "") +
         children(extra, {"effects"}) + " " +
         detail::effects(numberField(item, "size"), numberField(item, "thickness"), false, extra) + ")";
}

std::string graphicText(const Json& graphic)
{
  const auto kind = textField(graphic, "kind");
  if (kind == "text")
    return labelText(graphic, "fp_text user " + quote(textField(graphic, "text")), false);
  std::string text = "(fp_" + kind;
  if (kind == "line" || kind == "rect") {
    text += " (start " + xy(graphic, "x1", "y1") + ") (end " + xy(graphic, "x2", "y2") + ")";
  } else if (kind == "circle") {
    text += " (center " + xy(graphic, "x", "y") + ") (end " + xy(graphic, "xe", "ye") + ")";
  } else if (kind == "arc") {
    text += " (start " + xy(graphic, "x1", "y1") + ") (mid " + xy(graphic, "xm", "ym") + ") (end " +
            xy(graphic, "x2", "y2") + ")";
  } else if (kind == "poly") {
    text += " (pts" + detail::points(graphic) + ")";
  } else {
    throw std::invalid_argument("Unknown footprint graphic " + kind);
  }
  text += " " + detail::stroke(graphic);
  if (kind != "line" && kind != "arc")
    text += detail::boolField(graphic, "fill") ? " (fill yes)" : " (fill no)";
  return text + " (layer " + quote(textField(graphic, "layer")) + ")" +
         children(detail::arrayField(graphic, "extra"), {"stroke"}) + ")";
}

std::string padText(const Json& pad)
{
  const auto& extra = detail::arrayField(pad, "extra");
  const auto shape = textField(pad, "shape");
  const auto drill = numberField(pad, "drill"), drillHeight = numberField(pad, "drillHeight");
  auto text = "(pad " + quote(textField(pad, "number")) + " " + textField(pad, "type") + " " + shape +
              " (at " + xy(pad, "x", "y") + " " + number(numberField(pad, "rotation")) + ") (size " +
              xy(pad, "width", "height") + ")";
  const auto rest = detail::nested(extra, "drill");
  if (drill > 0 || !rest.empty()) {
    text += " (drill";
    if (drillHeight > 0) text += " oval " + number(drill) + " " + number(drillHeight);
    else if (drill > 0) text += " " + number(drill);
    text += rest + ")";
  }
  text += " (layers";
  for (const auto& layer : detail::arrayField(pad, "layers"))
    text += " " + quote(layer.get<std::string>());
  text += ')';
  if (shape == "roundrect")
    text += " (roundrect_rratio " + number(numberField(pad, "roundness"), -1) + ")";
  return text + children(extra, {"drill"}) + ")";
}
}  // namespace

Json parseFootprint(std::string_view text)
{
  const auto root = parse(text);
  if (!root.isList("footprint")) throw std::invalid_argument("Expected a .kicad_mod footprint");
  const auto *version = root.find("version");
  Json land{{"version", std::max(version ? static_cast<int>(version->number(1)) : 0, oldestVersion)},
            {"name", root.atom(1)},
            {"layer", textOf(root, "layer", "F.Cu")},
            {"description", textOf(root, "descr", "")},
            {"tags", textOf(root, "tags", "")},
            {"attribute", "none"},
            {"pads", Json::array()},
            {"graphics", Json::array()},
            {"properties", Json::array()},
            {"extra", Json::array()}};
  auto& extra = land["extra"];
  if (const auto *attr = root.find("attr")) {
    std::string flags;
    for (std::size_t i = 1; i < attr->children.size(); ++i) {
      const auto& word = attr->children[i];
      if (word.text == "smd" || word.text == "through_hole") land["attribute"] = word.text;
      else flags += " " + detail::source(text, word);
    }
    if (!flags.empty()) extra.push_back("(attr" + flags + ")");
  }
  for (const auto& node : root.children) {
    const char *target = "graphics";
    Json item;
    if (node.isList("pad")) {
      target = "pads";
      item = parsePad(node, text);
    } else if (node.isList("property")) {
      target = "properties";
      item = parseProperty(node, text, node.atom(1).c_str(), node.atom(2));
    } else if (node.isList("fp_text")) {
      const auto& kind = node.atom(1);
      if (kind == "user") {
        item = parseText(node, text);
      } else {  // KiCad 7 and older
        target = "properties";
        item = parseProperty(node, text, kind == "reference" ? "Reference" : "Value", node.atom(2));
      }
    } else if (node.isList("fp_line") || node.isList("fp_rect") || node.isList("fp_circle") ||
               node.isList("fp_arc") || node.isList("fp_poly")) {
      item = parseGraphic(node, text);
    } else {
      continue;
    }
    if (item.is_null()) extra.push_back(detail::source(text, node));
    else land[target].push_back(std::move(item));
  }
  detail::keepUnknown(
    extra, text, root,
    {"version", "generator", "generator_version", "layer", "descr", "tags", "attr", "property",
     "fp_text", "fp_line", "fp_rect", "fp_circle", "fp_arc", "fp_poly", "pad"});
  return land;
}

std::string writeFootprint(const Json& component)
{
  const auto& land = component.at("land");
  const auto& extra = detail::arrayField(land, "extra");
  std::string text = "(footprint " + quote(textField(land, "name")) + "\n";
  const auto line = [&](const std::string& item) { text += "\t" + item + "\n"; };
  line("(version " + std::to_string(std::max(detail::intField(land, "version"), oldestVersion)) + ")");
  line("(generator \"openscad_eda\")");
  line("(generator_version \"1.0\")");
  line("(layer " + quote(textField(land, "layer")) + ")");
  const auto description = textField(land, "description"), tags = textField(land, "tags");
  if (!description.empty()) line("(descr " + quote(description) + ")");
  if (!tags.empty()) line("(tags " + quote(tags) + ")");
  for (const auto& item : detail::arrayField(land, "properties"))
    line(labelText(item,
                   "property " + quote(textField(item, "key")) + " " + quote(textField(item, "value")),
                   detail::boolField(item, "hidden")));
  const auto attribute = textField(land, "attribute");
  const auto attr = (attribute == "none" ? "" : " " + attribute) + detail::nested(extra, "attr");
  if (!attr.empty()) line("(attr" + attr + ")");
  for (const auto& item : detail::arrayField(land, "graphics")) line(graphicText(item));
  for (const auto& item : detail::arrayField(land, "pads")) line(padText(item));
  for (const auto& entry : detail::direct(extra, {"attr"})) line(entry);
  return text + ")\n";
}

}  // namespace scadagent::component
