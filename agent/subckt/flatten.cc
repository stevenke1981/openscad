#include "flatten.h"

#include "../spiceexpr/spiceexpr.h"
#include "agent.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

constexpr std::size_t kMaxSource = 1024uz * 1024;
constexpr std::size_t kMaxLine = 4096;
constexpr std::size_t kMaxDefinitions = 128;
constexpr std::size_t kMaxExpanded = 2048;
constexpr std::size_t kMaxDepth = 16;
constexpr std::size_t kMaxInstances = 16384;  // X lines expanded, also those that add nothing

std::string upper(std::string value)
{
  for (char& c : value)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return value;
}

std::string lower(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

std::vector<std::string> words(const std::string& line)
{
  std::vector<std::string> out;
  std::size_t pos = 0;
  while (pos < line.size()) {
    while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) ++pos;
    if (pos == line.size()) break;
    const std::size_t start = pos;
    bool braced = false;
    while (pos < line.size()) {
      const auto c = line[pos];
      if (c == '{') braced = true;
      if (c == '}') braced = false;
      if (!braced && (c == ' ' || c == '\t')) break;
      ++pos;
    }
    out.push_back(line.substr(start, pos - start));
  }
  return out;
}

SpiceModel parseModel(const std::vector<std::string>& tokens)
{
  if (tokens.size() < 3 || tokens[0].size() < 2 || tokens[0][0] != '.')
    throw std::invalid_argument("malformed .MODEL statement");
  SpiceModel model;
  model.name = upper(tokens[1]);
  std::string fields;
  for (std::size_t i = 2; i < tokens.size(); ++i) {
    if (!fields.empty()) fields.push_back(' ');
    fields += tokens[i];
  }
  std::size_t left = fields.find('('), right = fields.rfind(')');
  std::string type, body;
  if (left == std::string::npos && right == std::string::npos) {
    // ".MODEL name D IS=1n" without parentheses, which ngspice reads as well.
    left = fields.find_first_of(" \t");
    type = fields.substr(0, left);
    if (left != std::string::npos) body = fields.substr(left + 1);
  } else {
    if (left == std::string::npos || right <= left || right + 1 != fields.size())
      throw std::invalid_argument(".MODEL parameters must be enclosed in parentheses");
    type = fields.substr(0, left);
    body = fields.substr(left + 1, right - left - 1);
  }
  while (!type.empty() && (type.back() == ' ' || type.back() == '\t')) type.pop_back();
  model.type = upper(std::move(type));
  if (model.type.empty()) throw std::invalid_argument(".MODEL requires a model type");
  std::ranges::replace(body, ',', ' ');
  for (const auto& field : words(body)) {
    const std::size_t equal = field.find('=');
    if (equal == std::string::npos || equal == 0 || equal + 1 == field.size())
      throw std::invalid_argument(".MODEL field must use NAME=VALUE syntax");
    const std::string key = upper(field.substr(0, equal));
    // MFG and TYPE are text that some vendors add. It is kept as not a number.
    const double value = key == "MFG" || key == "TYPE" ? std::numeric_limits<double>::quiet_NaN()
                                                       : spiceValue(field.substr(equal + 1), {});
    if (!model.values.emplace(key, value).second)
      throw std::invalid_argument("duplicate .MODEL parameter '" + key + "'");
  }
  return model;
}

std::string stripComments(std::string line)
{
  const std::size_t dollar = line.find_first_of("$;");
  if (dollar != std::string::npos) line.resize(dollar);
  for (std::size_t pos = line.find("//"); pos != std::string::npos; pos = line.find("//", pos + 2)) {
    if (pos == 0 || line[pos - 1] == ' ' || line[pos - 1] == '\t') {
      line.resize(pos);
      break;
    }
  }
  while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
    line.pop_back();
  return line;
}

// "R = 1k" as vendor files and KiCad write it becomes the one word "R=1k".
std::string joinAssignments(const std::string& line)
{
  std::string out;
  for (std::size_t i = 0; i < line.size(); ++i) {
    if (line[i] != '=') {
      out += line[i];
      continue;
    }
    while (!out.empty() && (out.back() == ' ' || out.back() == '\t')) out.pop_back();
    out += '=';
    while (i + 1 < line.size() && (line[i + 1] == ' ' || line[i + 1] == '\t')) ++i;
  }
  return out;
}

