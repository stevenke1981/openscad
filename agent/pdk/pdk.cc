#include "pdk.h"

#include "../bsim/bsim.h"
#include "agent.h"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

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

bool safeName(std::string_view text)
{
  if (text.empty() || text.size() > 64) return false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
          (i > 0 && c >= '0' && c <= '9')))
      return false;
  }
  return true;
}

std::string trim(std::string_view text)
{
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r'))
    text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
    text.remove_suffix(1);
  return std::string(text);
}

double scaled(double value, std::string_view suffix)
{
  const std::string unit = lower(std::string(suffix));
  double multiplier = 1;
  if (unit.empty()) multiplier = 1;
  else if (unit == "t") multiplier = 1e12;
  else if (unit == "g") multiplier = 1e9;
  else if (unit == "meg") multiplier = 1e6;
  else if (unit == "k") multiplier = 1e3;
  else if (unit == "m") multiplier = 1e-3;
  else if (unit == "u") multiplier = 1e-6;
  else if (unit == "n") multiplier = 1e-9;
  else if (unit == "p") multiplier = 1e-12;
  else if (unit == "f") multiplier = 1e-15;
  else throw std::invalid_argument("unsupported PDK numeric suffix");
  value *= multiplier;
  if (!std::isfinite(value) || std::abs(value) > 1e100)
    throw std::invalid_argument("PDK numeric value is outside its bounded range");
  return value;
}

class Expression
{
public:
  using Resolve = double (*)(const std::string&, void *);
  Expression(std::string_view text, Resolve resolve, void *context)
    : text(text), resolve(resolve), context(context)
  {
  }
  double parse()
  {
    const double value = sum();
    spaces();
    if (position != text.size())
      throw std::invalid_argument("unsupported token in PDK parameter expression");
    if (!std::isfinite(value) || std::abs(value) > 1e100)
      throw std::invalid_argument("PDK expression result is outside its bounded range");
    return value;
  }

private:
  void spaces()
  {
    while (position < text.size() && (text[position] == ' ' || text[position] == '\t')) ++position;
  }
  bool take(char c)
  {
    spaces();
    if (position < text.size() && text[position] == c) {
      ++position;
      return true;
    }
    return false;
  }
  double sum()
  {
    double value = product();
    for (;;) {
      if (take('+')) value += product();
      else if (take('-')) value -= product();
      else return value;
      if (!std::isfinite(value) || std::abs(value) > 1e100)
        throw std::invalid_argument("PDK expression overflows its bounded range");
    }
  }
  double product()
  {
    double value = atom();
    for (;;) {
      if (take('*')) value *= atom();
      else if (take('/')) {
        const double divisor = atom();
        if (divisor == 0) throw std::invalid_argument("division by zero in PDK expression");
        value /= divisor;
      } else return value;
      if (!std::isfinite(value) || std::abs(value) > 1e100)
        throw std::invalid_argument("PDK expression overflows its bounded range");
    }
  }
  int depth = 0;
  double atom()
  {
    if (++depth > 24) throw std::invalid_argument("PDK expression nesting exceeds 24");
    const auto value = operand();
    --depth;
    return value;
  }
  double operand()
  {
    spaces();
    if (take('+')) return atom();
    if (take('-')) return -atom();
    if (take('(')) {
      const double value = sum();
      if (!take(')')) throw std::invalid_argument("unclosed parenthesis in PDK expression");
      return value;
    }
    if (position == text.size()) throw std::invalid_argument("missing PDK expression operand");
    const auto first = static_cast<unsigned char>(text[position]);
    if ((first >= '0' && first <= '9') || first == '.') {
      double value = 0;
      const char *begin = text.data() + position;
      const char *end = text.data() + text.size();
      const auto parsed = std::from_chars(begin, end, value, std::chars_format::general);
      if (parsed.ec != std::errc{} || parsed.ptr == begin || !std::isfinite(value))
        throw std::invalid_argument("invalid number in PDK expression");
      position = static_cast<std::size_t>(parsed.ptr - text.data());
      const std::size_t suffixStart = position;
      while (position < text.size()) {
        const auto c = static_cast<unsigned char>(text[position]);
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))) break;
        ++position;
      }
      return scaled(value, text.substr(suffixStart, position - suffixStart));
    }
    const std::size_t start = position;
    while (position < text.size()) {
      const auto c = static_cast<unsigned char>(text[position]);
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (position > start && c >= '0' && c <= '9') || c == '_'))
        break;
      ++position;
    }
    if (position == start) throw std::invalid_argument("unsupported character in PDK expression");
    return resolve(upper(std::string(text.substr(start, position - start))), context);
  }
  std::string_view text;
  std::size_t position = 0;
  Resolve resolve;
  void *context;
};

