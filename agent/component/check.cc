#include "agent.h"
#include "component/component.h"
#include "component/detail.h"
#include "component/sexpr.h"

#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scadagent::component {
namespace {

[[noreturn]] void badType(std::string_view path, std::string_view expected)
{
  throw std::invalid_argument(std::string(path) + " must be " + std::string(expected));
}

void expectObject(const Json& value, std::string_view path)
{
  if (!value.is_object()) badType(path, "an object");
}

const Json& required(const Json& value, const char *key, std::string_view path)
{
  expectObject(value, path);
  const auto it = value.find(key);
  if (it == value.end()) throw std::invalid_argument(std::string(path) + "." + key + " is required");
  return *it;
}

const Json& array(const Json& value, const char *key, std::string_view path)
{
  const auto& v = required(value, key, path);
  if (!v.is_array()) badType(std::string(path) + "." + key, "an array");
  return v;
}

std::string stringValue(const Json& value, std::string_view path)
{
  if (!value.is_string()) badType(path, "a string");
  return value.get<std::string>();
}

double numberValue(const Json& value, std::string_view path)
{
  if (!value.is_number()) badType(path, "a number");
  const double result = value.get<double>();
  if (!std::isfinite(result)) badType(path, "a finite number");
  return result;
}

bool boolValue(const Json& value, std::string_view path)
{
  if (!value.is_boolean()) badType(path, "a boolean");
  return value.get<bool>();
}

int intValue(const Json& value, std::string_view path)
{
  if (!value.is_number_integer()) badType(path, "an integer");
  const auto n = value.get<long long>();
  if (n < -2147483647LL || n > 2147483647LL) badType(path, "a 32-bit integer");
  return static_cast<int>(n);
}

bool hasOnly(const std::string& value, std::initializer_list<std::string_view> choices)
{
  for (const auto choice : choices)
    if (value == choice) return true;
  return false;
}

struct Reporter {
  Json violations = Json::array();
  Json warnings = Json::array();
  void add(std::string type, std::string item, std::string message)
  {
    violations.push_back(
      Json{{"type", std::move(type)}, {"item", std::move(item)}, {"message", std::move(message)}});
  }
  // Worth a look, but each file is fine on its own. Mounting pads often have no pin.
  void warn(std::string type, std::string item, std::string message)
  {
    warnings.push_back(
      Json{{"type", std::move(type)}, {"item", std::move(item)}, {"message", std::move(message)}});
  }
};

std::string at(std::string_view base, std::size_t index)
{
  return std::string(base) + "[" + std::to_string(index) + "]";
}

bool validName(const std::string& value)
{
  if (value.empty()) return false;
  for (const unsigned char c : value) {
    if (c < 32 || c == 127 || c == '/' || c == '\\' || c == ':') return false;
  }
  return true;
}

void coordinate(Reporter& out, double v, const std::string& path)
{
  if (std::abs(v) > 10000.0) out.add("coordinate", path, "Coordinate is outside the +/-10000 mm range");
}

double numeric(const Json& obj, const char *key, const std::string& path)
{
  return numberValue(required(obj, key, path), path + "." + key);
}

std::string text(const Json& obj, const char *key, const std::string& path)
{
  return stringValue(required(obj, key, path), path + "." + key);
}

bool boolean(const Json& obj, const char *key, const std::string& path)
{
  return boolValue(required(obj, key, path), path + "." + key);
}

// Both end up as bare words in the file.
void checkStroke(Reporter& out, const Json& graphic, const std::string& path)
{
  (void)numeric(graphic, "strokeWidth", path);  // KiCad uses a negative width for no outline
  if (!hasOnly(text(graphic, "strokeType", path),
               {"default", "solid", "dash", "dot", "dash_dot", "dash_dot_dot"}))
    out.add("stroke", path, "Unsupported line type");
}

// KiCad names units by number. The editor lists them all, so the range has a limit.
void checkUnit(Reporter& out, const Json& item, const std::string& path)
{
  for (const char *key : {"unit", "style"}) {
    const int value = intValue(required(item, key, path), path + "." + key);
    if (value < 0 || value > detail::largestUnit)
      out.add("unit", path + "." + key, "Unit and body style must be 0 to 1000");
  }
}

void checkExtra(Reporter& out, const Json& values, const std::string& path)
{
  if (!values.is_array()) badType(path, "an array");
  for (std::size_t i = 0; i < values.size(); ++i) {
    const std::string item = at(path, i);
    const auto source = stringValue(values[i], item);
    try {
      const Node node = parse(source);
      if (node.kind != Node::Kind::List) throw std::invalid_argument("not a list");
      // The entry must be exactly one complete S-expression, enforced by parse().
    } catch (const std::invalid_argument&) {
      out.add("extra", item, "Extra data must be exactly one complete S-expression list");
    }
  }
}

void checkPropertyList(Reporter& out, const Json& owner, const std::string& path, bool footprint)
{
  const auto& props = array(owner, "properties", path);
  for (std::size_t i = 0; i < props.size(); ++i) {
    const std::string p = at(path + ".properties", i);
    const auto& prop = props[i];
    expectObject(prop, p);
    const std::string key = text(prop, "key", p);
    if (footprint ||
        !hasOnly(key, {"Reference", "Value", "Footprint", "Datasheet", "Description", "ki_keywords"}))
      (void)text(prop, "value", p);
    coordinate(out, numeric(prop, "x", p), p + ".x");
    coordinate(out, numeric(prop, "y", p), p + ".y");
    (void)numeric(prop, "rotation", p);
    const double size = numeric(prop, "size", p);
    if (size <= 0) out.add("property_size", p, "Property text size must be positive");
    (void)boolean(prop, "hidden", p);
    if (footprint) {
      (void)text(prop, "layer", p);
      const double thickness = numeric(prop, "thickness", p);
      if (thickness < 0) out.add("property_size", p, "Property thickness cannot be negative");
    }
    checkExtra(out, required(prop, "extra", p), p + ".extra");
  }
}

void checkSymbol(Reporter& out, const Json& symbol)
{
  const std::string root = "symbol";
  expectObject(symbol, root);
  (void)intValue(required(symbol, "version", root), root + ".version");
  (void)boolean(symbol, "hidePinNumbers", root);
  (void)boolean(symbol, "hidePinNames", root);
  if (numeric(symbol, "pinNameOffset", root) < 0)
    out.add("pin_name_offset", root, "Pin name offset cannot be negative");
  (void)boolean(symbol, "inBom", root);
  (void)boolean(symbol, "onBoard", root);
  (void)boolean(symbol, "excludeFromSim", root);
  checkExtra(out, required(symbol, "extra", root), root + ".extra");

  const auto& pins = array(symbol, "pins", root);
  struct SeenPin {
    std::string number;
    int unit;
    int style;
  };
  std::vector<SeenPin> seen;
  for (std::size_t i = 0; i < pins.size(); ++i) {
    const std::string p = at("symbol.pins", i);
    const auto& pin = pins[i];
    expectObject(pin, p);
    const std::string number = text(pin, "number", p);
    const std::string type = text(pin, "type", p);
    const std::string shape = text(pin, "shape", p);
    const bool hidden = boolean(pin, "hidden", p);
    const int unit = intValue(required(pin, "unit", p), p + ".unit");
    const int style = intValue(required(pin, "style", p), p + ".style");
    if (!hasOnly(type,
                 {"input", "output", "bidirectional", "tri_state", "passive", "free", "unspecified",
                  "power_in", "power_out", "open_collector", "open_emitter", "no_connect"}))
      out.add("pin_type", p, "Unsupported electrical pin type");
    if (!hasOnly(shape, {"line", "inverted", "clock", "inverted_clock", "input_low", "clock_low",
                         "output_low", "edge_clock_high", "non_logic"}))
      out.add("pin_shape", p, "Unsupported pin graphic shape");
    if (number.empty()) out.add("pin_number", p, "Pin number cannot be empty");
    if (!hidden && !number.empty()) {
      for (const auto& prior : seen) {
        if (prior.number == number && prior.unit == unit && prior.style == style)
          out.add("duplicate_pin", p,
                  "Visible pin number is duplicated in the same unit and body style");
      }
      seen.push_back({.number = number, .unit = unit, .style = style});
    }
    checkUnit(out, pin, p);
    const double x = numeric(pin, "x", p);
    const double y = numeric(pin, "y", p);
    coordinate(out, x, p + ".x");
    coordinate(out, y, p + ".y");
    const double rotation = numeric(pin, "rotation", p);
    if (std::fmod(std::abs(rotation), 90.0) > 1e-9)
      out.add("pin_rotation", p, "Pin rotation must be a multiple of 90 degrees");
    if (numeric(pin, "length", p) < 0) out.add("pin_length", p, "Pin length cannot be negative");
    if (numeric(pin, "nameSize", p) < 0 || numeric(pin, "numberSize", p) < 0)
      out.add("pin_size", p, "Pin text sizes cannot be negative");
    (void)text(pin, "name", p);
    checkExtra(out, required(pin, "extra", p), p + ".extra");
  }

  const auto& graphics = array(symbol, "graphics", root);
  for (std::size_t i = 0; i < graphics.size(); ++i) {
    const std::string g = at("symbol.graphics", i);
    const auto& graphic = graphics[i];
    expectObject(graphic, g);
    const std::string kind = text(graphic, "kind", g);
    if (!hasOnly(kind, {"rectangle", "circle", "arc", "polyline", "text"})) {
      out.add("graphic", g, "Unsupported schematic graphic kind");
    } else {
      const auto coordField = [&](const char *key) {
        coordinate(out, numeric(graphic, key, g), g + "." + key);
      };
      if (kind == "rectangle" || kind == "arc") {
        for (const char *key : {"x1", "y1", "x2", "y2"}) coordField(key);
        if (kind == "arc") {
          coordField("xm");
          coordField("ym");
        }
      } else if (kind == "circle") {
        coordField("x");
        coordField("y");
        if (numeric(graphic, "radius", g) < 0) out.add("graphic", g, "Circle radius cannot be negative");
      } else if (kind == "text") {
        coordField("x");
        coordField("y");
        (void)text(graphic, "text", g);
        if (numeric(graphic, "size", g) <= 0) out.add("graphic", g, "Text size must be positive");
        (void)numeric(graphic, "rotation", g);
      } else {
        const auto& points = array(graphic, "points", g);
        for (std::size_t j = 0; j < points.size(); ++j) {
          if (!points[j].is_array() || points[j].size() != 2)
            badType(at(g + ".points", j), "a two-number coordinate pair");
          coordinate(out, numberValue(points[j][0], g + ".points"), at(g + ".points", j) + "[0]");
          coordinate(out, numberValue(points[j][1], g + ".points"), at(g + ".points", j) + "[1]");
        }
      }
      checkStroke(out, graphic, g);
      if (!hasOnly(text(graphic, "fill", g), {"none", "outline", "background"}))
        out.add("fill", g, "Unsupported fill");
    }
    checkUnit(out, graphic, g);
    checkExtra(out, required(graphic, "extra", g), g + ".extra");
  }
  checkPropertyList(out, symbol, root, false);
}

void checkLand(Reporter& out, const Json& land)
{
  const std::string root = "land";
  expectObject(land, root);
  (void)intValue(required(land, "version", root), root + ".version");
  (void)text(land, "name", root);
  (void)text(land, "layer", root);
  (void)text(land, "description", root);
  (void)text(land, "tags", root);
  const std::string attribute = text(land, "attribute", root);
  if (!hasOnly(attribute, {"smd", "through_hole", "none"}))
    out.add("attribute", root, "Unsupported footprint attribute");
  checkExtra(out, required(land, "extra", root), root + ".extra");

  const auto& pads = array(land, "pads", root);
  for (std::size_t i = 0; i < pads.size(); ++i) {
    const std::string p = at("land.pads", i);
    const auto& pad = pads[i];
    expectObject(pad, p);
    (void)text(pad, "number", p);
    const std::string type = text(pad, "type", p);
    const std::string shape = text(pad, "shape", p);
    if (!hasOnly(type, {"smd", "thru_hole", "np_thru_hole", "connect"}))
      out.add("pad_type", p, "Unsupported pad type");
    if (!hasOnly(shape, {"rect", "circle", "oval", "roundrect", "trapezoid", "custom"}))
      out.add("pad_shape", p, "Unsupported pad shape");
    const double x = numeric(pad, "x", p);
    const double y = numeric(pad, "y", p);
    coordinate(out, x, p + ".x");
    coordinate(out, y, p + ".y");
    (void)numeric(pad, "rotation", p);
    const double width = numeric(pad, "width", p);
    const double height = numeric(pad, "height", p);
    if (width <= 0 || height <= 0) out.add("pad_size", p, "Pad dimensions must be positive");
    const double drill = numeric(pad, "drill", p);
    const double drillHeight = numeric(pad, "drillHeight", p);
    if (drill < 0 || drillHeight < 0) out.add("pad_drill", p, "Drill dimensions cannot be negative");
    const bool hole = type == "thru_hole" || type == "np_thru_hole";
    if ((!hole && (drill > 0 || drillHeight > 0)) || (hole && drill <= 0) ||
        (type == "thru_hole" && (drill >= width || (drillHeight > 0 ? drillHeight : drill) >= height)))
      out.add("pad_drill", p,
              "Surface pads have no hole. Holes need a size, and plated ones a copper ring");
    const double roundness = numeric(pad, "roundness", p);
    if (roundness < 0 || roundness > 0.5) out.add("pad_shape", p, "Roundness must be between 0 and 0.5");
    const auto& layers = array(pad, "layers", p);
    if (layers.empty()) out.add("pad_layers", p, "A pad must have at least one layer");
    for (std::size_t j = 0; j < layers.size(); ++j) (void)stringValue(layers[j], at(p + ".layers", j));
    checkExtra(out, required(pad, "extra", p), p + ".extra");
  }

  const auto& graphics = array(land, "graphics", root);
  for (std::size_t i = 0; i < graphics.size(); ++i) {
    const std::string g = at("land.graphics", i);
    const auto& graphic = graphics[i];
    expectObject(graphic, g);
    const std::string kind = text(graphic, "kind", g);
    if (!hasOnly(kind, {"line", "rect", "circle", "arc", "poly", "text"})) {
      out.add("graphic", g, "Unsupported footprint graphic kind");
    } else {
      const auto coordField = [&](const char *key) {
        coordinate(out, numeric(graphic, key, g), g + "." + key);
      };
      if (kind == "line" || kind == "rect") {
        for (const char *key : {"x1", "y1", "x2", "y2"}) coordField(key);
      } else if (kind == "circle") {
        for (const char *key : {"x", "y", "xe", "ye"}) coordField(key);
      } else if (kind == "arc") {
        for (const char *key : {"x1", "y1", "xm", "ym", "x2", "y2"}) coordField(key);
      } else if (kind == "text") {
        coordField("x");
        coordField("y");
        (void)text(graphic, "text", g);
        if (numeric(graphic, "size", g) <= 0 || numeric(graphic, "thickness", g) < 0)
          out.add("graphic", g, "Text size must be positive and thickness nonnegative");
        (void)numeric(graphic, "rotation", g);
      } else {
        const auto& points = array(graphic, "points", g);
        for (std::size_t j = 0; j < points.size(); ++j) {
          if (!points[j].is_array() || points[j].size() != 2)
            badType(at(g + ".points", j), "a two-number coordinate pair");
          coordinate(out, numberValue(points[j][0], g + ".points"), at(g + ".points", j) + "[0]");
          coordinate(out, numberValue(points[j][1], g + ".points"), at(g + ".points", j) + "[1]");
        }
      }
      if (!graphic.contains("fill") || !graphic["fill"].is_boolean()) badType(g + ".fill", "a boolean");
      checkStroke(out, graphic, g);
      (void)text(graphic, "layer", g);
    }
    checkExtra(out, required(graphic, "extra", g), g + ".extra");
  }
  checkPropertyList(out, land, root, true);
}
}  // namespace