double modelValue(const SpiceModel& model, const char *key, double fallback)
{
  const auto it = model.values.find(key);
  return it == model.values.end() ? fallback : it->second;
}

void validateModelRange(const SpiceModel& model, const char *key, double minimum, bool strict = false)
{
  const auto it = model.values.find(key);
  if (it != model.values.end() && (strict ? it->second <= minimum : it->second < minimum))
    throw std::invalid_argument(".MODEL " + model.name + " parameter " + key +
                                " is outside the supported physical range");
}

void validateModelLevelOne(const SpiceModel& model)
{
  const auto it = model.values.find("LEVEL");
  if (it != model.values.end() && it->second != 1.0)
    throw std::invalid_argument(".MODEL " + model.name + " only supports LEVEL=1");
}

std::string scoped(const std::string& path, const std::string& local, const std::string& separator)
{
  if (separator != "__" && local.contains(separator))
    throw std::invalid_argument("name '" + local + "' inside .SUBCKT may not contain '" + separator +
                                "'");
  if (path.empty()) return lower(local);
  return lower(path + separator + local);
}

void push(Json& output, Json item)
{
  if (output.size() >= kMaxExpanded)
    throw std::invalid_argument("expanded SPICE circuit exceeds 2048 components");
  output.push_back(std::move(item));
}

const SpiceModel& findModel(const SpiceDeck& deck, const SpiceDefinition& definition,
                            const std::string& name)
{
  const std::string key = upper(name);
  if (auto const it = definition.models.find(key); it != definition.models.end()) return it->second;
  if (auto const it = deck.models.find(key); it != deck.models.end()) return it->second;
  throw std::invalid_argument("unknown local SPICE model '" + name + "'");
}

