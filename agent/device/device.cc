#include "device.h"

#include "../vendor/vendor.h"
#include "../transient/transient.h"
#include "agent.h"

#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <charconv>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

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

std::string stringField(const Json& object, const char *key, const std::string& context)
{
  if (!object.contains(key) || !object[key].is_string())
    throw std::invalid_argument(context + " requires string '" + key + "'");
  const std::string value = object[key].get<std::string>();
  if (value.empty() || value.size() > 96 || value.find_first_of("\r\n") != std::string::npos ||
      value.find('\0') != std::string::npos)
    throw std::invalid_argument(context + "." + key + " must be a 1-96 byte token");
  return value;
}

double numericField(const Json& object, const char *key, const std::string& context,
                    bool optional = false, double fallback = 0)
{
  if (!object.contains(key)) {
    if (optional) return fallback;
    throw std::invalid_argument(context + " requires '" + key + "'");
  }
  if (!object[key].is_number()) throw std::invalid_argument(context + "." + key + " must be numeric");
  const double value = object[key].get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument(context + "." + key + " must be finite");
  return value;
}

std::map<std::string, double> parameters(const Json& model)
{
  const std::string definition = model.at("definition").get<std::string>();
  const std::size_t left = definition.find('('), right = definition.rfind(')');
  if (left == std::string::npos || right <= left)
    throw std::invalid_argument("vendor model card is malformed");
  std::map<std::string, double> result;
  std::size_t pos = left + 1;
  while (pos < right) {
    while (pos < right && definition[pos] == ' ') ++pos;
    const std::size_t end = definition.find(' ', pos);
    const std::size_t stop = end == std::string::npos || end > right ? right : end;
    if (stop == pos) break;
    const std::string_view field(definition.data() + pos, stop - pos);
    const std::size_t equal = field.find('=');
    if (equal == std::string_view::npos) throw std::invalid_argument("vendor parameter is malformed");
    const std::string key(field.substr(0, equal));
    std::string number(field.substr(equal + 1));
    double scale = 1.0;
    if (!number.empty()) {
      const char suffix = number.back();
      if (suffix == 'f') scale = 1e-15;
      else if (suffix == 'p') scale = 1e-12;
      else if (suffix == 'n') scale = 1e-9;
      else if (suffix == 'u') scale = 1e-6;
      else if (suffix == 'm') scale = 1e-3;
      else if (suffix == 'k') scale = 1e3;
      if (scale != 1.0) number.pop_back();
    }
    double parsed = 0;
    const auto *endNumber = number.data() + number.size();
    const auto [next, ec] = std::from_chars(number.data(), endNumber, parsed);
    const auto value = parsed * scale;
    if (ec != std::errc{} || next != endNumber || !std::isfinite(value))
      throw std::invalid_argument("Invalid catalog parameter " + key);
    result.emplace(key, value);
    pos = stop + 1;
  }
  return result;
}

double param(const std::map<std::string, double>& values, const char *key, double fallback = 0)
{
  const auto it = values.find(key);
  return it == values.end() ? fallback : it->second;
}

