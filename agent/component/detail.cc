#include "component/detail.h"

#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <ranges>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "component/sexpr.h"
#include "agent.h"

namespace scadagent::component::detail {
namespace {

std::string headOf(const Node& node)
{
  if (node.kind != Node::Kind::List || node.children.empty() ||
      node.children.front().kind != Node::Kind::Word)
    return {};
  return node.children.front().text;
}

std::vector<std::string> words(std::string_view text)
{
  std::vector<std::string> result;
  std::size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() && text[pos] == ' ') ++pos;
    if (pos == text.size()) break;
    const auto end = text.find(' ', pos);
    result.emplace_back(text.substr(pos, end == std::string_view::npos ? text.size() - pos : end - pos));
    if (end == std::string_view::npos) break;
    pos = end + 1;
  }
  return result;
}

std::string joined(std::string_view first, std::string_view second)
{
  if (first.empty()) return std::string(second);
  if (second.empty()) return std::string(first);
  return std::string(first) + " " + std::string(second);
}

// Resolve wrapper heads without depending on pointer arithmetic over range-for references.
const Node *pathNode(const Node& entry, const std::vector<std::string>& path)
{
  const Node *current = &entry;
  for (const auto& part : path) {
    if (headOf(*current) != part) return nullptr;
    // The final matching head is the requested list.
    const auto index = static_cast<std::size_t>(&part - path.data());
    if (index + 1 == path.size()) return current;
    const Node *next = nullptr;
    for (std::size_t i = 1; i < current->children.size(); ++i) {
      if (current->children[i].isList(path[index + 1])) {
        next = &current->children[i];
        break;
      }
    }
    if (!next) return nullptr;
    current = next;
  }
  return path.empty() ? &entry : current;
}

std::string entryHead(const Node& node)
{
  return headOf(node);
}

std::string numberText(double value)
{
  return number(value);
}

void ensureExtra(Json& extra)
{
  if (extra.is_null()) extra = Json::array();
  if (!extra.is_array()) throw std::invalid_argument("extra must be an array");
}

std::vector<std::string> wrappedPath(std::string_view wrap, std::string_view tail)
{
  return words(joined(wrap, tail));
}

std::string wrapText(std::string_view path, std::string_view inner)
{
  const auto heads = words(path);
  std::string value(inner);
  for (const auto& head : std::views::reverse(heads)) value.insert(0, "(" + head + " ").push_back(')');
  return value;
}

void collectChildren(const Json& extra, const std::vector<std::string>& path,
                     std::vector<std::pair<Node, std::string>>& output)
{
  if (!extra.is_array()) throw std::invalid_argument("extra must be an array");
  for (const auto& item : extra) {
    if (!item.is_string()) throw std::invalid_argument("extra entries must be strings");
    const auto raw = item.get<std::string>();
    Node const root = parse(raw);
    const Node *target = pathNode(root, path);
    if (!target) continue;
    for (std::size_t i = 1; i < target->children.size(); ++i)
      output.emplace_back(target->children[i], raw);
  }
}

std::string rawFrom(const std::string& text, const Node& node)
{
  if (node.end < node.begin || node.end > text.size())
    throw std::invalid_argument("invalid S-expression range");
  return text.substr(node.begin, node.end - node.begin);
}

}  // namespace

std::string source(std::string_view text, const Node& node)
{
  if (node.end < node.begin || node.end > text.size())
    throw std::invalid_argument("invalid S-expression range");
  return std::string(text.substr(node.begin, node.end - node.begin));
}

void keepUnknown(Json& extra, std::string_view text, const Node& node,
                 std::initializer_list<std::string_view> known, std::string_view wrap)
{
  ensureExtra(extra);
  for (const auto& child : node.children) {
    if (wrap.empty() && child.kind == Node::Kind::Word && child.text == "locked")
      extra.push_back("(locked yes)");
    if (child.kind != Node::Kind::List) continue;
    const auto head = headOf(child);
    bool recognized = false;
    for (const auto name : known) recognized = recognized || head == name;
    if (recognized) continue;
    const auto raw = source(text, child);
    extra.push_back(wrap.empty() ? raw : wrapText(wrap, raw));
  }
}

std::string nested(const Json& extra, std::string_view path)
{
  const auto heads = words(path);
  std::vector<std::pair<Node, std::string>> found;
  collectChildren(extra, heads, found);
  std::string result;
  for (const auto& [child, raw] : found) {
    const auto piece = rawFrom(raw, child);
    result += " " + piece;
  }
  return result;
}

std::vector<std::string> direct(const Json& extra, std::initializer_list<std::string_view> wrappers)
{
  if (!extra.is_array()) throw std::invalid_argument("extra must be an array");
  std::vector<std::string> result;
  for (const auto& item : extra) {
    if (!item.is_string()) throw std::invalid_argument("extra entries must be strings");
    const auto raw = item.get<std::string>();
    const Node node = parse(raw);
    const auto head = entryHead(node);
    bool isWrapper = false;
    for (const auto wrapper : wrappers) isWrapper = isWrapper || head == wrapper;
    if (!isWrapper) result.push_back(raw);
  }
  return result;
}

bool flag(const Node& node, std::string_view head, bool fallback)
{
  const Node *value = node.find(head);
  if (!value) return fallback;
  if (value->children.size() == 1) return true;
  if (value->children.size() != 2 || value->children[1].kind != Node::Kind::Word)
    throw std::invalid_argument("invalid yes/no flag: " + std::string(head));
  if (value->children[1].text == "yes") return true;
  if (value->children[1].text == "no") return false;
  throw std::invalid_argument("invalid yes/no flag: " + std::string(head));
}