void expandDefinition(const SpiceDeck& deck, const SpiceDefinition& definition, const std::string& path,
                      const std::vector<std::string>& externalPins,
                      const std::map<std::string, double>& supplied, Json& output, Json& assumptions,
                      std::vector<std::string>& stack, std::size_t depth, const std::string& separator,
                      const SpiceDeviceExpander& device, std::size_t& instances)
{
  if (depth > kMaxDepth) throw std::invalid_argument("nested X depth exceeds 16");
  if (std::ranges::find(stack, definition.name) != stack.end())
    throw std::invalid_argument("recursive .SUBCKT expansion detected at '" + definition.name + "'");
  if (externalPins.size() != definition.pins.size())
    throw std::invalid_argument("pin count does not match .SUBCKT '" + definition.name + "'");
  stack.push_back(definition.name);
  std::map<std::string, std::string> nodeMap;
  for (std::size_t i = 0; i < definition.pins.size(); ++i) nodeMap[definition.pins[i]] = externalPins[i];
  std::map<std::string, double> params = deck.params;
  for (const auto& [key, value] : definition.defaults) params[key] = value;
  for (const auto& [key, value] : supplied) {
    if (!definition.defaults.contains(key))
      throw std::invalid_argument("unknown parameter '" + key + "' for .SUBCKT '" + definition.name +
                                  "'");
    params[key] = value;
  }
  for (const auto& [key, expression] : definition.locals) params[key] = spiceValue(expression, params);
  const auto node = [&](const std::string& original) {
    const std::string key = upper(original);
    if (key == "0") return std::string("0");
    if (auto const it = nodeMap.find(key); it != nodeMap.end()) return it->second;
    if (separator != "__" && key == "GND") return std::string("0");
    const std::string value = scoped(path, key, separator);
    nodeMap.emplace(key, value);
    return value;
  };
  const auto expand = [&](const SpiceDevice& line) {
    if (output.size() >= kMaxExpanded)
      throw std::invalid_argument("expanded SPICE circuit exceeds 2048 components");
    device(line, output);
  };
  for (const auto& line : definition.lines) {
    const auto t = words(line);
    if (t.empty()) continue;
    const std::string instance = upper(t[0]);
    if (instance.size() < 2) throw std::invalid_argument("invalid SPICE element name '" + t[0] + "'");
    const char kind = instance[0];
    const std::string elementName = scoped(path, instance, separator);
    if (kind == 'R' || kind == 'C' || kind == 'L' || kind == 'V' || kind == 'I') {
      const bool dc = (kind == 'V' || kind == 'I') && t.size() == 5 && upper(t[3]) == "DC";
      if (t.size() != (dc ? 5uz : 4uz))
        throw std::invalid_argument("R/C/L/V/I element needs name, two nodes, and one value: '" + t[0] +
                                    "'");
      const double value = spiceValue(t.back(), params);
      push(output, Json{{"name", elementName},
                        {"type", std::string(1, kind)},
                        {"a", node(t[1])},
                        {"b", node(t[2])},
                        {"value", value}});
    } else if (kind == 'E' || kind == 'G') {
      if (t.size() != 6)
        throw std::invalid_argument(
          "E and G elements need name, two output nodes, two control nodes and one gain: '" + t[0] +
          "'. POLY, TABLE, VALUE and other behavioral forms are not supported");
      const auto a = node(t[1]), b = node(t[2]), cp = node(t[3]), cn = node(t[4]);
      push(output, Json{{"name", elementName},
                        {"type", std::string(1, kind)},
                        {"a", a},
                        {"b", b},
                        {"cp", cp},
                        {"cn", cn},
                        {"value", spiceValue(t[5], params)}});
    } else if (kind == 'F' || kind == 'H') {
      if (t.size() != 5)
        throw std::invalid_argument(
          "F and H elements need name, two output nodes, a voltage source and one gain: '" + t[0] +
          "'. POLY and other behavioral forms are not supported");
      const std::string control = upper(t[3]);
      const bool known = control.size() > 1 && control[0] == 'V' &&
                         std::ranges::any_of(definition.lines, [&](const std::string& other) {
                           const auto fields = words(other);
                           return !fields.empty() && upper(fields[0]) == control;
                         });
      if (!known)
        throw std::invalid_argument("'" + t[0] + "' senses the current of an unknown voltage source: '" +
                                    t[3] + "'");
      const auto a = node(t[1]), b = node(t[2]);
      push(output, Json{{"name", elementName},
                        {"type", std::string(1, kind)},
                        {"a", a},
                        {"b", b},
                        {"control", scoped(path, control, separator)},
                        {"value", spiceValue(t[4], params)}});
    } else if (kind == 'D') {
      if (t.size() != 4) throw std::invalid_argument("D element needs name, two nodes, and a model");
      const SpiceModel& model = findModel(deck, definition, t[3]);
      if (model.type != "D") throw std::invalid_argument("D element references a non-diode .MODEL");
      if (device) {
        expand({.kind = 'D',
                .name = elementName,
                .nodes = {node(t[1]), node(t[2])},
                .model = model,
                .instance = {}});
        continue;
      }
      for (const auto& [key, val] : model.values)
        if (key != "IS" && key != "N")
          throw std::invalid_argument("D .MODEL parameter '" + key +
                                      "' is outside the transient subset");
      validateModelRange(model, "IS", 0, true);
      validateModelRange(model, "N", 0, true);
      push(output, Json{{"name", elementName},
                        {"type", "D"},
                        {"model", "diode"},
                        {"a", node(t[1])},
                        {"b", node(t[2])},
                        {"is", modelValue(model, "IS", 1e-14)},
                        {"n", modelValue(model, "N", 1)}});
      assumptions.push_back(
        "SPICE diode uses the transient engine's room-temperature Shockley law; junction charge and "
        "reverse breakdown are not modeled.");
    } else if (kind == 'Q') {
      if (t.size() != 5)
        throw std::invalid_argument("Q element needs collector, base, emitter and model");
      const SpiceModel& model = findModel(deck, definition, t[4]);
      if (model.type != "NPN" && model.type != "PNP")
        throw std::invalid_argument("Q element references a non-BJT .MODEL");
      if (device) {
        expand({.kind = 'Q',
                .name = elementName,
                .nodes = {node(t[1]), node(t[2]), node(t[3])},
                .model = model,
                .instance = {}});
        continue;
      }
      for (const auto& [key, val] : model.values)
        if (key != "IS" && key != "BF" && key != "BR" && key != "VAF" && key != "CJE" && key != "CJC")
          throw std::invalid_argument("Q .MODEL parameter '" + key +
                                      "' is outside the transient subset");
      validateModelRange(model, "IS", 0, true);
      validateModelRange(model, "BF", 0, true);
      validateModelRange(model, "BR", 0, true);
      validateModelRange(model, "VAF", 0);
      validateModelRange(model, "CJE", 0);
      validateModelRange(model, "CJC", 0);
      const std::string c = node(t[1]), b = node(t[2]), e = node(t[3]);
      push(output, Json{{"name", elementName},
                        {"type", "Q"},
                        {"model", lower(model.type)},
                        {"c", c},
                        {"b", b},
                        {"e", e},
                        {"is", modelValue(model, "IS", 1e-14)},
                        {"bf", modelValue(model, "BF", 100)},
                        {"br", modelValue(model, "BR", 1)},
                        {"vaf", modelValue(model, "VAF", 0)}});
      if (modelValue(model, "CJE", 0) > 0)
        push(output, Json{{"name", elementName + "__CBE"},
                          {"type", "C"},
                          {"a", b},
                          {"b", e},
                          {"value", modelValue(model, "CJE", 0)}});
      if (modelValue(model, "CJC", 0) > 0)
        push(output, Json{{"name", elementName + "__CBC"},
                          {"type", "C"},
                          {"a", b},
                          {"b", c},
                          {"value", modelValue(model, "CJC", 0)}});
      assumptions.push_back(
        "BJT model uses Ebers-Moll with optional Early VAF and fixed external CJE/CJC; charge dynamics "
        "and series resistances are omitted unless expressed as explicit R elements.");
    } else if (kind == 'M') {
      if (t.size() < 5)
        throw std::invalid_argument("M element needs drain, gate, source, optional bulk and model");
      std::size_t modelIndex = 4;
      if (t.size() > 4 && !definition.models.contains(upper(t[4])) && !deck.models.contains(upper(t[4])))
        modelIndex = 5;
      if (modelIndex >= t.size() || (!definition.models.contains(upper(t[modelIndex])) &&
                                     !deck.models.contains(upper(t[modelIndex]))))
        throw std::invalid_argument("M element references an unknown .MODEL");
      const bool fourPin = modelIndex == 5;
      if (t.size() < modelIndex + 1) throw std::invalid_argument("M element is missing a model name");
      const SpiceModel& model = findModel(deck, definition, t[modelIndex]);
      if (model.type != "NMOS" && model.type != "PMOS")
        throw std::invalid_argument("M element references a non-MOS .MODEL");
      if (device) {
        std::map<std::string, double> instance;
        for (std::size_t i = modelIndex + 1; i < t.size(); ++i) {
          const std::size_t equal = t[i].find('=');
          if (equal == std::string::npos || equal == 0 || equal + 1 == t[i].size())
            throw std::invalid_argument("MOS instance parameters must use NAME=VALUE");
          const std::string key = upper(t[i].substr(0, equal));
          if (!instance.emplace(key, spiceValue(t[i].substr(equal + 1), params)).second)
            throw std::invalid_argument("duplicate MOS instance parameter '" + key + "'");
        }
        const auto d = node(t[1]), g = node(t[2]), s = node(t[3]);
        expand({.kind = 'M',
                .name = elementName,
                .nodes = {d, g, s, fourPin ? node(t[4]) : s},
                .model = model,
                .instance = std::move(instance)});
        continue;
      }
      for (const auto& [key, val] : model.values)
        if (key != "KP" && key != "VTO" && key != "LAMBDA" && key != "RD" && key != "RS" &&
            key != "CGSO" && key != "CGDO" && key != "CBD" && key != "LEVEL")
          throw std::invalid_argument("M .MODEL parameter '" + key +
                                      "' is outside the transient subset");
      validateModelLevelOne(model);
      validateModelRange(model, "KP", 0);
      validateModelRange(model, "LAMBDA", 0);
      validateModelRange(model, "RD", 0);
      validateModelRange(model, "RS", 0);
      validateModelRange(model, "CGSO", 0);
      validateModelRange(model, "CGDO", 0);
      validateModelRange(model, "CBD", 0);
      const std::string d = node(t[1]), g = node(t[2]), s = node(t[3]);
      const std::string bulk = fourPin ? node(t[4]) : s;
      if (bulk != s)
        throw std::invalid_argument(
          "four-terminal MOS .MODEL expansion requires bulk and source to share a node");
      double w = params.contains("W") ? params.at("W") : 10e-6;
      double l = params.contains("L") ? params.at("L") : 10e-6;
      std::set<std::string> seenDimensions;
      for (std::size_t i = modelIndex + 1; i < t.size(); ++i) {
        const std::size_t equal = t[i].find('=');
        if (equal == std::string::npos || equal == 0 || equal + 1 == t[i].size())
          throw std::invalid_argument("MOS instance parameters must use NAME=VALUE");
        const std::string key = upper(t[i].substr(0, equal));
        if (key != "W" && key != "L")
          throw std::invalid_argument("unsupported MOS instance parameter '" + key + "'");
        if (!seenDimensions.insert(key).second)
          throw std::invalid_argument("duplicate MOS instance parameter '" + key + "'");
        const double dimension = spiceValue(t[i].substr(equal + 1), params);
        if (key == "W") w = dimension;
        else l = dimension;
      }
      if (!std::isfinite(w) || !std::isfinite(l) || w <= 0 || l <= 0)
        throw std::invalid_argument("MOS W and L parameters must be finite and positive");
      const std::string di = elementName + "__di", si = elementName + "__si";
      const double rd = modelValue(model, "RD", 0), rs = modelValue(model, "RS", 0);
      if (rd > 0)
        push(output,
             Json{{"name", elementName + "__RD"}, {"type", "R"}, {"a", d}, {"b", di}, {"value", rd}});
      if (rs > 0)
        push(output,
             Json{{"name", elementName + "__RS"}, {"type", "R"}, {"a", s}, {"b", si}, {"value", rs}});
      push(output, Json{{"name", elementName},
                        {"type", "M"},
                        {"model", lower(model.type)},
                        {"d", rd > 0 ? di : d},
                        {"g", g},
                        {"s", rs > 0 ? si : s},
                        {"bulk", rs > 0 ? si : s},
                        {"kp", modelValue(model, "KP", 1e-3)},
                        {"vto", modelValue(model, "VTO", model.type == "PMOS" ? -1 : 1)},
                        {"lambda", modelValue(model, "LAMBDA", 0)},
                        {"w", w},
                        {"l", l}});
      if (modelValue(model, "CGSO", 0) > 0)
        push(output, Json{{"name", elementName + "__CGS"},
                          {"type", "C"},
                          {"a", g},
                          {"b", rs > 0 ? si : s},
                          {"value", modelValue(model, "CGSO", 0) * w}});
      if (modelValue(model, "CGDO", 0) > 0)
        push(output, Json{{"name", elementName + "__CGD"},
                          {"type", "C"},
                          {"a", g},
                          {"b", rd > 0 ? di : d},
                          {"value", modelValue(model, "CGDO", 0) * w}});
      if (modelValue(model, "CBD", 0) > 0)
        push(output, Json{{"name", elementName + "__CBD"},
                          {"type", "C"},
                          {"a", rd > 0 ? di : d},
                          {"b", rs > 0 ? si : s},
                          {"value", modelValue(model, "CBD", 0)}});
      assumptions.push_back(
        "MOS expansion uses Level-1 channel behavior with LAMBDA, explicit RD/RS, and fixed "
        "CGSO/CGDO/CBD capacitances; bulk diode and nonlinear charge are omitted.");
    } else if (kind == 'X') {
      if (t.size() < 3)
        throw std::invalid_argument("X element requires instance, pins, and subcircuit name");
      std::size_t subcktIndex = t.size();
      for (std::size_t i = t.size() - 1; i >= 2; --i) {
        if (deck.definitions.contains(upper(t[i]))) {
          subcktIndex = i;
          break;
        }
        if (i == 2) break;
      }
      if (subcktIndex == t.size())
        throw std::invalid_argument("X element references unknown .SUBCKT '" + t.back() + "'");
      const SpiceDefinition& child = deck.definitions.at(upper(t[subcktIndex]));
      const std::size_t pinStart = 1;
      if (subcktIndex - pinStart != child.pins.size())
        throw std::invalid_argument("X element pin count does not match declared ports");
      std::vector<std::string> childPins;
      childPins.reserve(child.pins.size());
      for (std::size_t p = 0; p < child.pins.size(); ++p) childPins.push_back(node(t[pinStart + p]));
      std::map<std::string, double> childParams;
      for (std::size_t p = subcktIndex + 1; p < t.size(); ++p) {
        if (upper(t[p]) == "PARAMS:" || upper(t[p]) == "PARAMS") continue;
        const std::size_t equal = t[p].find('=');
        if (equal == std::string::npos || equal == 0 || equal + 1 == t[p].size())
          throw std::invalid_argument("X instance parameter must use NAME=VALUE");
        const std::string key = upper(t[p].substr(0, equal));
        if (!childParams.emplace(key, spiceValue(t[p].substr(equal + 1), params)).second)
          throw std::invalid_argument("duplicate X instance parameter '" + key + "'");
      }
      if (++instances > kMaxInstances)
        throw std::invalid_argument("expanded SPICE circuit exceeds 16384 subcircuit instances");
      expandDefinition(deck, child, elementName, childPins, childParams, output, assumptions, stack,
                       depth + 1, separator, device, instances);
    } else throw std::invalid_argument("unsupported SPICE element type in '" + t[0] + "'");
  }
  stack.pop_back();
}

}  // namespace

