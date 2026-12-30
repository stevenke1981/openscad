#include "agent.h"
#include <utility>
#include "spice.h"

#include "../models/models.h"

#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace scadagent {
namespace {

constexpr std::size_t max_components = 2048;
constexpr std::size_t max_nodes = 512;
constexpr std::size_t max_deck_length = 1024uz * 1024;
constexpr std::uint64_t max_steps = 100000;

std::string upper_ascii(std::string_view text)
{
  std::string result;
  result.reserve(text.size());
  for (const unsigned char ch : text) result.push_back(static_cast<char>(std::toupper(ch)));
  return result;
}

std::string format_number(double value)
{
  if (!std::isfinite(value)) throw std::invalid_argument("transient time must be finite");
  std::array<char, 64> buffer{};
  const auto converted =
    std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::general);
  if (converted.ec != std::errc{}) throw std::invalid_argument("cannot format transient time");
  return {buffer.data(), converted.ptr};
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

Json netlist(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("netlist arguments must be an object");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "components" && key != "step" && key != "steps" && key != "uic")
      throw std::invalid_argument("unsupported netlist field: " + key);
  }
  if (!args.contains("components") || !args["components"].is_array())
    throw std::invalid_argument("components must be an array");
  if (args["components"].empty()) throw std::invalid_argument("components must not be empty");
  if (args["components"].size() > max_components)
    throw std::invalid_argument("components must not exceed 2048 elements");

  const bool has_step = args.contains("step");
  const bool has_steps = args.contains("steps");
  if (has_step != has_steps) throw std::invalid_argument("step and steps must be provided together");
  if (args.contains("uic") && !args["uic"].is_boolean())
    throw std::invalid_argument("uic must be a boolean");
  if (!has_step && args.contains("uic"))
    throw std::invalid_argument("uic requires a transient analysis with step and steps");
  const bool uic = args.contains("uic") ? args["uic"].get<bool>() : true;
  std::string analysis = "op";
  std::string analysis_line = ".op";
  if (has_step) {
    if (!args["step"].is_number()) throw std::invalid_argument("step must be a finite positive number");
    const double step = args["step"].get<double>();
    if (!std::isfinite(step) || step <= 0)
      throw std::invalid_argument("step must be a finite positive number");
    if (!args["steps"].is_number_integer() && !args["steps"].is_number_unsigned())
      throw std::invalid_argument("steps must be a positive integer");
    std::uint64_t steps = 0;
    if (args["steps"].is_number_unsigned()) steps = args["steps"].get<std::uint64_t>();
    else {
      const std::int64_t signed_steps = args["steps"].get<std::int64_t>();
      if (signed_steps > 0) steps = static_cast<std::uint64_t>(signed_steps);
    }
    if (steps == 0 || steps > max_steps)
      throw std::invalid_argument("steps must be between 1 and 100000");
    const double stop = step * static_cast<double>(steps);
    if (!std::isfinite(stop) || stop <= 0)
      throw std::invalid_argument("step multiplied by steps must be finite and positive");
    analysis = "tran";
    analysis_line = ".tran " + format_number(step) + " " + format_number(stop) + (uic ? " uic" : "");
  }

  std::set<std::string> component_names;
  std::set<std::string> spice_names;
  std::map<std::string, std::string> nets;
  std::map<std::string, std::string> definitions;
  std::vector<std::string> element_lines;
  element_lines.reserve(args["components"].size());
  for (const auto& component : args["components"]) {
    // Only the model catalog emits element lines and fixed definitions. Never copy user text.
    const Json emitted = device(component);
    const auto name = upper_ascii(component.at("name").get<std::string>());
    const auto reference = upper_ascii(emitted.at("reference").get<std::string>());
    if (!component_names.insert(name).second || !spice_names.insert(reference).second)
      throw std::invalid_argument("Duplicate SPICE component or normalized reference: " + name);
    for (const auto& pin : emitted.at("pins")) {
      const auto& original = pin.get_ref<const std::string&>();
      const auto canonical = upper_ascii(original);
      if (canonical == "GND") throw std::invalid_argument("Use 0 for SPICE ground. GND is reserved");
      const auto [it, inserted] = nets.emplace(canonical, original);
      if (!inserted && it->second != original)
        throw std::invalid_argument("Ambiguous nets differ only by case: " + original + " and " +
                                    it->second);
    }
    element_lines.push_back(upper_ascii(emitted.at("line").get<std::string>()));
    const auto& definition = emitted.at("definition").get_ref<const std::string&>();
    if (!definition.empty())
      definitions.emplace(upper_ascii(component.at("model").get<std::string>()), definition);
  }
  if (!nets.contains("0")) throw std::invalid_argument("circuit must include ground node 0");
  if (nets.size() - 1 > max_nodes) throw std::invalid_argument("circuit exceeds 512 non-ground nodes");

  std::string deck;
  append_block(deck, ".title OpenSCAD circuit");
  append_block(deck, ".option filetype=ascii");
  for (const auto& [id, definition] : definitions) {
    if (component_names.contains(id) || spice_names.contains(id))
      throw std::invalid_argument("Model ID conflicts with a component ID: " + id);
    append_block(deck, definition);
  }
  for (const std::string& line : element_lines) append_block(deck, line);
  append_block(deck, analysis_line);
  append_block(deck, ".end");

  Json node_names = Json::array();
  for (const auto& [canonical, original] : nets) {
    (void)original;
    node_names.push_back(canonical);
  }
  return Json{{"netlist", deck}, {"analysis", analysis}, {"nodes", std::move(node_names)}};
}

}  // namespace scadagent
