#include "subckt.h"

#include "../transient/transient.h"
#include "agent.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

constexpr std::size_t kMaxSource = 1024uz * 1024;
constexpr std::size_t kMaxLine = 4096;
constexpr std::size_t kMaxDefinitions = 128;
constexpr std::size_t kMaxExpanded = 2048;
constexpr std::size_t kMaxDepth = 16;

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
    while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t') ++pos;
    out.push_back(line.substr(start, pos - start));
  }
  return out;
}

double parseNumber(std::string token)
{
  if (token.empty()) throw std::invalid_argument("SPICE numeric value is empty");
  std::string suffix;
  std::size_t end = token.size();
  while (end > 0 && ((token[end - 1] >= 'a' && token[end - 1] <= 'z') ||
                     (token[end - 1] >= 'A' && token[end - 1] <= 'Z')))
    --end;
  suffix = lower(token.substr(end));
  std::string const number = token.substr(0, end);
  if (number.empty()) throw std::invalid_argument("SPICE numeric value must start with a number");
  std::size_t consumed = 0;
  double value = 0;
  try {
    value = std::stod(number, &consumed);
  } catch (const std::exception&) {
    throw std::invalid_argument("invalid SPICE numeric value '" + token + "'");
  }
  if (consumed != number.size() || !std::isfinite(value))
    throw std::invalid_argument("invalid or non-finite SPICE numeric value '" + token + "'");
  double scale = 1.0;
  if (suffix.empty()) scale = 1;
  else if (suffix == "t") scale = 1e12;
  else if (suffix == "g") scale = 1e9;
  else if (suffix == "meg") scale = 1e6;
  else if (suffix == "k") scale = 1e3;
  else if (suffix == "m") scale = 1e-3;
  else if (suffix == "u") scale = 1e-6;
  else if (suffix == "n") scale = 1e-9;
  else if (suffix == "p") scale = 1e-12;
  else if (suffix == "f") scale = 1e-15;
  else throw std::invalid_argument("unsupported SPICE scale suffix '" + suffix + "'");
  value *= scale;
  if (!std::isfinite(value)) throw std::invalid_argument("SPICE numeric value out of range");
  return value;
}

std::string substitute(const std::string& token, const std::map<std::string, double>& params)
{
  if (token.size() >= 3 && token.front() == '{' && token.back() == '}') {
    const auto it = params.find(upper(token.substr(1, token.size() - 2)));
    if (it == params.end())
      throw std::invalid_argument("undefined subcircuit parameter '" + token + "'");
    char buffer[64];
    const auto [end, error] =
      std::to_chars(buffer, buffer + sizeof(buffer), it->second, std::chars_format::general,
                    std::numeric_limits<double>::max_digits10);
    if (error != std::errc{})
      throw std::invalid_argument("cannot format subcircuit parameter '" + token + "'");
    return {buffer, end};
  }
  return token;
}

struct Model {
  std::string name;
  std::string type;
  std::map<std::string, double> values;
};

struct Definition {
  std::string name;
  std::vector<std::string> pins;
  std::map<std::string, double> defaults;
  std::vector<std::string> lines;
  std::map<std::string, Model> models;
};

struct Deck {
  std::map<std::string, Definition> definitions;
  std::map<std::string, Model> models;
  std::map<std::string, double> params;
};