Json instanceExpansion(const Json& model, const std::string& name, const std::string& pin1,
                       const std::string& pin2, const std::string& pin3, double width, double length)
{
  const std::string type = model.at("type").get<std::string>();
  const std::string spiceType = model.at("spiceType").get<std::string>();
  const auto p = parameters(model);
  Json parts = Json::array();
  Json assumptions = Json::array();
  const auto addR = [&](const std::string& suffix, const std::string& a, const std::string& b,
                        double value) {
    if (value > 0)
      parts.push_back({{"name", name + suffix}, {"type", "R"}, {"a", a}, {"b", b}, {"value", value}});
  };
  const auto addC = [&](const std::string& suffix, const std::string& a, const std::string& b,
                        double value) {
    if (value > 0)
      parts.push_back({{"name", name + suffix}, {"type", "C"}, {"a", a}, {"b", b}, {"value", value}});
  };
  if (type == "Q") {
    parts.push_back({{"name", name + "_Q"},
                     {"type", "Q"},
                     {"model", lower(spiceType)},
                     {"c", pin1},
                     {"b", pin2},
                     {"e", pin3},
                     {"is", param(p, "IS", 1e-14)},
                     {"bf", param(p, "BF", 100)},
                     {"br", param(p, "BR", 1)},
                     {"vaf", param(p, "VAF", 0)}});
    addC("_CBE", pin2, pin3, param(p, "CJE"));
    addC("_CBC", pin2, pin1, param(p, "CJC"));
    assumptions.push_back(
      "Vendor CJE/CJC values are represented as fixed external BE/BC capacitors; nonlinear "
      "junction-capacitance and transit-time effects are omitted.");
    assumptions.push_back(
      "No BJT series-resistance values are present in this catalog card, so no series resistors were "
      "invented.");
    if (param(p, "VAF") > 0)
      assumptions.push_back(
        "The fitted VAF is represented by a linear Early-effect output slope in the transient Q model.");
  } else if (type == "M") {
    const std::string internalD = name + "_di", internalS = name + "_si";
    addR("_RD", pin1, internalD, param(p, "RD"));
    addR("_RS", pin3, internalS, param(p, "RS"));
    parts.push_back({{"name", name + "_M"},
                     {"type", "M"},
                     {"model", lower(spiceType)},
                     {"d", internalD},
                     {"g", pin2},
                     {"s", internalS},
                     {"bulk", internalS},
                     {"kp", param(p, "KP")},
                     {"vto", param(p, "VTO")},
                     {"lambda", param(p, "LAMBDA")},
                     {"w", width},
                     {"l", length}});
    addC("_CGS", pin2, internalS, param(p, "CGSO") * width);
    addC("_CGD", pin2, internalD, param(p, "CGDO") * width);
    addC("_CBD", internalD, internalS, param(p, "CBD"));
    assumptions.push_back(
      "RD/RS, CGSO/CGDO and CBD are explicit lumped components; the Level-1 channel law uses a linear "
      "LAMBDA slope.");
    assumptions.push_back(
      "CGSO and CGDO scale with caller-selected W. Default W=L=10 um is an analysis assumption, not a "
      "package geometry measurement.");
    assumptions.push_back(
      "Body diode, nonlinear charge, package inductance, thermal effects and production spread are "
      "omitted.");
  } else {
    throw std::invalid_argument("device expansion supports vendor BJT and MOS models only");
  }
  return Json{
    {"model", model}, {"components", std::move(parts)}, {"assumptions", std::move(assumptions)}};
}

Json expandComponent(const Json& component, std::size_t index, Json& modelList)
{
  const std::string context = "components[" + std::to_string(index) + "]";
  if (!component.is_object()) throw std::invalid_argument(context + " must be an object");
  const std::string type = stringField(component, "type", context);
  if (type != "Q" && type != "M")
    return Json{{"components", Json::array({component})}, {"assumptions", Json::array()}};
  const auto id = upper(stringField(component, "model", context));
  if (id == "NPN" || id == "PNP" || id == "NMOS" || id == "PMOS")
    return Json{{"components", Json::array({component})},
                {"assumptions", Json::array({context + " uses explicit native " + id + " parameters"})}};
  const Json model = vendorModel(id);
  const std::string name = stringField(component, "name", context);
  double const width = numericField(component, "w", context, true, 10e-6);
  double const length = numericField(component, "l", context, true, 10e-6);
  if (width <= 0 || length <= 0) throw std::invalid_argument(context + " MOS W/L must be positive");
  std::string first, second, third;
  if (type == "Q") {
    first = stringField(component, "c", context);
    second = stringField(component, "b", context);
    third = stringField(component, "e", context);
  } else {
    first = stringField(component, "d", context);
    second = stringField(component, "g", context);
    third = stringField(component, "s", context);
    if (component.contains("bulk") && lower(stringField(component, "bulk", context)) != lower(third))
      throw std::invalid_argument(context + " MOS bulk must equal source");
  }
  if (model.at("type") != type)
    throw std::invalid_argument(context + " type does not match vendor model " + id);
  auto expanded = instanceExpansion(model, name, first, second, third, width, length);
  modelList.push_back(model);
  return expanded;
}

}  // namespace

