#include "electrical/model.h"

#include "agent.h"
#include "electrical/devices.h"
#include "electrical/library.h"
#include "spice/spice.h"
#include "spiceexpr/spiceexpr.h"
#include "subckt/flatten.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstddef>
#include <exception>
#include <format>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace scadagent::electrical {
namespace {
constexpr std::size_t kMaxSpice = 256uz * 1024;
constexpr std::size_t kMaxParams = 64;
constexpr std::size_t kMaxName = 128;  // node and element names of the solver
// The solver takes 2048. More than that can still be checked and exported.
constexpr std::size_t kMaxElements = 16384;

void require(bool ok, const std::string& what)
{
  if (!ok) throw std::invalid_argument(what);
}

std::string upper(std::string text)
{
  for (char& c : text)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return text;
}

std::string lower(std::string text)
{
  for (char& c : text)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return text;
}

bool space(char c)
{
  return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// "name=value" pairs as KiCad writes Sim.Pins and Sim.Params, also "name = value".
std::vector<std::pair<std::string, std::string>> assignments(std::string_view text, const char *field)
{
  std::vector<std::pair<std::string, std::string>> result;
  std::size_t pos = 0;
  const auto skip = [&] {
    while (pos < text.size() && space(text[pos])) ++pos;
  };
  const auto word = [&](bool value) {
    skip();
    const auto start = pos;
    const bool braced = value && pos < text.size() && text[pos] == '{';
    while (pos < text.size()) {
      if (braced) {
        if (text[pos++] == '}') break;
      } else if (space(text[pos]) || (!value && text[pos] == '=')) break;
      else ++pos;
    }
    return std::string(text.substr(start, pos - start));
  };
  const auto what = std::string("the symbol field ") + field + " must be a list of name=value";
  for (skip(); pos < text.size(); skip()) {
    auto name = word(false);
    skip();
    require(!name.empty() && pos < text.size() && text[pos] == '=', what);
    ++pos;
    auto value = word(true);
    require(!value.empty(), what);
    result.emplace_back(std::move(name), std::move(value));
  }
  return result;
}

// Text of a symbol field, "" if the component has none.
std::string field(const Json& component, std::string_view key)
{
  const auto& symbol = component.at("symbol");
  if (symbol.contains("properties"))
    for (const auto& property : symbol.at("properties"))
      if (property.at("key").get_ref<const std::string&>() == key && property.contains("value"))
        return property.at("value").get<std::string>();
  return {};
}

void refuseFiles(std::string_view text)
{
  for (std::size_t start = 0; start < text.size();) {
    const auto end = std::min(text.find('\n', start), text.size());
    auto line = text.substr(start, end - start);
    while (!line.empty() && space(line.front())) line.remove_prefix(1);
    std::size_t length = 0;
    while (length < line.size() && !space(line[length])) ++length;
    const auto word = upper(std::string(line.substr(0, length)));
    require(word != ".INCLUDE" && word != ".INC" && word != ".LIB",
            word + " is refused, no file is read. Paste the definitions into spice");
    start = end + 1;
  }
}

// A model checked against its component, ready to expand.
struct Prepared {
  eda::SpiceDeck deck;
  std::string subckt;                // upper case
  std::vector<std::string> ports;    // lower case, in declaration order
  std::vector<std::string> numbers;  // component pin of each port
  std::map<std::string, double> params;
};

Prepared prepare(const Json& entry)
{
  const auto resolved = resolveModel(entry);
  const auto& text = resolved.at("spice").get_ref<const std::string&>();
  require(!text.empty() && text.size() <= kMaxSpice, "spice must hold 1 to 262144 bytes");
  require(text.find('\0') == std::string::npos, "spice may not contain a NUL byte");
  refuseFiles(text);
  Prepared result;
  result.deck = eda::parseSubcircuits(text);
  std::string names;
  for (const auto& [name, definition] : result.deck.definitions)
    names += (names.empty() ? "" : ", ") + name;
  require(!names.empty(), "spice holds no .SUBCKT");
  if (resolved.contains("name")) result.subckt = upper(resolved.at("name").get<std::string>());
  else {
    require(result.deck.definitions.size() == 1, "name is missing. The text defines " + names);
    result.subckt = result.deck.definitions.begin()->first;
  }
  const auto found = result.deck.definitions.find(result.subckt);
  require(found != result.deck.definitions.end(),
          "there is no .SUBCKT " + result.subckt + ". The text defines " + names);
  for (const auto& port : found->second.pins) result.ports.push_back(lower(port));
  result.numbers.resize(result.ports.size());

  const auto& pins = resolved.at("pins");
  require(pins.is_object(), "pins must map pin numbers to port names");
  std::set<std::string> known;
  for (const auto& pin : componentPins(entry.at("component"))) known.insert(pin.number);
  for (const auto& [number, port] : pins.items()) {
    require(known.contains(number), "pins names pin " + number + ", which the component does not have");
    require(port.is_string(), "pins." + number + " must be a port name");
    const auto at = std::ranges::find(result.ports, lower(port.get<std::string>()));
    require(at != result.ports.end(), std::format("pin {} names port {}, which .SUBCKT {} does not have",
                                                  number, port.get<std::string>(), result.subckt));
    auto& slot = result.numbers[static_cast<std::size_t>(at - result.ports.begin())];
    require(slot.empty(),
            std::format("port {} is connected to the pins {} and {}. Connect it to one pin", *at, slot,
                        number));
    slot = number;
  }
  std::string missing;
  for (std::size_t i = 0; i < result.ports.size(); ++i)
    if (result.numbers[i].empty()) missing += (missing.empty() ? "" : ", ") + result.ports[i];
  require(missing.empty(), "every port needs one pin. Without a pin: " + missing);
  if (resolved.contains("params"))
    for (const auto& [name, value] : resolved.at("params").items())
      result.params.emplace(name, value.get<double>());
  return result;
}

// Stands for port i until the instance has its nets. No SPICE text can spell it.
std::string placeholder(std::size_t i)
{
  return std::string(1, '\x01') + std::to_string(i);
}

std::vector<const char *> terminals(const std::string& type)
{
  if (type == "Q") return {"c", "b", "e"};
  if (type == "M") return {"d", "g", "s", "bulk"};
  if (type == "E" || type == "G") return {"a", "b", "cp", "cn"};
  return {"a", "b"};
}

// Elements of one instance with placeholders for the ports. Every internal name must survive in a
// netlist, so characters that end a SPICE word are refused.
Json expand(const Prepared& model, const std::string& instance, std::vector<Ignored>& ignored)
{
  std::vector<std::string> ports;
  ports.reserve(model.ports.size());
  for (std::size_t i = 0; i < model.ports.size(); ++i) ports.push_back(placeholder(i));
  Json elements = Json::array(), assumptions = Json::array();
  const auto device = [&](const eda::SpiceDevice& line, Json& output) {
    expandDevice(line, output, ignored);
  };
  eda::flattenSubcircuit(model.deck, model.subckt, instance, ports, model.params, elements, assumptions,
                         ".", device);
  const auto writable = [](const std::string& name) {
    require(
      std::ranges::all_of(
        name,
        [](char c) { return c > ' ' && c < 127 && !std::string_view("(),={}'\"`\\").contains(c); }),
      "name '" + name + "' inside the subcircuit has characters that a netlist cannot hold");
  };
  // Series resistances and capacitances have names of their own that never reach a netlist.
  const auto check = [&](const Json& node) {
    if (const auto text = node.get<std::string>(); !text.starts_with('\x01')) writable(text);
  };
  for (const auto& element : elements) {
    if (element.value("parasitic", false)) continue;
    writable(element.at("name").get<std::string>());
    if (element.contains("outer"))
      for (const auto& node : element.at("outer")) check(node);
    else
      for (const auto *key : terminals(element.at("type").get<std::string>())) check(element.at(key));
  }
  return elements;
}

Json phasor(std::complex<double> value)
{
  const double magnitude = std::abs(value);
  return {{"real", value.real()},
          {"imag", value.imag()},
          {"magnitude", magnitude},
          {"db", 20 * std::log10(std::max(magnitude, 1e-15))},
          {"phase", std::arg(value) * (180.0 / std::numbers::pi)}};
}
}  // namespace

Json resolveModel(const Json& entry)
{
  const auto& model = entry.at("model");
  require(model.is_object(), "model must be an object");
  for (const auto& [key, value] : model.items())
    require(key == "spice" || key == "name" || key == "pins" || key == "params",
            "unexpected field: " + key);
  require(model.contains("spice") && model.at("spice").is_string(),
          "spice must be the text with the .SUBCKT");
  const auto& component = entry.at("component");
  const auto device = upper(field(component, "Sim.Device"));
  const bool readable = device.empty() || device == "SUBCKT";
  Json result{{"spice", model.at("spice")}};

  if (model.contains("name")) {
    require(model.at("name").is_string() && !model.at("name").get_ref<const std::string&>().empty(),
            "name must be the name of a .SUBCKT");
    result["name"] = model.at("name");
  } else if (readable) {
    if (const auto name = field(component, "Sim.Name"); !name.empty()) result["name"] = name;
  }

  if (model.contains("pins")) result["pins"] = model.at("pins");
  else {
    require(readable, "pins is missing. The symbol says Sim.Device " + device +
                        ", and only the fields of SUBCKT are read");
    const auto text = field(component, "Sim.Pins");
    require(!text.empty(), "pins is missing and the symbol has no Sim.Pins field");
    Json pins = Json::object();
    for (const auto& [number, port] : assignments(text, "Sim.Pins")) {
      require(!pins.contains(number), "Sim.Pins names pin " + number + " twice");
      pins[number] = port;
    }
    result["pins"] = std::move(pins);
  }

  Json params = Json::object();
  if (readable)
    for (const auto& [name, value] : assignments(field(component, "Sim.Params"), "Sim.Params")) {
      try {
        params[upper(name)] = eda::spiceValue(value, {});
      } catch (const std::invalid_argument& error) {
        throw std::invalid_argument("Sim.Params " + name + ": " + error.what());
      }
    }
  if (model.contains("params")) {
    const auto& given = model.at("params");
    require(given.is_object() && given.size() <= kMaxParams,
            "params must be an object of at most 64 numbers");
    std::set<std::string> seen;
    for (const auto& [name, value] : given.items()) {
      require(value.is_number() && std::isfinite(value.get<double>()),
              "parameter " + name + " must be a finite number");
      require(seen.insert(upper(name)).second, "parameter " + name + " is given twice");
      params[upper(name)] = value;
    }
  }
  if (!params.empty()) result["params"] = std::move(params);
  return result;
}

void checkModel(const Json& entry)
{
  try {
    std::vector<Ignored> ignored;
    (void)expand(prepare(entry), "x", ignored);
  } catch (const std::exception& error) {
    throw std::invalid_argument("Library component '" + entry.at("id").get<std::string>() +
                                "' model: " + error.what());
  }
}

Modelled flattenModels(const Json& design, const Json& custom)
{
  Modelled result;
  std::map<std::string, Prepared> models;
  for (const auto& item : custom) {
    const auto library = item.at("component").get<std::string>();
    const auto& entry = libraryEntry(design, library);
    if (!entry.contains("model") || item.at("excludeFromSim") == true) {
      result.others.push_back(item);
      continue;
    }
    auto found = models.find(library);
    if (found == models.end()) found = models.emplace(library, prepare(entry)).first;
    const auto& model = found->second;
    const auto part = item.at("name").get<std::string>();
    std::map<std::string, const Json *> pins;
    for (const auto& pin : item.at("pins")) pins.emplace(pin.at("number").get<std::string>(), &pin);
    const auto key = [&](const std::string& number) { return lower(part) + "." + number; };

    std::vector<bool> used(model.ports.size());
    Json checks = Json::array();
    std::vector<Ignored> unused;
    auto elements = expand(model, part, unused);
    // The net of a port, or the internal node itself.
    const auto connected = [&](Json& node) {
      if (const auto text = node.get<std::string>(); text.starts_with('\x01'))
        node = pins.at(model.numbers[std::stoul(text.substr(1))])->at("net");
    };
    for (auto& element : elements) {
      const auto type = element.at("type").get<std::string>();
      const auto name = element.at("name").get<std::string>();
      const auto keys = terminals(type);
      Json nodes = Json::array();
      for (std::size_t t = 0; t < keys.size(); ++t) {
        auto& node = element.at(keys[t]);
        if (const auto text = node.get<std::string>(); text.starts_with('\x01')) {
          const auto port = std::stoul(text.substr(1));
          used[port] = true;
          // Control inputs carry no current.
          if (!((type == "E" || type == "G") && t > 1))
            result.pins[key(model.numbers[port])].emplace_back(name, t);
          connected(node);
        }
        require(node.get_ref<const std::string&>().size() <= kMaxName && name.size() <= kMaxName,
                part +
                  ": names inside its model exceed 128 characters. Use shorter part or "
                  "subcircuit names");
        nodes.push_back(node);
      }
      const auto& a = nodes.at(0);
      const auto& b = nodes.at(1);
      const bool shorted = upper(a.get<std::string>()) == upper(b.get<std::string>());
      if (shorted && type == "L") continue;  // a shorted inductor carries nothing
      if (shorted && (type == "V" || type == "E" || type == "H")) {
        // An ERC finding rather than a throw: the design can still be inspected and rewired.
        checks.push_back({{"name", name},
                          {"nodes", nodes},
                          {"connect", Json::array()},
                          {"dc", Json::array()},
                          {"shorted", a}});
        continue;
      }
      Json connect = Json::array(), dc = Json::array();
      if (type == "Q") {
        for (std::size_t t = 0; t < 3; ++t) connect.push_back({nodes.at(t), nodes.at((t + 1) % 3)});
        dc = connect;
      } else if (type == "M") {
        // The channel and the two bulk junctions. The gate touches nothing.
        for (const auto& [from, to] : {std::pair{0, 2}, std::pair{3, 2}, std::pair{3, 0}})
          connect.push_back({nodes.at(from), nodes.at(to)});
        dc = connect;
      } else {
        connect.push_back({a, b});
        // A capacitor and a current source give no DC path.
        if (type != "C" && type != "I" && type != "G" && type != "F") dc = connect;
      }
      Json check{{"name", name}, {"nodes", nodes}, {"connect", connect}, {"dc", dc}};
      if (type == "V") check["voltage"] = element.at("value");
      checks.push_back(std::move(check));
      // The netlist gets each device with its .MODEL, which holds the parasitics.
      if (!element.value("parasitic", false)) {
        Json line = element;
        if (line.contains("outer")) {
          const auto keys_of = terminals(type);
          for (std::size_t t = 0; t < keys_of.size(); ++t) {
            line[keys_of[t]] = line.at("outer").at(t);
            connected(line.at(keys_of[t]));
          }
          line.erase("outer");
        }
        result.exported.push_back(std::move(line));
      }
      for (const auto *field : {"card", "size", "outer", "parasitic"}) element.erase(field);
      result.elements.push_back(std::move(element));
      require(result.elements.size() <= kMaxElements,
              "the models of the custom parts expand to more than 16384 elements");
    }

    Json ports = Json::array(), mapping = Json::object(), unmodelled = Json::array();
    Json idle = Json::array();  // wired pins that carry no current
    for (std::size_t i = 0; i < model.ports.size(); ++i) {
      const auto& number = model.numbers[i];
      const auto& pin = *pins.at(number);
      ports.push_back({{"number", number},
                       {"port", model.ports[i]},
                       {"net", pin.at("net")},
                       {"noConnect", pin.at("noConnect")},
                       {"used", static_cast<bool>(used[i])}});
      mapping[number] = model.ports[i];
      result.pins.try_emplace(key(number));
      if (!used[i] && pin.at("noConnect") == false) idle.push_back(pin.at("net"));
    }
    for (const auto& pin : item.at("pins"))
      if (!mapping.contains(pin.at("number").get<std::string>())) {
        unmodelled.push_back(pin.at("number"));
        if (pin.at("noConnect") == false) idle.push_back(pin.at("net"));
      }
    Json noted = Json::array();
    std::set<std::string> seen;  // several devices may share one .MODEL
    for (const auto& item : unused) {
      Json entry{{"part", part}, {"model", item.model}};
      if (!item.parameters.empty()) entry["parameters"] = item.parameters;
      if (!item.fixedCapacitance.empty()) entry["fixedCapacitance"] = item.fixedCapacitance;
      if (!seen.insert(entry.dump()).second) continue;
      result.ignored.push_back(entry);
      noted.push_back(std::move(entry));
    }
    result.erc.push_back(
      {{"name", part}, {"pins", ports}, {"idle", idle}, {"elements", checks}, {"ignored", noted}});
    result.parts.push_back({{"name", part},
                            {"library", library},
                            {"subckt", lower(model.subckt)},
                            {"pins", mapping},
                            {"unmodelled", unmodelled}});
  }
  return result;
}

void userView(Json& result, const Modelled& models)
{
  const bool ac = result.at("analysis") == "ac";
  for (auto& sample : result.at("samples")) {
    const auto& currents = sample.at("currents");
    const Json transistors = sample.value("terminals", Json::object());
    Json pins = Json::object();
    for (const auto& [pin, list] : models.pins) {
      std::complex<double> sum;
      for (const auto& [element, index] : list) {
        // Two terminal currents flow from the first terminal to the second.
        const Json *value = nullptr;
        double sign = 1;
        if (const auto q = transistors.find(element); q != transistors.end()) value = &q->at(index);
        else if (const auto own = currents.find(element); own != currents.end()) {
          value = &*own;
          sign = index == 0 ? 1 : -1;
        }
        if (!value) continue;
        const std::complex<double> into =
          ac ? std::complex<double>(value->at("real").get<double>(), value->at("imag").get<double>())
             : std::complex<double>(value->get<double>());
        sum += sign * into;
      }
      pins[pin] = ac ? phasor(sum) : Json(sum.real());
    }
    // Names with a dot are internal.
    for (const auto *set : {"voltages", "currents"}) {
      Json kept = Json::object();
      for (const auto& [name, value] : sample.at(set).items())
        if (!name.contains('.')) kept[name] = value;
      sample[set] = std::move(kept);
    }
    sample.at("currents").update(pins);
    sample.erase("terminals");
  }
}

SpiceLines spiceLines(const Modelled& models)
{
  SpiceLines result;
  std::set<std::string> nets;
  for (const auto& element : models.exported) {
    const auto type = element.at("type").get<std::string>();
    const auto name = upper(element.at("name").get<std::string>());
    const auto number = [&](const char *key) {
      return upper(std::format("{}", element.at(key).get<double>()));
    };
    std::string line = type + "." + name;
    for (const auto *key : terminals(type)) {
      const auto node = element.at(key).get<std::string>();
      line += " " + upper(node);
      if (node == "0") result.ground = true;
      else if (!node.contains('.')) nets.insert(node);
    }
    if (element.contains("card")) {
      line += " " + name + "_M" + element.value("size", "");
      result.models.push_back(".MODEL " + name + "_M " + element.at("card").get<std::string>());
    } else {
      if (type == "F" || type == "H") line += " V." + upper(element.at("control").get<std::string>());
      if (type == "V" || type == "I") line += " DC";
      line += " " + number("value");
    }
    result.elements.push_back(std::move(line));
  }
  result.nodes.assign(nets.begin(), nets.end());
  return result;
}

}  // namespace scadagent::electrical
