#include "agent.h"
#include "component/component.h"
#include "component/detail.h"
#include "component/sexpr.h"

#include <algorithm>
#include <initializer_list>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace scadagent::component {
namespace {
using detail::numberField;
using detail::textField;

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

std::string graphicText(const Json& graphic)
{
  const auto kind = textField(graphic, "kind");
  const auto& extra = detail::arrayField(graphic, "extra");
  std::string text = "(" + kind;
  if (kind == "text") {
    return text + " " + quote(textField(graphic, "text")) + " (at " + xy(graphic, "x", "y") + " " +
           number(numberField(graphic, "rotation") * 10) + ") " +
           detail::effects(numberField(graphic, "size"), 0, false, extra) +
           children(extra, {"effects"}) + ")";
  }
  if (kind == "rectangle") {
    text += " (start " + xy(graphic, "x1", "y1") + ") (end " + xy(graphic, "x2", "y2") + ")";
  } else if (kind == "circle") {
    text +=
      " (center " + xy(graphic, "x", "y") + ") (radius " + number(numberField(graphic, "radius")) + ")";
  } else if (kind == "arc") {
    text += " (start " + xy(graphic, "x1", "y1") + ") (mid " + xy(graphic, "xm", "ym") + ") (end " +
            xy(graphic, "x2", "y2") + ")";
  } else if (kind == "polyline") {
    text += " (pts" + detail::points(graphic) + ")";
  } else {
    throw std::invalid_argument("Unknown symbol graphic " + kind);
  }
  return text + " " + detail::stroke(graphic) + " (fill (type " + textField(graphic, "fill") + ")" +
         detail::nested(extra, "fill") + ")" + children(extra, {"stroke", "fill"}) + ")";
}

// KiCad 9 replaced the bare word hide by (hide yes).
std::string hide(bool hidden, int version)
{
  const std::string word = version >= 20241004 ? " (hide yes)" : " hide";
  return hidden ? word : std::string();
}

std::string pinText(const Json& pin, int version)
{
  const auto& extra = detail::arrayField(pin, "extra");
  const auto label = [&](const char *head, const char *size) {
    const auto path = std::string(head);
    std::string rest;
    for (const auto& entry : extra) {
      const auto source = entry.get<std::string>();
      const auto node = parse(source);
      if (!node.isList(path)) continue;
      for (std::size_t i = 1; i < node.children.size(); ++i)
        if (!node.children[i].isList("effects")) rest += " " + detail::source(source, node.children[i]);
    }
    return " (" + path + " " + quote(textField(pin, head)) + " " +
           detail::effects(numberField(pin, size), 0, false, extra, path) + rest + ")";
  };
  return "(pin " + textField(pin, "type") + " " + textField(pin, "shape") + " (at " + xy(pin, "x", "y") +
         " " + number(numberField(pin, "rotation")) + ") (length " + number(numberField(pin, "length")) +
         ")" + hide(detail::boolField(pin, "hidden"), version) + label("name", "nameSize") +
         label("number", "numberSize") + children(extra, {"name", "number"}) + ")";
}

// KiCad 8 and later read a hidden field from its text effects.
std::string propertyText(const Json& property, const std::string& value)
{
  const auto& extra = detail::arrayField(property, "extra");
  return "(property " + quote(textField(property, "key")) + " " + quote(value) + " (at " +
         xy(property, "x", "y") + " " + number(numberField(property, "rotation")) + ")" +
         children(extra, {"effects"}) + " " +
         detail::effects(numberField(property, "size"), 0, detail::boolField(property, "hidden"),
                         extra) +
         ")";
}

std::string symbolText(const Json& component, int version)
{
  const auto& symbol = component.at("symbol");
  const auto name = textField(component, "name");
  const auto yes = [&](const char *key) { return detail::boolField(symbol, key) ? " yes)" : " no)"; };
  std::string text = "\t(symbol " + quote(name) + "\n";
  const auto line = [&](const std::string& item) { text += "\t\t" + item + "\n"; };
  if (detail::boolField(symbol, "hidePinNumbers")) line("(pin_numbers" + hide(true, version) + ")");
  line("(pin_names (offset " + number(numberField(symbol, "pinNameOffset")) + ")" +
       hide(detail::boolField(symbol, "hidePinNames"), version) + ")");
  line(std::string("(exclude_from_sim") + yes("excludeFromSim"));
  line(std::string("(in_bom") + yes("inBom"));
  line(std::string("(on_board") + yes("onBoard"));

  const auto& extra = detail::arrayField(symbol, "extra");
  for (const auto& entry : detail::direct(extra, {"symbol"})) line(entry);

  const auto& properties = detail::arrayField(symbol, "properties");
  for (const auto& property : properties) {
    const auto *field = detail::mainField(textField(property, "key"));
    line(propertyText(property, textField(field ? component : property, field ? field : "value")));
  }
  // A field that was filled in without a position still has to reach the file.
  for (const auto *key :
       {"Reference", "Value", "Footprint", "Datasheet", "Description", "ki_keywords"}) {
    const auto value = textField(component, detail::mainField(key));
    if (value.empty() ||
        std::ranges::any_of(properties, [&](const Json& p) { return p.at("key") == key; }))
      continue;
    line("(property " + quote(key) + " " + quote(value) + " (at 0 0 0) " +
         detail::effects(1.27, 0, true, Json::array()) + ")");
  }

  // KiCad expects one list for each unit and body style.
  std::map<std::pair<int, int>, std::string> units;
  const auto add = [&](int unit, int style, const std::string& item) {
    auto& body = units[{unit, style}];
    if (!item.empty()) body += "\t\t\t" + item + "\n";
  };
  for (const auto& item : detail::arrayField(symbol, "graphics"))
    add(detail::intField(item, "unit"), detail::intField(item, "style"), graphicText(item));
  for (const auto& entry : extra) {
    const auto source = entry.get<std::string>();
    const auto node = parse(source);
    if (!node.isList("symbol")) continue;
    const auto unit = static_cast<int>(node.number(1)), style = static_cast<int>(node.number(2));
    add(unit, style, "");
    for (std::size_t i = 3; i < node.children.size(); ++i)
      add(unit, style, detail::source(source, node.children[i]));
  }
  for (const auto& item : detail::arrayField(symbol, "pins"))
    add(detail::intField(item, "unit"), detail::intField(item, "style"), pinText(item, version));
  for (const auto& [key, body] : units) {
    line("(symbol " + quote(name + "_" + std::to_string(key.first) + "_" + std::to_string(key.second)));
    text += body;
    line(")");
  }
  return text + "\t)";
}
}  // namespace