bool hasWord(const Node& node, std::string_view word)
{
  for (std::size_t i = 1; i < node.children.size(); ++i)
    if (node.children[i].kind == Node::Kind::Word && node.children[i].text == word) return true;
  return false;
}

Effects readEffects(const Node& owner, std::string_view text, Json& extra, std::string_view wrap,
                    bool keepThickness)
{
  Effects result;
  ensureExtra(extra);
  const Node *effect = owner.find("effects");
  if (!effect) return result;
  const auto effectPath = joined(wrap, "effects");
  const auto fontPath = joined(effectPath, "font");

  const Node *font = effect->find("font");
  if (font) {
    const Node *size = font->find("size");
    if (size) {
      if (size->children.size() < 2 || size->children[1].kind == Node::Kind::List)
        throw std::invalid_argument("invalid font size");
      result.size = size->number(1);
      if (size->children.size() > 2) {
        const double width = size->number(2);
        if (width != result.size) {
          const auto raw = source(text, *size);
          extra.push_back(wrapText(fontPath, raw));
        }
      }
    }
    const Node *thickness = font->find("thickness");
    if (thickness) result.thickness = thickness->number(1);
    if (thickness && keepThickness) extra.push_back(wrapText(fontPath, source(text, *thickness)));
    keepUnknown(extra, text, *font, {"size", "thickness"}, fontPath);
    // KiCad 7 writes the bare words bold and italic.
    for (std::size_t i = 1; i < font->children.size(); ++i)
      if (font->children[i].kind == Node::Kind::Word)
        extra.push_back(wrapText(fontPath, "(" + font->children[i].text + " yes)"));
  }
  result.hidden = hasWord(*effect, "hide") || flag(*effect, "hide", false);
  keepUnknown(extra, text, *effect, {"font", "hide"}, effectPath);
  return result;
}

std::string effects(double size, double thickness, bool hide, const Json& extra, std::string_view wrap)
{
  const auto effectPath = wrappedPath(wrap, "effects");
  const auto fontPath = wrappedPath(wrap, "effects font");
  std::vector<std::pair<Node, std::string>> effectChildren;
  std::vector<std::pair<Node, std::string>> fontChildren;
  collectChildren(extra, effectPath, effectChildren);
  collectChildren(extra, fontPath, fontChildren);

  std::string exactSize;
  for (const auto& [child, raw] : fontChildren) {
    if (child.isList("size") && child.number(1) == size) exactSize = rawFrom(raw, child);
  }

  std::string result = "(effects (font ";
  result += exactSize.empty() ? "(size " + numberText(size) + " " + numberText(size) + ")" : exactSize;
  if (thickness > 0) result += " (thickness " + numberText(thickness) + ")";
  for (const auto& [child, raw] : fontChildren) {
    const auto head = headOf(child);
    if (head == "size" || (head == "thickness" && thickness > 0)) continue;
    result += " " + rawFrom(raw, child);
  }
  result += ')';
  for (const auto& [child, raw] : effectChildren) {
    const auto head = headOf(child);
    if (head == "font" || head == "hide") continue;
    result += " " + rawFrom(raw, child);
  }
  if (hide) result += " (hide yes)";
  result += ')';
  return result;
}

std::string stroke(const Json& graphic)
{
  if (!graphic.is_object()) throw std::invalid_argument("graphic must be an object");
  const double width = graphic.contains("strokeWidth") ? numberField(graphic, "strokeWidth") : 0.1;
  const std::string type = graphic.contains("strokeType") ? textField(graphic, "strokeType") : "default";
  const Json empty = Json::array();
  const Json& extra = graphic.contains("extra") ? graphic.at("extra") : empty;
  std::vector<std::pair<Node, std::string>> children;
  collectChildren(extra, {"stroke"}, children);
  std::string result = "(stroke (width " + numberText(width) + ") (type " + type + ")";
  for (const auto& [child, raw] : children) {
    const auto head = headOf(child);
    if (head == "width" || head == "type") continue;
    result += " " + rawFrom(raw, child);
  }
  result += ')';
  return result;
}

std::string points(const Json& graphic)
{
  std::string text;
  for (const auto& point : arrayField(graphic, "points")) {
    if (!point.is_array() || point.size() != 2 || !point[0].is_number() || !point[1].is_number())
      throw std::invalid_argument("expected points as pairs of numbers");
    text += " (xy " + number(point[0].get<double>()) + " " + number(point[1].get<double>()) + ")";
  }
  return text;
}

const char *mainField(std::string_view key)
{
  if (key == "Reference") return "reference";
  if (key == "Value") return "value";
  if (key == "Footprint") return "footprint";
  if (key == "Datasheet") return "datasheet";
  if (key == "Description") return "description";
  if (key == "ki_keywords") return "keywords";
  return nullptr;
}

double numberField(const Json& object, const char *key)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_number())
    throw std::invalid_argument(std::string("expected number field '") + key + "'");
  const double value = object.at(key).get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument(std::string("non-finite field '") + key + "'");
  return value;
}

std::string textField(const Json& object, const char *key)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_string())
    throw std::invalid_argument(std::string("expected string field '") + key + "'");
  return object.at(key).get<std::string>();
}

bool boolField(const Json& object, const char *key)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_boolean())
    throw std::invalid_argument(std::string("expected boolean field '") + key + "'");
  return object.at(key).get<bool>();
}

int intField(const Json& object, const char *key)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_number_integer())
    throw std::invalid_argument(std::string("expected integer field '") + key + "'");
  const auto value = object.at(key).get<long long>();
  if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
    throw std::invalid_argument(std::string("integer field out of range '") + key + "'");
  return static_cast<int>(value);
}

const Json& arrayField(const Json& object, const char *key)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_array())
    throw std::invalid_argument(std::string("expected array field '") + key + "'");
  return object.at(key);
}

}  // namespace scadagent::component::detail