using Assignments = std::map<std::string, std::string>;
struct Resolver {
  const Assignments& params;
  std::set<std::string> active;
  std::map<std::string, double> cache;
  static double call(const std::string& key, void *context)
  {
    auto& self = *static_cast<Resolver *>(context);
    if (const auto value = self.cache.find(key); value != self.cache.end()) return value->second;
    if (self.active.size() >= 16)
      throw std::invalid_argument("PDK parameter dependency depth exceeds 16");
    const auto it = self.params.find(key);
    if (it == self.params.end()) throw std::invalid_argument("unknown PDK parameter '" + key + "'");
    if (!self.active.insert(key).second)
      throw std::invalid_argument("cyclic PDK parameter '" + key + "'");
    const std::string_view value(it->second);
    const bool brace = value.size() >= 2 && value.front() == '{' && value.back() == '}';
    const auto expression = brace ? value.substr(1, value.size() - 2) : value;
    const double result = Expression(expression, call, context).parse();
    self.active.erase(key);
    self.cache.emplace(key, result);
    return result;
  }
  double eval(std::string_view value)
  {
    const bool brace = value.size() >= 2 && value.front() == '{' && value.back() == '}';
    return Expression(brace ? value.substr(1, value.size() - 2) : value, call, this).parse();
  }
};

std::vector<std::pair<std::string, std::string>> assignments(std::string_view text)
{
  std::vector<std::pair<std::string, std::string>> result;
  std::size_t pos = 0;
  while (pos < text.size()) {
    while (pos < text.size() &&
           (text[pos] == ' ' || text[pos] == '\t' || text[pos] == '(' || text[pos] == ')'))
      ++pos;
    if (pos == text.size()) break;
    const std::size_t keyStart = pos;
    while (pos < text.size()) {
      const auto c = static_cast<unsigned char>(text[pos]);
      if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || (c >= '0' && c <= '9')))
        break;
      ++pos;
    }
    if (pos == keyStart || pos - keyStart > 64)
      throw std::invalid_argument("invalid PDK assignment name");
    const std::string key = upper(std::string(text.substr(keyStart, pos - keyStart)));
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
    if (pos == text.size() || text[pos] != '=')
      throw std::invalid_argument("PDK assignment requires NAME=VALUE");
    ++pos;
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
    if (pos == text.size()) throw std::invalid_argument("PDK assignment value is missing");
    const std::size_t valueStart = pos;
    if (text[pos] == '{') {
      int depth = 0;
      do {
        if (text[pos] == '{') ++depth;
        else if (text[pos] == '}') --depth;
        ++pos;
        if (pos == text.size() && depth != 0)
          throw std::invalid_argument("unclosed PDK brace expression");
        if (depth > 1) throw std::invalid_argument("nested PDK braces are unsupported");
      } while (depth > 0);
    } else {
      while (pos < text.size() && text[pos] != ' ' && text[pos] != '\t' && text[pos] != ')') ++pos;
    }
    result.emplace_back(key, std::string(text.substr(valueStart, pos - valueStart)));
    if (result.size() > 256) throw std::invalid_argument("PDK statement exceeds 256 assignments");
  }
  return result;
}

struct ModelCard {
  std::string name;
  std::string type;
  std::string corner;
  Assignments fields;
};

struct Library {
  Assignments globalParams;
  std::map<std::string, Assignments> cornerParams;
  std::vector<ModelCard> models;
  std::set<std::string> corners;
};

std::string firstWord(std::string_view& text)
{
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  const auto end = text.find_first_of(" \t(");
  const auto count = end == std::string_view::npos ? text.size() : end;
  const std::string result(text.substr(0, count));
  text.remove_prefix(count);
  return result;
}