SpiceDeck parseSubcircuits(const std::string& source)
{
  if (source.empty() || source.size() > kMaxSource)
    throw std::invalid_argument("SPICE text must contain 1..1048576 bytes");
  std::vector<std::string> lines;
  std::size_t start = 0;
  while (start <= source.size()) {
    const std::size_t end = source.find('\n', start);
    const std::size_t stop = end == std::string::npos ? source.size() : end;
    std::string line = stripComments(source.substr(start, stop - start));
    if (line.size() > kMaxLine) throw std::invalid_argument("SPICE line exceeds 4096 bytes");
    if (!line.empty()) {
      const std::size_t first = line.find_first_not_of(" \t");
      if (first == std::string::npos || line[first] == '*') {
        // Ignore blank lines and full-line SPICE comments.
      } else if (line[first] == '+') {
        if (lines.empty()) throw std::invalid_argument("SPICE continuation has no preceding statement");
        lines.back() += " " + line.substr(first + 1);
      } else lines.push_back(line.substr(first));
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }

  for (auto& line : lines) line = joinAssignments(line);

  SpiceDeck deck;
  SpiceDefinition *current = nullptr;
  for (const auto& line : lines) {
    const auto token = words(line);
    if (token.empty()) continue;
    const std::string directive = upper(token[0]);
    if (directive == ".SUBCKT") {
      if (current) throw std::invalid_argument("nested .SUBCKT declarations are not supported");
      if (token.size() < 3) throw std::invalid_argument(".SUBCKT requires a name and at least one pin");
      if (deck.definitions.size() >= kMaxDefinitions)
        throw std::invalid_argument("too many .SUBCKT definitions");
      SpiceDefinition definition;
      definition.name = upper(token[1]);
      bool params = false;
      for (std::size_t i = 2; i < token.size(); ++i) {
        const std::string word = upper(token[i]);
        if (word == "PARAMS:" || word == "PARAMS") {
          params = true;
          continue;
        }
        const std::size_t equal = token[i].find('=');
        if (equal != std::string::npos) {
          params = true;
          const std::string key = upper(token[i].substr(0, equal));
          if (key.empty() || equal + 1 == token[i].size())
            throw std::invalid_argument("invalid .SUBCKT default parameter");
          if (!definition.defaults.emplace(key, spiceValue(token[i].substr(equal + 1), deck.params))
                 .second)
            throw std::invalid_argument("duplicate .SUBCKT parameter '" + key + "'");
        } else {
          if (params) throw std::invalid_argument(".SUBCKT pin cannot follow parameter declarations");
          const std::string pin = upper(token[i]);
          if (pin == "0") throw std::invalid_argument("ground cannot be a .SUBCKT port name");
          if (std::ranges::find(definition.pins, pin) != definition.pins.end())
            throw std::invalid_argument("duplicate .SUBCKT pin '" + pin + "'");
          definition.pins.push_back(pin);
        }
      }
      if (definition.pins.empty()) throw std::invalid_argument(".SUBCKT must declare at least one pin");
      const std::string key = definition.name;
      auto [it, inserted] = deck.definitions.emplace(key, std::move(definition));
      if (!inserted) throw std::invalid_argument("duplicate .SUBCKT '" + key + "'");
      current = &it->second;
    } else if (directive == ".ENDS") {
      if (!current) throw std::invalid_argument(".ENDS has no matching .SUBCKT");
      if (token.size() > 2 || (token.size() == 2 && upper(token[1]) != current->name))
        throw std::invalid_argument(".ENDS name does not match .SUBCKT");
      current = nullptr;
    } else if (directive == ".MODEL") {
      SpiceModel model = parseModel(token);
      auto& dest = current ? current->models : deck.models;
      if (!dest.emplace(model.name, std::move(model)).second)
        throw std::invalid_argument("duplicate .MODEL declaration");
    } else if (directive == ".PARAM") {
      if (token.size() < 2) throw std::invalid_argument("Empty .PARAM declaration");
      for (std::size_t i = 1; i < token.size(); ++i) {
        const std::size_t equal = token[i].find('=');
        if (equal == std::string::npos || equal == 0 || equal + 1 == token[i].size())
          throw std::invalid_argument(".PARAM field must use NAME=VALUE syntax");
        const std::string key = upper(token[i].substr(0, equal));
        const auto expression = token[i].substr(equal + 1);
        if (current) {
          if (current->defaults.contains(key) ||
              std::ranges::any_of(current->locals,
                                  [&](const auto& entry) { return entry.first == key; }))
            throw std::invalid_argument("Duplicate local .PARAM " + key);
          current->locals.emplace_back(key, expression);
        } else if (!deck.params.emplace(key, spiceValue(expression, deck.params)).second)
          throw std::invalid_argument("duplicate .PARAM '" + key + "'");
      }
    } else if (!directive.empty() && directive[0] == '.') {
      if (directive == ".END" || directive == ".TITLE") continue;
      throw std::invalid_argument("unsupported SPICE directive '" + token[0] + "'");
    } else {
      if (!current)
        throw std::invalid_argument("top-level SPICE elements must be supplied as JSON components");
      current->lines.push_back(line);
    }
  }
  if (current) throw std::invalid_argument(".SUBCKT '" + current->name + "' has no .ENDS");
  return deck;
}

void flattenSubcircuit(const SpiceDeck& deck, const std::string& name, const std::string& instance,
                       const std::vector<std::string>& pins, const std::map<std::string, double>& params,
                       Json& output, Json& assumptions, const std::string& separator,
                       const SpiceDeviceExpander& device)
{
  const auto it = deck.definitions.find(upper(name));
  if (it == deck.definitions.end()) throw std::invalid_argument("unknown .SUBCKT '" + upper(name) + "'");
  std::vector<std::string> stack;
  std::size_t instances = 0;
  expandDefinition(deck, it->second, instance, pins, params, output, assumptions, stack, 0, separator,
                   device, instances);
}

Json inspectSubcircuits(const SpiceDeck& deck)
{
  Json defs = Json::array();
  const auto modelJson = [](const SpiceModel& model) {
    Json values = Json::object();
    for (const auto& [name, value] : model.values)
      if (!std::isnan(value)) values[lower(name)] = value;  // MFG and TYPE are text
    return Json{{"name", lower(model.name)}, {"type", lower(model.type)}, {"values", std::move(values)}};
  };
  for (const auto& [key, definition] : deck.definitions) {
    Json pins = Json::array(), params = Json::array(), elements = Json::array();
    for (const auto& pin : definition.pins) pins.push_back(lower(pin));
    for (const auto& [name, value] : definition.defaults)
      params.push_back({{"name", lower(name)}, {"default", value}});
    for (const auto& line : definition.lines) elements.push_back(line);
    Json models = Json::array();
    for (const auto& [name, model] : definition.models) models.push_back(modelJson(model));
    defs.push_back({{"name", lower(definition.name)},
                    {"pins", std::move(pins)},
                    {"params", std::move(params)},
                    {"models", std::move(models)},
                    {"components", std::move(elements)}});
  }
  Json models = Json::array();
  for (const auto& [name, model] : deck.models) models.push_back(modelJson(model));
  return Json{{"subcircuits", std::move(defs)}, {"models", std::move(models)}};
}

}  // namespace scadagent::eda