Model parseModel(const std::vector<std::string>& tokens)
{
  if (tokens.size() < 3 || tokens[0].size() < 2 || tokens[0][0] != '.')
    throw std::invalid_argument("malformed .MODEL statement");
  Model model;
  model.name = upper(tokens[1]);
  std::string fields;
  for (std::size_t i = 2; i < tokens.size(); ++i) {
    if (!fields.empty()) fields.push_back(' ');
    fields += tokens[i];
  }
  const std::size_t left = fields.find('('), right = fields.rfind(')');
  if (left == std::string::npos || right <= left || right + 1 != fields.size())
    throw std::invalid_argument(".MODEL parameters must be enclosed in parentheses");
  std::string type = fields.substr(0, left);
  while (!type.empty() && (type.back() == ' ' || type.back() == '\t')) type.pop_back();
  model.type = upper(std::move(type));
  if (model.type.empty()) throw std::invalid_argument(".MODEL requires a model type");
  std::string body = fields.substr(left + 1, right - left - 1);
  std::ranges::replace(body, ',', ' ');
  for (const auto& field : words(body)) {
    const std::size_t equal = field.find('=');
    if (equal == std::string::npos || equal == 0 || equal + 1 == field.size())
      throw std::invalid_argument(".MODEL field must use NAME=VALUE syntax");
    const std::string key = upper(field.substr(0, equal));
    if (!model.values.emplace(key, parseNumber(field.substr(equal + 1))).second)
      throw std::invalid_argument("duplicate .MODEL parameter '" + key + "'");
  }
  return model;
}

std::string stripComments(std::string line)
{
  const std::size_t dollar = line.find('$');
  if (dollar != std::string::npos) line.resize(dollar);
  while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t'))
    line.pop_back();
  return line;
}