Json check(const Json& component)
{
  expectObject(component, "component");
  const std::string format = text(component, "format", "component");
  Reporter out;
  if (format != "openscad.component/1")
    out.add("format", "format", "Unsupported component document format");
  const std::string name = text(component, "name", "component");
  if (!validName(name))
    out.add("name", "name", "Name must be nonempty and cannot contain / \\ : or control characters");
  const std::string reference = text(component, "reference", "component");
  if (reference.empty()) out.add("reference", "reference", "Reference prefix cannot be empty");
  (void)text(component, "value", "component");
  (void)text(component, "footprint", "component");
  (void)text(component, "datasheet", "component");
  (void)text(component, "description", "component");
  (void)text(component, "keywords", "component");

  const Json& symbol = required(component, "symbol", "component");
  const Json& land = required(component, "land", "component");
  checkSymbol(out, symbol);
  checkLand(out, land);
  const std::string landName = text(land, "name", "land");
  if (!validName(landName))
    out.add("name", "land.name",
            "Footprint name must be nonempty and cannot contain / \\ : or control characters");

  const auto& pads = array(land, "pads", "land");
  if (!pads.empty()) {
    std::set<std::string> numbers;
    for (const auto& pad : pads) {
      const std::string n = text(pad, "number", "land.pads[]");
      if (!n.empty()) numbers.insert(n);
    }
    const auto& pins = array(symbol, "pins", "symbol");
    for (std::size_t i = 0; i < pins.size(); ++i) {
      const std::string p = at("symbol.pins", i);
      const std::string n = text(pins[i], "number", p);
      const bool hidden = boolean(pins[i], "hidden", p);
      if (!hidden && !n.empty() && !numbers.contains(n))
        out.warn("unmatched_pin", p, "Visible pin number has no matching footprint pad");
    }
    std::set<std::string> pinNumbers;
    for (const auto& pin : pins) {
      const std::string n = text(pin, "number", "symbol.pins[]");
      if (!n.empty()) pinNumbers.insert(n);  // hidden pins connect as well
    }
    for (std::size_t i = 0; i < pads.size(); ++i) {
      const std::string p = at("land.pads", i);
      const std::string n = text(pads[i], "number", p);
      if (!n.empty() && !pinNumbers.contains(n))
        out.warn("unmatched_pad", p, "Footprint pad number has no matching symbol pin");
    }
  }
  return Json{{"valid", out.violations.empty()},
              {"violations", std::move(out.violations)},
              {"warnings", std::move(out.warnings)}};
}

}  // namespace scadagent::component
