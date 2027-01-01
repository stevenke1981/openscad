#include "agent.h"
#include "spice.h"

#include "../advanced/analysis.h"
#include "../models/models.h"

#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scadagent {
namespace {

constexpr std::size_t max_components = 2048;
constexpr std::size_t max_nodes = 512;
constexpr std::size_t max_definition_length = 64uz * 1024;
constexpr std::size_t max_deck_length = 1024uz * 1024;
constexpr double max_analog_value = 1e12;

std::string upper_ascii(std::string_view text)
{
  std::string result;
  result.reserve(text.size());
  for (const unsigned char ch : text) result.push_back(static_cast<char>(std::toupper(ch)));
  return result;
}

std::string format_number(double value)
{
  if (!std::isfinite(value) || std::abs(value) > max_analog_value)
    throw std::invalid_argument("source value is outside its supported range");
  std::array<char, 64> buffer{};
  const auto converted =
    std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::general);
  if (converted.ec != std::errc{}) throw std::invalid_argument("cannot format source value");
  return {buffer.data(), converted.ptr};
}

double numeric(const Json& object, const char *key, double minimum, double maximum)
{
  if (!object.contains(key) || !object[key].is_number())
    throw std::invalid_argument(std::string("source field '") + key + "' must be numeric");
  const double value = object[key].get<double>();
  if (!std::isfinite(value) || value < minimum || value > maximum)
    throw std::invalid_argument(std::string("source field '") + key +
                                "' is outside its supported range");
  return value;
}

void exact_fields(const Json& value, std::initializer_list<std::string_view> fields,
                  const std::string& label)
{
  if (!value.is_object()) throw std::invalid_argument(label + " must be an object");
  for (const auto& [key, unused] : value.items()) {
    (void)unused;
    bool found = false;
    for (const auto field : fields)
      if (key == field) found = true;
    if (!found)
      throw std::invalid_argument(
        std::string(label).append(" has unsupported field '").append(key).append("'"));
  }
  for (const auto field : fields) {
    if (!value.contains(std::string(field)))
      throw std::invalid_argument(label + " is missing '" + std::string(field) + "'");
  }
}

std::string waveform_line(const Json& waveform)
{
  if (!waveform.is_object() || !waveform.contains("type") || !waveform["type"].is_string())
    throw std::invalid_argument("waveform must be a pulse or sin object");
  std::string const type = upper_ascii(waveform["type"].get<std::string>());
  std::vector<double> values;
  if (type == "PULSE") {
    exact_fields(waveform, {"type", "low", "high", "delay", "rise", "fall", "width", "period"},
                 "PULSE waveform");
    values = {numeric(waveform, "low", -max_analog_value, max_analog_value),
              numeric(waveform, "high", -max_analog_value, max_analog_value),
              numeric(waveform, "delay", 0, max_analog_value),
              numeric(waveform, "rise", 0, max_analog_value),
              numeric(waveform, "fall", 0, max_analog_value),
              numeric(waveform, "width", 0, max_analog_value),
              numeric(waveform, "period", std::numeric_limits<double>::min(), max_analog_value)};
    if (values[3] + values[4] + values[5] > values[6])
      throw std::invalid_argument("PULSE rise, fall, and width must fit within one period");
  } else if (type == "SIN") {
    exact_fields(waveform, {"type", "offset", "amplitude", "frequency", "delay", "damping", "phase"},
                 "SIN waveform");
    values = {numeric(waveform, "offset", -max_analog_value, max_analog_value),
              numeric(waveform, "amplitude", 0, max_analog_value),
              numeric(waveform, "frequency", std::numeric_limits<double>::min(), max_analog_value),
              numeric(waveform, "delay", 0, max_analog_value),
              numeric(waveform, "damping", 0, max_analog_value),
              numeric(waveform, "phase", -max_analog_value, max_analog_value)};
  } else {
    throw std::invalid_argument("waveform type must be pulse or sin");
  }

  std::string line = type + "(";
  for (std::size_t index = 0; index < values.size(); ++index) {
    if (index != 0) line.push_back(' ');
    line += format_number(values[index]);
  }
  line.push_back(')');
  return line;
}

void append_block(std::string& deck, std::string_view block)
{
  if (block.find('\r') != std::string_view::npos || block.find('\0') != std::string_view::npos)
    throw std::invalid_argument("netlist block contains an invalid control character");
  if (deck.size() + block.size() + 1 > max_deck_length)
    throw std::invalid_argument("generated netlist exceeds 1 MiB");
  deck.append(block);
  deck.push_back('\n');
}

}  // namespace