Deck parseDeck(const std::string& source)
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

  Deck deck;
  Definition *current = nullptr;
  for (const auto& line : lines) {
    const auto token = words(line);
    if (token.empty()) continue;
    const std::string directive = upper(token[0]);
    if (directive == ".SUBCKT") {
      if (current) throw std::invalid_argument("nested .SUBCKT declarations are not supported");
      if (token.size() < 3) throw std::invalid_argument(".SUBCKT requires a name and at least one pin");
      if (deck.definitions.size() >= kMaxDefinitions)
        throw std::invalid_argument("too many .SUBCKT definitions");
      Definition definition;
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
          if (!definition.defaults.emplace(key, parseNumber(token[i].substr(equal + 1))).second)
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
      Model model = parseModel(token);
      auto& dest = current ? current->models : deck.models;
      if (!dest.emplace(model.name, std::move(model)).second)
        throw std::invalid_argument("duplicate .MODEL declaration");
    } else if (directive == ".PARAM") {
      if (current) throw std::invalid_argument("use .SUBCKT PARAMS: for local parameters");
      for (std::size_t i = 1; i < token.size(); ++i) {
        const std::size_t equal = token[i].find('=');
        if (equal == std::string::npos || equal == 0 || equal + 1 == token[i].size())
          throw std::invalid_argument(".PARAM field must use NAME=VALUE syntax");
        const std::string key = upper(token[i].substr(0, equal));
        if (!deck.params.emplace(key, parseNumber(token[i].substr(equal + 1))).second)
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

double modelValue(const Model& model, const char *key, double fallback)
{
  const auto it = model.values.find(key);
  return it == model.values.end() ? fallback : it->second;
}

void validateModelRange(const Model& model, const char *key, double minimum, bool strict = false)
{
  const auto it = model.values.find(key);
  if (it != model.values.end() && (strict ? it->second <= minimum : it->second < minimum))
    throw std::invalid_argument(".MODEL " + model.name + " parameter " + key +
                                " is outside the supported physical range");
}

void validateModelLevelOne(const Model& model)
{
  const auto it = model.values.find("LEVEL");
  if (it != model.values.end() && it->second != 1.0)
    throw std::invalid_argument(".MODEL " + model.name + " only supports LEVEL=1");
}

std::string scoped(const std::string& path, const std::string& local)
{
  if (path.empty()) return lower(local);
  return lower(path + "__" + local);
}

void push(Json& output, Json item)
{
  if (output.size() >= kMaxExpanded)
    throw std::invalid_argument("expanded SPICE circuit exceeds 2048 components");
  output.push_back(std::move(item));
}

const Model& findModel(const Deck& deck, const Definition& definition, const std::string& name)
{
  const std::string key = upper(name);
  if (auto const it = definition.models.find(key); it != definition.models.end()) return it->second;
  if (auto const it = deck.models.find(key); it != deck.models.end()) return it->second;
  throw std::invalid_argument("unknown local SPICE model '" + name + "'");
}

void expandDefinition(const Deck& deck, const Definition& definition, const std::string& path,
                      const std::vector<std::string>& externalPins,
                      const std::map<std::string, double>& supplied, Json& output, Json& assumptions,
                      std::vector<std::string>& stack, std::size_t depth)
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
  const auto node = [&](const std::string& original) {
    const std::string key = upper(original);
    if (key == "0") return std::string("0");
    if (auto const it = nodeMap.find(key); it != nodeMap.end()) return it->second;
    const std::string value = scoped(path, key);
    nodeMap.emplace(key, value);
    return value;
  };
  for (const auto& line : definition.lines) {
    const auto t = words(line);
    if (t.empty()) continue;
    const std::string instance = upper(t[0]);
    if (instance.size() < 2) throw std::invalid_argument("invalid SPICE element name '" + t[0] + "'");
    const char kind = instance[0];
    const std::string elementName = scoped(path, instance);
    if (kind == 'R' || kind == 'C' || kind == 'L' || kind == 'V' || kind == 'I') {
      if (t.size() != 4)
        throw std::invalid_argument("R/C/L/V/I element needs name, two nodes, and one value");
      const double value = parseNumber(substitute(t[3], params));
      push(output, Json{{"name", elementName},
                        {"type", std::string(1, kind)},
                        {"a", node(t[1])},
                        {"b", node(t[2])},
                        {"value", value}});
    } else if (kind == 'D') {
      if (t.size() != 4) throw std::invalid_argument("D element needs name, two nodes, and a model");
      const Model& model = findModel(deck, definition, t[3]);
      if (model.type != "D") throw std::invalid_argument("D element references a non-diode .MODEL");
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
      const Model& model = findModel(deck, definition, t[4]);
      if (model.type != "NPN" && model.type != "PNP")
        throw std::invalid_argument("Q element references a non-BJT .MODEL");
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
      const Model& model = findModel(deck, definition, t[modelIndex]);
      if (model.type != "NMOS" && model.type != "PMOS")
        throw std::invalid_argument("M element references a non-MOS .MODEL");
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
        const double dimension = parseNumber(substitute(t[i].substr(equal + 1), params));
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
      if (t.size() < 4)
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
      const Definition& child = deck.definitions.at(upper(t[subcktIndex]));
      const std::size_t pinStart = 1;
      if (subcktIndex - pinStart < child.pins.size())
        throw std::invalid_argument("X element has too few pins");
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
        if (!childParams.emplace(key, parseNumber(substitute(t[p].substr(equal + 1), params))).second)
          throw std::invalid_argument("duplicate X instance parameter '" + key + "'");
      }
      expandDefinition(deck, child, elementName, childPins, childParams, output, assumptions, stack,
                       depth + 1);
    } else throw std::invalid_argument("unsupported SPICE element type in '" + t[0] + "'");
  }
  stack.pop_back();
}

Json inspect(const Deck& deck)
{
  Json defs = Json::array();
  const auto modelJson = [](const Model& model) {
    Json values = Json::object();
    for (const auto& [name, value] : model.values) values[lower(name)] = value;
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

std::vector<std::string> jsonPins(const Json& input, std::size_t expected)
{
  if (!input.is_array() || input.size() != expected)
    throw std::invalid_argument("pins must be an array matching the .SUBCKT port count");
  std::vector<std::string> result;
  for (const auto& pin : input) {
    if (!pin.is_string() || pin.get<std::string>().empty() || pin.get<std::string>().size() > 128)
      throw std::invalid_argument("each pin must be a non-empty string of at most 128 bytes");
    const std::string value = pin.get<std::string>();
    if (value.find_first_of("\r\n") != std::string::npos || value.find('\0') != std::string::npos)
      throw std::invalid_argument("pin names cannot contain control characters");
    result.push_back(value);
  }
  return result;
}

}  // namespace

Json subckt(const Json& args)
{
  if (!args.is_object() || !args.contains("action") || !args["action"].is_string() ||
      !args.contains("text") || !args["text"].is_string())
    throw std::invalid_argument("subckt requires action and raw SPICE text");
  const std::string action = lower(args["action"].get<std::string>());
  const Deck deck = parseDeck(args["text"].get<std::string>());
  if (action == "inspect") return inspect(deck);
  if (action != "expand" && action != "simulate")
    throw std::invalid_argument("subckt action must be inspect, expand, or simulate");

  Json output = Json::array(), assumptions = Json::array();
  std::vector<std::string> stack;
  Json subcktNames = Json::array();
  if (action == "expand") {
    if (!args.contains("name") || !args["name"].is_string())
      throw std::invalid_argument("expand requires subcircuit name");
    const std::string key = upper(args["name"].get<std::string>());
    const auto it = deck.definitions.find(key);
    if (it == deck.definitions.end()) throw std::invalid_argument("unknown .SUBCKT '" + key + "'");
    const auto pins = jsonPins(args.value("pins", Json()), it->second.pins.size());
    std::string instance = key;
    if (args.contains("instance")) {
      if (!args["instance"].is_string() || args["instance"].get<std::string>().empty())
        throw std::invalid_argument("instance must be a non-empty string");
      instance = upper(args["instance"].get<std::string>());
    }
    std::map<std::string, double> params;
    if (args.contains("params")) {
      if (!args["params"].is_object()) throw std::invalid_argument("params must be an object");
      for (const auto& [name, value] : args["params"].items()) {
        if (!value.is_number() || !std::isfinite(value.get<double>()))
          throw std::invalid_argument("subcircuit parameter values must be finite numbers");
        params[upper(name)] = value.get<double>();
      }
    }
    expandDefinition(deck, it->second, instance, pins, params, output, assumptions, stack, 0);
    return Json{{"subcircuit", lower(key)},
                {"components", std::move(output)},
                {"assumptions", std::move(assumptions)}};
  }

  if (!args.contains("components") || !args["components"].is_array())
    throw std::invalid_argument(
      "simulate requires a components array containing top-level parts and X instances");
  for (std::size_t i = 0; i < args["components"].size(); ++i) {
    const Json& component = args["components"][i];
    if (!component.is_object() || !component.contains("type") || !component["type"].is_string())
      throw std::invalid_argument("top-level components must be objects with a type");
    if (upper(component["type"].get<std::string>()) != "X") {
      push(output, component);
      continue;
    }
    if (!component.contains("subckt") || !component["subckt"].is_string() || !component.contains("pins"))
      throw std::invalid_argument("top-level X component requires subckt and ordered pins");
    const std::string key = upper(component["subckt"].get<std::string>());
    const auto it = deck.definitions.find(key);
    if (it == deck.definitions.end()) throw std::invalid_argument("unknown .SUBCKT '" + key + "'");
    const std::string instance = component.contains("name") && component["name"].is_string()
                                   ? upper(component["name"].get<std::string>())
                                   : "X" + std::to_string(i + 1);
    const auto pins = jsonPins(component["pins"], it->second.pins.size());
    std::map<std::string, double> params;
    if (component.contains("params")) {
      if (!component["params"].is_object()) throw std::invalid_argument("X params must be an object");
      for (const auto& [name, value] : component["params"].items()) {
        if (!value.is_number() || !std::isfinite(value.get<double>()))
          throw std::invalid_argument("X parameter values must be finite numbers");
        params[upper(name)] = value.get<double>();
      }
    }
    expandDefinition(deck, it->second, instance, pins, params, output, assumptions, stack, 0);
    subcktNames.push_back(lower(key));
  }
  Json transientArgs = args;
  transientArgs.erase("action");
  transientArgs.erase("text");
  transientArgs["components"] = std::move(output);
  Json result = transient(transientArgs);
  result["subcircuits"] = std::move(subcktNames);
  result["assumptions"] = std::move(assumptions);
  return result;
}

}  // namespace scadagent::eda