Library parseLibrary(const std::string& source)
{
  if (source.empty() || source.size() > 256uz * 1024)
    throw std::invalid_argument("PDK source must contain 1..262144 bytes");
  for (const unsigned char c : source)
    if ((c < 0x20 && c != '\n' && c != '\r' && c != '\t') || c == 0x7f)
      throw std::invalid_argument("PDK source contains a control character");
  Library lib;
  std::vector<std::string> logical;
  std::size_t start = 0;
  while (start <= source.size()) {
    const auto end = source.find('\n', start);
    std::string line = trim(std::string_view(source).substr(
      start, end == std::string::npos ? source.size() - start : end - start));
    if (line.size() > 4096) throw std::invalid_argument("PDK line exceeds 4096 bytes");
    if (!line.empty() && line.front() != '*') {
      if (line.front() == '+') {
        if (logical.empty()) throw std::invalid_argument("PDK continuation has no preceding statement");
        logical.back() += " " + trim(std::string_view(line).substr(1));
      } else logical.push_back(std::move(line));
      if (logical.size() > 2048) throw std::invalid_argument("PDK source exceeds 2048 statements");
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  std::string activeCorner;
  for (const auto& line : logical) {
    std::string_view text(line);
    const std::string directive = upper(firstWord(text));
    if (directive == ".LIB") {
      if (!activeCorner.empty()) throw std::invalid_argument("nested .lib sections are unsupported");
      const std::string corner = upper(firstWord(text));
      if (!safeName(corner) || !trim(text).empty())
        throw std::invalid_argument(".lib requires one safe corner name");
      activeCorner = corner;
      if (!lib.corners.insert(corner).second) throw std::invalid_argument("duplicate PDK corner");
    } else if (directive == ".ENDL") {
      if (activeCorner.empty()) throw std::invalid_argument(".endl without an open .lib section");
      const std::string closeName = upper(firstWord(text));
      if (!closeName.empty() && closeName != activeCorner)
        throw std::invalid_argument(".endl corner does not match .lib");
      if (!trim(text).empty()) throw std::invalid_argument(".endl has unsupported arguments");
      activeCorner.clear();
    } else if (directive == ".PARAM") {
      auto& target = activeCorner.empty() ? lib.globalParams : lib.cornerParams[activeCorner];
      for (auto& [key, value] : assignments(text)) {
        if (!target.emplace(key, std::move(value)).second)
          throw std::invalid_argument("duplicate PDK .param '" + key + "'");
      }
    } else if (directive == ".MODEL") {
      const std::string name = upper(firstWord(text));
      const std::string type = upper(firstWord(text));
      if (!safeName(name) || (type != "NMOS" && type != "PMOS"))
        throw std::invalid_argument("PDK subset accepts named NMOS/PMOS .model cards only");
      ModelCard model{.name = name, .type = type, .corner = activeCorner, .fields = {}};
      for (auto& [key, value] : assignments(text)) {
        if (!model.fields.emplace(key, std::move(value)).second)
          throw std::invalid_argument("duplicate PDK model parameter '" + key + "'");
      }
      if (model.fields.empty()) throw std::invalid_argument("PDK MOS model has no parameters");
      lib.models.push_back(std::move(model));
      if (lib.models.size() > 128) throw std::invalid_argument("PDK source exceeds 128 model cards");
    } else {
      throw std::invalid_argument("unsupported PDK directive or external file reference: " + directive);
    }
  }
  if (!activeCorner.empty()) throw std::invalid_argument("unterminated .lib section");
  if (lib.models.empty()) throw std::invalid_argument("PDK contains no supported MOS model cards");
  return lib;
}

std::string number(double value)
{
  char buffer[64];
  const auto result =
    std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general, 17);
  if (result.ec != std::errc{}) throw std::invalid_argument("cannot normalize PDK number");
  return {buffer, result.ptr};
}

}  // namespace

