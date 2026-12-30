#include "agent.h"
#include <ios>
#include "models.h"
#include "vendor/vendor.h"

#include <cmath>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scadagent {
namespace {

struct Model {
  const char *name;
  const char *type;
  const char *definition;
};

constexpr Model kModels[] = {
  {.name = "DIODE", .type = "D", .definition = ".model DIODE D(Is=1e-14 N=1)"},
  {.name = "NPN", .type = "Q", .definition = ".model NPN NPN(Is=1e-14 Bf=100)"},
  {.name = "PNP", .type = "Q", .definition = ".model PNP PNP(Is=1e-14 Bf=100)"},
  {.name = "NMOS", .type = "M", .definition = ".model NMOS NMOS(Level=1 Vto=1 Kp=1m)"},
  {.name = "PMOS", .type = "M", .definition = ".model PMOS PMOS(Level=1 Vto=-1 Kp=1m)"},
  {.name = "OPAMP",
   .type = "X",
   .definition =
     ".subckt OPAMP plus minus out\nEGAIN out 0 plus minus 100000\nROUT out 0 10Meg\n.ends OPAMP"},
};

std::string upper_ascii(std::string value)
{
  for (char& c : value)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return value;
}

bool safe_token(std::string_view token)
{
  if (token.empty() || token.size() > 128) return false;
  for (const unsigned char c : token) {
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
      return false;
  }
  return true;
}

std::string required_string(const Json& component, const char *key)
{
  if (!component.contains(key) || !component[key].is_string())
    throw std::invalid_argument(std::string("component requires string '") + key + "'");
  const std::string value = component[key].get<std::string>();
  if (!safe_token(value))
    throw std::invalid_argument(
      std::string("component '") + key +
      "' must be a 1-128 character SPICE token (letters, digits, underscores)");
  return value;
}

double required_value(const Json& component)
{
  if (!component.contains("value") || !component["value"].is_number())
    throw std::invalid_argument("component requires numeric 'value'");
  const double value = component["value"].get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument("component 'value' must be finite");
  return value;
}

Json resolveModel(const Json& component)
{
  const auto canonical = upper_ascii(required_string(component, "model"));
  for (const Model& model : kModels) {
    if (canonical != model.name) continue;
    if (component.contains("modelCard"))
      throw std::invalid_argument("Cannot override built-in " + canonical);
    return {{"name", model.name}, {"type", model.type}, {"definition", model.definition}};
  }
  if (!component.contains("modelCard")) return vendorModel(canonical);
  const auto catalog = vendorModels(Json::object());
  for (const auto& entry : catalog.at("models"))
    if (entry.at("name") == canonical)
      throw std::invalid_argument("Cannot override catalog model " + canonical);
  auto parsed = parseVendor(component.at("modelCard").get<std::string>());
  if (parsed.at("name") != canonical) throw std::invalid_argument("modelCard name must match model");
  return parsed;
}

std::string format_number(double value)
{
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::setprecision(std::numeric_limits<double>::max_digits10) << std::defaultfloat << value;
  return out.str();
}

}  // namespace

Json models(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("models arguments must be an object");
  std::string filter;
  if (args.contains("type")) {
    if (!args["type"].is_string()) throw std::invalid_argument("model filter 'type' must be a string");
    filter = upper_ascii(args["type"].get<std::string>());
    if (filter != "D" && filter != "Q" && filter != "M" && filter != "X")
      throw std::invalid_argument("model filter 'type' must be D, Q, M, or X");
  }
  Json result = Json::array();
  for (const Model& model : kModels) {
    if (filter.empty() || filter == model.type)
      result.push_back({{"name", model.name}, {"type", model.type}, {"definition", model.definition}});
  }
  return Json{{"models", std::move(result)}};
}

Json device(const Json& component)
{
  if (!component.is_object()) throw std::invalid_argument("component must be an object");
  const std::string name = required_string(component, "name");
  const std::string type = upper_ascii(required_string(component, "type"));
  if (type != "R" && type != "C" && type != "L" && type != "V" && type != "I" && type != "D" &&
      type != "Q" && type != "M" && type != "X")
    throw std::invalid_argument("component type must be R, C, L, V, I, D, Q, M, or X");

  const std::string reference = upper_ascii(name).starts_with(type) ? name : type + "_" + name;
  if (reference.size() > 128)
    throw std::invalid_argument("generated component reference must not exceed 128 bytes");
  // This order also defines the electrical side of the PCB pinMap.
  std::vector<const char *> fields{"a", "b"};
  if (type == "Q") fields = {"c", "b", "e"};
  if (type == "M") fields = {"d", "g", "s", "bulk"};
  if (type == "X") fields = {"plus", "minus", "out"};
  std::vector<std::string> pins;
  std::string line = reference;
  for (const auto *field : fields) {
    pins.push_back(required_string(component, field));
    line += " " + pins.back();
  }
  std::string definition;
  if (type == "D" || type == "Q" || type == "M" || type == "X") {
    const auto model = resolveModel(component);
    const auto id = model.at("name").get<std::string>();
    if (model.at("type") != type)
      throw std::invalid_argument(name + ": model " + id + " does not match type " + type);
    line += ' ';
    line += id;
    if (type == "M") line += " L=10u W=10u";
    definition = model.at("definition").get<std::string>();
  } else {
    const double value = required_value(component);
    const bool source = type == "V" || type == "I";
    if (!source && value <= 0)
      throw std::invalid_argument("R, C, and L values must be greater than zero");
    line += source ? " DC " : " ";
    line += format_number(value);
  }
  if (component.contains("pinMap")) {
    const auto& map = component.at("pinMap");
    if (!map.is_array() || map.size() != pins.size())
      throw std::invalid_argument(name + ": pinMap needs one pad number per terminal");
    for (const auto& pad : map)
      if (!pad.is_number_integer() || pad < 1 || pad > 512)
        throw std::invalid_argument(name + ": invalid pinMap number");
  }
  // name, type, value or model, each terminal, and optional pinMap and modelCard are exhaustive.
  if (component.size() != 3 + pins.size() + component.count("pinMap") +
                            (definition.empty() ? 0uz : component.count("modelCard")))
    throw std::invalid_argument(
      name + ": unexpected device fields. Use only the supported terminals and value or fixed model");

  return Json{
    {"reference", reference}, {"line", line}, {"definition", definition}, {"pins", std::move(pins)}};
}

}  // namespace scadagent