std::string writeSymbol(const Json& component, std::string_view existing)
{
  const auto version = detail::intField(component.at("symbol"), "version");
  if (existing.empty()) {
    return "(kicad_symbol_lib\n\t(version " + std::to_string(version) +
           ")\n\t(generator \"openscad_eda\")\n\t(generator_version \"1.0\")\n" +
           symbolText(component, version) + "\n)\n";
  }
  const auto root = parse(existing);
  if (!root.isList("kicad_symbol_lib")) throw std::invalid_argument("Expected a .kicad_sym library");
  // The header sets the format of every symbol in the file. A newer symbol in it would make KiCad
  // refuse the whole library.
  const auto *header = root.find("version");
  const double target = header ? header->number(1) : 0;
  if (target < detail::oldestVersion)
    throw std::invalid_argument(
      "This library is older than KiCad 8. Save it with a newer KiCad first, or choose a new file");
  if (target < version)
    throw std::invalid_argument(
      "The symbol uses a newer KiCad format than this library. Save the library with that KiCad "
      "first, or choose a new file");
  const auto symbol = symbolText(component, static_cast<int>(target));
  const auto name = textField(component, "name");
  std::string result(existing);
  for (const auto& node : root.children) {
    if (!node.isList("symbol") || node.atom(1) != name) continue;
    return result.replace(node.begin, node.end - node.begin, symbol.substr(1));  // keeps the old indent
  }
  auto end = root.end - 1;
  while (end > 0 && std::string_view(" \t\r\n").contains(existing[end - 1])) --end;
  return result.replace(end, root.end - 1 - end, "\n" + symbol + "\n");
}

}  // namespace scadagent::component