Json device(const Json& args)
{
  if (!args.is_object() || !args.contains("action") || !args["action"].is_string())
    throw std::invalid_argument("device requires action list, expand, or simulate");
  const std::string action = lower(args["action"].get<std::string>());
  if (action == "list") {
    Json query = Json::object();
    if (args.contains("type")) {
      if (!args["type"].is_string()) throw std::invalid_argument("device.type must be Q or M");
      const std::string type = upper(args["type"].get<std::string>());
      if (type != "Q" && type != "M") throw std::invalid_argument("device.type must be Q or M");
      query["type"] = type;
    }
    const Json all = vendorModels(Json::object());
    Json models = Json::array();
    for (const Json& model : all.at("models"))
      if (!query.contains("type") || model.at("type") == query.at("type")) models.push_back(model);
    return Json{{"models", std::move(models)}};
  }
  if (action == "expand") {
    const std::string id = stringField(args, "model", "args");
    const std::string name = stringField(args, "name", "args");
    const Json model = vendorModel(id);
    if (model.at("type") != "Q" && model.at("type") != "M")
      throw std::invalid_argument("device expansion supports vendor BJT and MOS models only");
    double const width = numericField(args, "w", "args", true, 10e-6);
    double const length = numericField(args, "l", "args", true, 10e-6);
    const std::string first = stringField(args, model.at("type") == "Q" ? "c" : "d", "args");
    const std::string second = stringField(args, model.at("type") == "Q" ? "b" : "g", "args");
    const std::string third = stringField(args, model.at("type") == "Q" ? "e" : "s", "args");
    if (model.at("type") == "M" && args.contains("bulk") &&
        lower(stringField(args, "bulk", "args")) != lower(third))
      throw std::invalid_argument("three-terminal vendor MOS bulk must equal source");
    if (width <= 0 || length <= 0) throw std::invalid_argument("device W/L must be positive");
    return instanceExpansion(model, name, first, second, third, width, length);
  }
  if (action == "simulate") {
    if (!args.contains("components") || !args["components"].is_array())
      throw std::invalid_argument("device simulate requires components array");
    std::set<std::string> nodes;
    for (const auto& element : args.at("components")) {
      for (const char *key : {"a", "b", "c", "d", "e", "g", "s", "bulk"})
        if (element.contains(key)) nodes.insert(lower(stringField(element, key, "component")));
    }
    Json expanded = args;
    expanded.erase("action");
    expanded["components"] = Json::array();
    Json modelList = Json::array(), assumptions = Json::array();
    for (std::size_t i = 0; i < args["components"].size(); ++i) {
      const Json one = expandComponent(args["components"][i], i, modelList);
      if (one.contains("model") && one.at("model").at("type") == "M") {
        const auto name = lower(stringField(args["components"][i], "name", "MOS"));
        if (!nodes.insert(name + "_di").second || !nodes.insert(name + "_si").second)
          throw std::invalid_argument("MOS internal node collides with circuit. Rename " + name);
      }
      for (const Json& part : one.at("components")) expanded["components"].push_back(part);
      for (const Json& assumption : one.at("assumptions")) assumptions.push_back(assumption);
    }
    Json uniqueModels = Json::array();
    std::map<std::string, bool> seen;
    for (const Json& model : modelList) {
      const std::string id = model.at("id").get<std::string>();
      if (!seen[id]) {
        uniqueModels.push_back(model);
        seen[id] = true;
      }
    }
    Json result = transient(expanded);
    result["models"] = std::move(uniqueModels);
    result["assumptions"] = std::move(assumptions);
    return result;
  }
  throw std::invalid_argument("device action must be list, expand, or simulate");
}

}  // namespace scadagent::eda