Json pdk(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("pdk arguments must be an object");
  const std::set<std::string> allowed{"action", "card", "corner", "model", "overrides"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (!allowed.contains(key)) throw std::invalid_argument("unsupported pdk field '" + key + "'");
  }
  if (args.contains("action") &&
      (!args["action"].is_string() || lower(args["action"].get<std::string>()) != "select"))
    throw std::invalid_argument("pdk action must be select");
  if (!args.contains("card") || !args["card"].is_string())
    throw std::invalid_argument("pdk requires inline card text");
  std::string requestedCorner;
  if (args.contains("corner")) {
    if (!args["corner"].is_string()) throw std::invalid_argument("corner must be a string");
    requestedCorner = upper(args["corner"].get<std::string>());
    if (!safeName(requestedCorner)) throw std::invalid_argument("corner must be a safe identifier");
  }
  std::string requestedModel;
  if (args.contains("model")) {
    if (!args["model"].is_string()) throw std::invalid_argument("model must be a string");
    requestedModel = upper(args["model"].get<std::string>());
    if (!safeName(requestedModel)) throw std::invalid_argument("model must be a safe identifier");
  }
  Library lib = parseLibrary(args["card"].get<std::string>());
  if (!lib.corners.empty() && requestedCorner.empty())
    throw std::invalid_argument("select a PDK corner");
  if (lib.corners.empty() && !requestedCorner.empty())
    throw std::invalid_argument("PDK source has no .lib corners");
  if (!requestedCorner.empty() && !lib.corners.contains(requestedCorner))
    throw std::invalid_argument("unknown PDK corner '" + requestedCorner + "'");
  std::vector<const ModelCard *> choices;
  for (const auto& model : lib.models)
    if ((model.corner.empty() || model.corner == requestedCorner) &&
        (requestedModel.empty() || model.name == requestedModel))
      choices.push_back(&model);
  if (choices.empty()) throw std::invalid_argument("selected PDK corner/model has no MOS model card");
  if (choices.size() != 1) throw std::invalid_argument("select one model by name from the PDK corner");
  const ModelCard& selected = *choices.front();
  Assignments params = lib.globalParams;
  if (!requestedCorner.empty()) {
    const auto found = lib.cornerParams.find(requestedCorner);
    if (found != lib.cornerParams.end())
      for (const auto& [key, value] : found->second) params[key] = value;
  }
  if (args.contains("overrides")) {
    if (!args["overrides"].is_object() || args["overrides"].size() > 64)
      throw std::invalid_argument("overrides must be an object with at most 64 parameters");
    std::set<std::string> seen;
    for (const auto& [key, value] : args["overrides"].items()) {
      const std::string name = upper(key);
      if (!safeName(name) || !value.is_number() || !std::isfinite(value.get<double>()) ||
          std::abs(value.get<double>()) > 1e100)
        throw std::invalid_argument("PDK overrides require safe names and finite numeric values");
      if (!params.contains(name) || !seen.insert(name).second)
        throw std::invalid_argument("Unknown or duplicate PDK override: " + name);
      params[name] = number(value.get<double>());
    }
  }
  Resolver resolver{.params = params, .active = {}, .cache = {}};
  std::map<std::string, std::string> normalizedFields;
  for (const auto& [key, raw] : selected.fields) {
    if (key == "VERSION") {
      const auto value = trim(raw);
      if (value.empty() || value.size() > 16 ||
          value.find_first_not_of("0123456789.") != std::string::npos)
        throw std::invalid_argument("PDK VERSION must be a dotted numeric version");
      normalizedFields.emplace(key, value);
    } else {
      const double resolved = resolver.eval(raw);
      if (key == "LEVEL" && (resolved != 49 && resolved != 54))
        throw std::invalid_argument("native PDK model supports BSIM3 level 49 and BSIM4 level 54");
      normalizedFields.emplace(key, number(resolved));
    }
  }
  if (!normalizedFields.contains("LEVEL"))
    throw std::invalid_argument("selected PDK MOS model requires LEVEL");
  std::string card = ".model " + selected.name + " " + selected.type;
  for (const auto& [key, value] : normalizedFields)
    card.append(" ").append(key).append("=").append(value);
  const Json checked = bsim({{"action", "inspect"}, {"model", {{"card", card}}}}, {}, {});
  static const std::set<std::string> nativeKeys{"vth0", "u0", "tox",  "k1",    "phi",
                                                "ua",   "ub", "vsat", "lambda"};
  const Json& parsed = checked.at("model");
  Json allParameters = Json::object();
  std::set<std::string> omitted;
  for (const auto& [key, value] : parsed.at("parameters").items()) {
    if (key == "level" || key == "version") continue;
    allParameters[key] = value;
    if (!nativeKeys.contains(key)) omitted.insert(key);
  }
  for (const auto& [key, value] : normalizedFields) {
    if (key == "LEVEL" || key == "VERSION" || allParameters.contains(lower(key))) continue;
    double numeric = 0;
    const auto parsedNumber =
      std::from_chars(value.data(), value.data() + value.size(), numeric, std::chars_format::general);
    if (parsedNumber.ec == std::errc{} && parsedNumber.ptr == value.data() + value.size()) {
      allParameters[lower(key)] = numeric;
      if (!nativeKeys.contains(lower(key))) omitted.insert(lower(key));
    }
  }
  if (!allParameters.contains("vth0") || !allParameters.contains("u0") || !allParameters.contains("tox"))
    throw std::invalid_argument("native PDK model requires VTH0, U0, and TOX");

  Json compact{{"name", parsed.at("name")},
               {"type", lower(selected.type)},
               {"level", parsed.at("level")},
               {"version", parsed.at("version")},
               {"parameters", std::move(allParameters)},
               {"nativeCompatible", omitted.empty()}};
  Json omittedJson = Json::array();
  for (const auto& key : omitted) omittedJson.push_back(key);
  return {{"corner", requestedCorner.empty() ? "default" : requestedCorner},
          {"model", compact},
          {"models", Json::array({compact})},
          {"bsimModel", parsed},
          {"normalizedCard", card},
          {"unsupportedNativeParameters", std::move(omittedJson)},
          {"source", "inline_pdk"}};
}

}  // namespace scadagent::eda