Json netlist(const Json& circuit, const SpiceLines& extra)
{
  if (!circuit.is_object()) throw std::invalid_argument("circuit must be an object");
  for (const auto& [key, unused] : circuit.items()) {
    (void)unused;
    if (key != "components" && key != "step" && key != "steps" && key != "uic" && key != "sweep")
      throw std::invalid_argument("unsupported circuit field: " + key);
  }
  if (!circuit.contains("components") || !circuit["components"].is_array())
    throw std::invalid_argument("components must be an array");
  if (circuit["components"].empty() && extra.elements.empty())
    throw std::invalid_argument("components must not be empty");
  if (circuit["components"].size() > max_components)
    throw std::invalid_argument("components must not exceed 2048 elements");

  std::set<std::string> component_names;
  std::set<std::string> spice_names;
  std::map<std::string, std::string> nets;
  std::map<std::string, std::string> definitions;
  Json source_refs = Json::array();
  std::vector<std::string> element_lines;
  element_lines.reserve(circuit["components"].size());
  for (const Json& component : circuit["components"]) {
    if (!component.is_object() || !component.contains("name") || !component["name"].is_string() ||
        !component.contains("type") || !component["type"].is_string())
      throw std::invalid_argument("each component needs string name and type");
    const std::string type = upper_ascii(component["type"].get<std::string>());
    const bool source = type == "V" || type == "I";
    for (const auto& [key, unused] : component.items()) {
      (void)unused;
      if (key == "ac" || key == "phase" || key == "waveform") {
        if (!source)
          throw std::invalid_argument("AC and waveform fields are only valid on V or I sources");
      }
      if (key != "name" && key != "type" && key != "a" && key != "b" && key != "value" &&
          key != "model" && key != "c" && key != "e" && key != "d" && key != "g" && key != "s" &&
          key != "bulk" && key != "plus" && key != "minus" && key != "out" && key != "pinMap" &&
          key != "modelCard" && key != "ac" && key != "phase" && key != "waveform")
        throw std::invalid_argument("unsupported component field: " + key);
    }
    if (source) {
      if (!component.contains("value") || !component["value"].is_number())
        throw std::invalid_argument("V and I source value must be numeric");
      (void)format_number(component["value"].get<double>());
      if (component.contains("phase") && !component.contains("ac"))
        throw std::invalid_argument("phase requires an AC magnitude");
      if (component.contains("ac")) (void)numeric(component, "ac", 0, max_analog_value);
      if (component.contains("phase"))
        (void)numeric(component, "phase", -max_analog_value, max_analog_value);
      if (component.contains("waveform")) (void)waveform_line(component["waveform"]);
    } else if (component.contains("value")) {
      const double value =
        numeric(component, "value", std::numeric_limits<double>::min(), max_analog_value);
      (void)value;
    }

    Json safe_component = component;
    safe_component.erase("ac");
    safe_component.erase("phase");
    safe_component.erase("waveform");
    const Json emitted = device(safe_component);
    const std::string name = upper_ascii(component["name"].get<std::string>());
    const std::string reference = upper_ascii(emitted.at("reference").get<std::string>());
    if (!component_names.insert(name).second || !spice_names.insert(reference).second)
      throw std::invalid_argument(
        "component and normalized SPICE reference IDs must be unique case-insensitively");
    if (source) source_refs.push_back({{"name", name}, {"reference", reference}, {"type", type}});

    const Json& pins = emitted.at("pins");
    for (const Json& pin : pins) {
      if (!pin.is_string()) throw std::invalid_argument("device returned a non-string pin");
      const std::string original = pin.get<std::string>();
      const std::string canonical = upper_ascii(original);
      if (canonical == "GND") throw std::invalid_argument("Use 0 for SPICE ground. GND is reserved");
      const auto [found, inserted] = nets.emplace(canonical, original);
      if (!inserted && found->second != original)
        throw std::invalid_argument("ambiguous net names differ only by case: " + original + " and " +
                                    found->second);
    }

    std::string line = upper_ascii(emitted.at("line").get<std::string>());
    if (source) {
      if (component.contains("ac")) {
        line += " AC " + format_number(component["ac"].get<double>());
        if (component.contains("phase")) line += " " + format_number(component["phase"].get<double>());
      }
      if (component.contains("waveform"))
        line += " " + upper_ascii(waveform_line(component["waveform"]));
    }
    if (line.find('\r') != std::string::npos || line.find('\n') != std::string::npos ||
        line.find('\0') != std::string::npos || line.size() > 4096)
      throw std::invalid_argument("generated component line is invalid or too large");
    element_lines.push_back(std::move(line));

    const auto& definition = emitted.at("definition").get_ref<const std::string&>();
    if (!definition.empty()) {
      if (definition.size() > max_definition_length)
        throw std::invalid_argument("model definition exceeds 64 KiB");
      const std::string model = upper_ascii(component.at("model").get<std::string>());
      const auto [found, inserted] = definitions.emplace(model, definition);
      if (!inserted && found->second != definition)
        throw std::invalid_argument("conflicting model definitions for ID: " + model);
    }
  }
  for (const std::string& node : extra.nodes) {
    const auto [found, inserted] = nets.emplace(upper_ascii(node), node);
    if (!inserted && found->second != node)
      throw std::invalid_argument("ambiguous net names differ only by case: " + node + " and " +
                                  found->second);
  }
  if (extra.ground) nets.emplace("0", "0");
  if (!nets.contains("0")) throw std::invalid_argument("circuit must include ground node 0");
  if (nets.size() - 1 > max_nodes) throw std::invalid_argument("circuit exceeds 512 non-ground nodes");

  const Json analysis = advanced::analysis(circuit, source_refs);
  std::string deck;
  append_block(deck, ".title OpenSCAD circuit");
  append_block(deck, ".option filetype=ascii");
  const std::string analysis_name = analysis.at("analysis").get<std::string>();
  if (analysis_name == "ac" || analysis_name == "dc") append_block(deck, ".save all");
  for (const auto& [id, definition] : definitions) {
    if (component_names.contains(id) || spice_names.contains(id))
      throw std::invalid_argument("model ID conflicts with a component ID: " + id);
    append_block(deck, definition);
  }
  for (const std::string& line : extra.models) append_block(deck, line);
  for (const std::string& line : element_lines) append_block(deck, line);
  for (const std::string& line : extra.elements) append_block(deck, line);
  append_block(deck, analysis.at("line").get_ref<const std::string&>());
  append_block(deck, ".end");

  Json node_names = Json::array();
  for (const auto& [canonical, original] : nets) {
    (void)original;
    node_names.push_back(canonical);
  }
  Json result{
    {"netlist", deck}, {"analysis", analysis.at("analysis")}, {"nodes", std::move(node_names)}};
  if (analysis.contains("sweep")) result["sweep"] = analysis["sweep"];
  return result;
}

}  // namespace scadagent
