#include "solver.h"

#include "../agent_process.h"
#include "agent.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <istream>
#include <ios>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scadagent {
namespace {

constexpr std::size_t kMaxDeckBytes = 1024uz * 1024;
constexpr std::size_t kMaxRawBytes = 16uz * 1024 * 1024;
constexpr std::size_t kMaxVariables = 2048;
constexpr std::size_t kMaxValues = 250000;
constexpr std::size_t kMaxAcPointsPerDecade = 10000;
constexpr std::size_t kMaxDcPoints = 100000;
constexpr std::size_t kMaxLineLength = 4096;

std::string lower_ascii(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

std::string_view trim(std::string_view text)
{
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
    text.remove_suffix(1);
  return text;
}

bool finite_field(const Json& object, const char *key, double& value)
{
  if (!object.contains(key) || !object[key].is_number()) return false;
  value = object[key].get<double>();
  return std::isfinite(value);
}

std::size_t integer_field(const Json& object, const char *key, std::size_t limit)
{
  if (!object.contains(key) || (!object[key].is_number_integer() && !object[key].is_number_unsigned()))
    throw std::invalid_argument(std::string("sweep.") + key + " must be an integer");
  std::uint64_t value = 0;
  if (object[key].is_number_unsigned()) value = object[key].get<std::uint64_t>();
  else {
    const auto signed_value = object[key].get<std::int64_t>();
    if (signed_value < 0) throw std::invalid_argument(std::string("sweep.") + key + " must be positive");
    value = static_cast<std::uint64_t>(signed_value);
  }
  if (value == 0 || value > limit)
    throw std::invalid_argument(std::string("sweep.") + key + " exceeds the supported range");
  return static_cast<std::size_t>(value);
}

double parse_double(std::string_view text, const char *context)
{
  if (text.empty()) throw std::runtime_error(std::string("Missing ngspice ") + context);
  double value = 0.0;
  const auto parsed =
    std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::general);
  if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !std::isfinite(value))
    throw std::runtime_error(std::string("Invalid or non-finite ngspice ") + context);
  return value;
}

std::string raw_field(std::istream& input, const std::string& label)
{
  std::string line;
  while (std::getline(input, line)) {
    if (line.ends_with('\r')) line.pop_back();
    if (line.starts_with(label)) return std::string(trim(std::string_view(line).substr(label.size())));
  }
  throw std::runtime_error("Missing ngspice raw field " + label);
}

std::size_t raw_count(std::istream& input, const std::string& label, std::size_t limit)
{
  const std::string value = raw_field(input, label);
  std::size_t result = 0;
  const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
  if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size() || result == 0 ||
      result > limit)
    throw std::runtime_error("Invalid or excessive ngspice " + label);
  return result;
}

std::vector<std::string_view> tokens(std::string_view line)
{
  std::vector<std::string_view> result;
  for (std::size_t i = 0; i < line.size();) {
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) ++i;
    if (i == line.size()) break;
    const std::size_t start = i;
    while (i < line.size() && line[i] != ' ' && line[i] != '\t' && line[i] != '\r') ++i;
    result.push_back(line.substr(start, i - start));
  }
  return result;
}

struct Column {
  std::string name;
  std::string type;
};

std::string variable_node(const Column& column, char prefix, const char *kind)
{
  const std::string start = std::string(1, prefix) + "(";
  if (!column.name.starts_with(start) || !column.name.ends_with(')') ||
      column.name.size() <= start.size() + 1)
    throw std::runtime_error(std::string("Unexpected ngspice ") + kind + " vector " + column.name);
  return column.name.substr(start.size(), column.name.size() - start.size() - 1);
}

bool close_enough(double actual, double expected)
{
  const double tolerance = std::max(1e-10, std::abs(expected) * 1e-7);
  return std::abs(actual - expected) <= tolerance;
}

struct SweepSpec {
  std::string analysis;
  std::string scale;
  std::string source;
  double start;
  double stop;
  double step = 0.0;
  std::size_t points = 0;
  std::size_t sample_count = 0;
};

void validate_netlist(const std::string& text, const SweepSpec& spec, std::size_t node_count)
{
  if (text.empty() || text.size() > kMaxDeckBytes)
    throw std::invalid_argument("normalized netlist is empty or exceeds 1 MiB");
  if (text.find('\0') != std::string::npos)
    throw std::invalid_argument("normalized netlist contains a null byte");
  bool found_analysis = false;
  bool found_end = false;
  bool found_ascii = false;
  bool found_save_all = false;
  std::size_t element_count = 0;
  std::istringstream lines(text);
  std::string line;
  while (std::getline(lines, line)) {
    if (line.ends_with('\r')) line.pop_back();
    if (line.size() > kMaxLineLength)
      throw std::invalid_argument("normalized netlist line exceeds 4096 bytes");
    const auto content = trim(line);
    if (content.empty()) continue;
    for (unsigned char const c : content) {
      const bool valid = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
                         c == ' ' || c == '\t' || c == '.' || c == '_' || c == ':' || c == '$' ||
                         c == '+' || c == '-' || c == '(' || c == ')' || c == ',' || c == '=';
      if (!valid) throw std::invalid_argument("normalized netlist contains a disallowed character");
    }
    const std::string normalized = lower_ascii(std::string(content));
    if (normalized.starts_with(".control") || normalized.starts_with(".shell") ||
        normalized.starts_with(".include") || normalized.starts_with(".lib") ||
        normalized.starts_with(".exec") || normalized.starts_with(".circbyline"))
      throw std::invalid_argument("normalized netlist contains a forbidden directive");
    if (normalized == ".end") {
      if (found_end) throw std::invalid_argument("normalized netlist has multiple .end directives");
      found_end = true;
      continue;
    }
    if (found_end) throw std::invalid_argument(".end must be the final netlist directive");
    const auto pieces = tokens(normalized);
    if (normalized.starts_with(".ac ")) {
      if (spec.analysis != "ac" || found_analysis || pieces.size() != 5 || pieces[1] != spec.scale)
        throw std::invalid_argument("netlist analysis does not match normalized AC sweep");
      std::size_t points = 0;
      const auto parsed = std::from_chars(pieces[2].data(), pieces[2].data() + pieces[2].size(), points);
      if (parsed.ec != std::errc{} || parsed.ptr != pieces[2].data() + pieces[2].size() ||
          points != spec.points || !close_enough(parse_double(pieces[3], "AC start"), spec.start) ||
          !close_enough(parse_double(pieces[4], "AC stop"), spec.stop))
        throw std::invalid_argument("netlist AC range differs from normalized sweep metadata");
      found_analysis = true;
    } else if (normalized.starts_with(".dc ")) {
      if (spec.analysis != "dc" || found_analysis || pieces.size() != 5 ||
          lower_ascii(std::string(pieces[1])) != lower_ascii(spec.source))
        throw std::invalid_argument("netlist analysis does not match normalized DC sweep");
      if (!close_enough(parse_double(pieces[2], "DC start"), spec.start) ||
          !close_enough(parse_double(pieces[3], "DC stop"), spec.stop) ||
          !close_enough(parse_double(pieces[4], "DC step"), spec.step))
        throw std::invalid_argument("netlist DC range differs from normalized sweep metadata");
      found_analysis = true;
    } else if (normalized.front() == '.') {
      const auto space = normalized.find(' ');
      const std::string directive = normalized.substr(0, space);
      if (directive != ".title" && directive != ".option" && directive != ".save" &&
          directive != ".model" && directive != ".subckt" && directive != ".ends")
        throw std::invalid_argument("normalized netlist contains an unsupported directive");
      if (normalized == ".option filetype=ascii") found_ascii = true;
      if (normalized == ".save all") found_save_all = true;
    } else {
      ++element_count;
    }
  }
  if (!found_analysis || !found_end || !found_ascii || !found_save_all)
    throw std::invalid_argument(
      "normalized netlist requires one sweep, ASCII raw output, .save all, and a final .end");
  if (spec.sample_count > kMaxValues / (node_count + element_count + 1))
    throw std::invalid_argument("normalized sweep exceeds the total raw value limit");
}

struct ComplexValue {
  double real;
  double imag;
};

ComplexValue parse_complex(std::string_view text)
{
  const auto comma = text.find(',');
  if (comma == std::string_view::npos || text.find(',', comma + 1) != std::string_view::npos)
    throw std::runtime_error("Invalid ngspice complex value");
  return {.real = parse_double(text.substr(0, comma), "real component"),
          .imag = parse_double(text.substr(comma + 1), "imaginary component")};
}

double parse_complex_real(std::string_view text)
{
  const auto comma = text.find(',');
  if (comma == std::string_view::npos) throw std::runtime_error("Invalid ngspice complex scale");
  return parse_double(text.substr(0, comma), "complex scale");
}

Json ac_value(const ComplexValue& value)
{
  const double magnitude = std::hypot(value.real, value.imag);
  if (!std::isfinite(magnitude)) throw std::runtime_error("Non-finite ngspice magnitude");
  constexpr double floor_magnitude = 1e-15;
  const double db = 20.0 * std::log10(std::max(magnitude, floor_magnitude));
  const double phase = std::atan2(value.imag, value.real) * (180.0 / std::acos(-1.0));
  return Json{
    {"real", value.real}, {"imag", value.imag}, {"magnitude", magnitude}, {"db", db}, {"phase", phase}};
}

SweepSpec validate_sweep(const Json& deck)
{
  if (!deck.is_object() || !deck.contains("netlist") || !deck["netlist"].is_string() ||
      !deck.contains("analysis") || !deck["analysis"].is_string() || !deck.contains("sweep") ||
      !deck["sweep"].is_object())
    throw std::invalid_argument("normalized sweep deck requires netlist, analysis, and sweep fields");
  const std::string analysis = deck["analysis"].get<std::string>();
  if (analysis != "ac" && analysis != "dc")
    throw std::invalid_argument("sweep analysis must be ac or dc");
  double start = 0.0;
  double stop = 0.0;
  if (!finite_field(deck["sweep"], "start", start) || !finite_field(deck["sweep"], "stop", stop))
    throw std::invalid_argument("sweep start and stop must be finite numbers");

  SweepSpec spec{.analysis = analysis, .scale = "", .source = "", .start = start, .stop = stop};
  if (analysis == "ac") {
    if (!deck["sweep"].contains("scale") || !deck["sweep"]["scale"].is_string())
      throw std::invalid_argument("AC sweep requires a scale of dec, lin, or oct");
    spec.scale = deck["sweep"]["scale"].get<std::string>();
    if (spec.scale != "dec" && spec.scale != "lin" && spec.scale != "oct")
      throw std::invalid_argument("AC sweep scale must be dec, lin, or oct");
    spec.points =
      integer_field(deck["sweep"], "points", spec.scale == "lin" ? kMaxValues : kMaxAcPointsPerDecade);
    if (spec.scale == "lin") {
      if (start < 0.0 || stop < start || spec.points < 2)
        throw std::invalid_argument(
          "linear AC sweep requires 0 <= start <= stop and at least two points");
    } else if (start <= 0.0 || stop <= start) {
      throw std::invalid_argument("logarithmic AC sweep requires 0 < start < stop");
    }
    const double span = spec.scale == "dec"   ? std::log10(stop / start)
                        : spec.scale == "oct" ? std::log2(stop / start)
                                              : 0.0;
    const double dec_points = spec.scale == "lin"
                                ? static_cast<double>(spec.points)
                                : std::floor(span * static_cast<double>(spec.points) + 1e-10) + 1.0;
    if (!std::isfinite(dec_points) || dec_points > static_cast<double>(kMaxValues))
      throw std::invalid_argument("AC sweep exceeds the sample limit");
    spec.sample_count = spec.scale == "lin" && start == stop ? 1 : static_cast<std::size_t>(dec_points);
  } else {
    if (!deck["sweep"].contains("source") || !deck["sweep"]["source"].is_string())
      throw std::invalid_argument("DC sweep requires a source reference");
    spec.source = deck["sweep"]["source"].get<std::string>();
    if (spec.source.empty() || spec.source.size() > 128 ||
        !std::ranges::all_of(spec.source, [](unsigned char c) {
          return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
        }))
      throw std::invalid_argument("DC sweep source must be a safe SPICE reference");
    if (!finite_field(deck["sweep"], "step", spec.step) || spec.step == 0.0)
      throw std::invalid_argument("DC sweep step must be finite and non-zero");
    if ((stop - start) * spec.step < 0.0)
      throw std::invalid_argument("DC sweep step direction does not reach stop");
    const double count = std::floor(std::abs((stop - start) / spec.step) + 1e-10) + 1.0;
    if (!std::isfinite(count) || count < 1.0 || count > static_cast<double>(kMaxDcPoints))
      throw std::invalid_argument("DC sweep exceeds the sample limit");
    spec.sample_count = static_cast<std::size_t>(count);
  }
  return spec;
}

Json read_raw(std::istream& input, const SweepSpec& spec)
{
  const std::string plot = raw_field(input, "Plotname:");
  const std::string flags = raw_field(input, "Flags:");
  const bool ac = spec.analysis == "ac";
  if (plot != (ac ? "AC Analysis" : "DC transfer characteristic") || flags != (ac ? "complex" : "real"))
    throw std::runtime_error("Unexpected ngspice raw plot or flags for sweep analysis");
  const std::size_t variable_count = raw_count(input, "No. Variables:", kMaxVariables);
  if (variable_count < 2) throw std::runtime_error("ngspice raw plot has no result vectors");
  const std::size_t point_count = raw_count(input, "No. Points:", kMaxValues / variable_count);
  if (point_count * variable_count > kMaxValues)
    throw std::runtime_error("ngspice raw plot exceeds the value limit");
  if (point_count != spec.sample_count)
    throw std::runtime_error("ngspice raw point count does not match the requested sweep");

  (void)raw_field(input, "Variables:");
  std::vector<Column> columns(variable_count);
  std::string line;
  for (std::size_t i = 0; i < variable_count; ++i) {
    if (!std::getline(input, line)) throw std::runtime_error("Truncated ngspice variable table");
    const auto pieces = tokens(line);
    if (pieces.size() < 3) throw std::runtime_error("Invalid ngspice variable table");
    std::size_t index = 0;
    const auto parsed = std::from_chars(pieces[0].data(), pieces[0].data() + pieces[0].size(), index);
    if (parsed.ec != std::errc{} || parsed.ptr != pieces[0].data() + pieces[0].size() || index != i)
      throw std::runtime_error("Invalid ngspice variable index");
    columns[i] = {.name = lower_ascii(std::string(pieces[1])),
                  .type = lower_ascii(std::string(pieces[2]))};
    if (columns[i].name.size() > 256) throw std::runtime_error("ngspice vector name exceeds the limit");
  }
  if (ac) {
    if (columns[0].name != "frequency" || columns[0].type != "frequency")
      throw std::runtime_error("AC raw file is missing frequency scale");
  } else {
    const auto& scale = columns[0];
    const bool voltage_scale =
      scale.type == "voltage" && scale.name.starts_with("v(") && scale.name.ends_with("-sweep)");
    const bool current_scale =
      scale.type == "current" && scale.name.starts_with("i(") && scale.name.ends_with("-sweep)");
    if (!voltage_scale && !current_scale) throw std::runtime_error("DC raw file is missing sweep scale");
  }

  Json samples = Json::array();
  double previous_scale = spec.start - (spec.step == 0 ? 0.0 : spec.step);
  const std::string values_label = raw_field(input, "Values:");
  (void)values_label;
  for (std::size_t row = 0; row < point_count; ++row) {
    if (!std::getline(input, line)) throw std::runtime_error("Truncated ngspice values table");
    const auto first = tokens(line);
    if (first.size() != 2) throw std::runtime_error("Invalid ngspice point header");
    std::size_t row_index = 0;
    const auto parsed_index =
      std::from_chars(first[0].data(), first[0].data() + first[0].size(), row_index);
    if (parsed_index.ec != std::errc{} || parsed_index.ptr != first[0].data() + first[0].size() ||
        row_index != row)
      throw std::runtime_error("Invalid ngspice point index");
    // tokens() borrows line. Consume each value before the next getline replaces it.
    const double scale = ac ? parse_complex_real(first[1]) : parse_double(first[1], "DC sweep value");
    std::vector<ComplexValue> values(variable_count);
    for (std::size_t column = 1; column < variable_count; ++column) {
      if (!std::getline(input, line)) throw std::runtime_error("Truncated ngspice vector values");
      const auto parts = tokens(line);
      if (parts.size() != 1) throw std::runtime_error("Invalid ngspice vector value line");
      values[column] = ac ? parse_complex(parts[0])
                          : ComplexValue{.real = parse_double(parts[0], "DC result"), .imag = 0.0};
    }
    if (ac) {
      if (scale < 0.0 ||
          (row > 0 && (spec.start == spec.stop ? scale != previous_scale : scale <= previous_scale)))
        throw std::runtime_error("Invalid ngspice frequency grid");
      if (scale < spec.start - std::abs(spec.start) * 1e-9 ||
          scale > spec.stop + std::abs(spec.stop) * 1e-9)
        throw std::runtime_error("ngspice frequency is outside requested sweep range");
    } else {
      const double expected = spec.start + static_cast<double>(row) * spec.step;
      if (!close_enough(scale, expected))
        throw std::runtime_error("ngspice DC sweep does not match requested range");
    }
    previous_scale = scale;
    Json voltages = Json::object();
    Json currents = Json::object();
    for (std::size_t column = 1; column < variable_count; ++column) {
      const Column& vector = columns[column];
      if (vector.type == "voltage") {
        const std::string node = variable_node(vector, 'v', "voltage");
        if (voltages.contains(node))
          throw std::runtime_error("Duplicate ngspice voltage vector " + node);
        voltages[node] = ac ? ac_value(values[column]) : Json(values[column].real);
      } else if (vector.type == "current") {
        const std::string branch = variable_node(vector, 'i', "current");
        if (currents.contains(branch))
          throw std::runtime_error("Duplicate ngspice current vector " + branch);
        currents[branch] = ac ? ac_value(values[column]) : Json(values[column].real);
      } else throw std::runtime_error("Unsupported ngspice vector type " + vector.type);
    }
    if (voltages.empty() && currents.empty())
      throw std::runtime_error("ngspice raw plot contains no output vectors");
    samples.push_back(
      ac ? Json{{"frequency", scale},
                {"voltages", std::move(voltages)},
                {"currents", std::move(currents)}}
         : Json{{"sweep", scale}, {"voltages", std::move(voltages)}, {"currents", std::move(currents)}});
  }
  if (!close_enough(samples[0][ac ? "frequency" : "sweep"].get<double>(), spec.start))
    throw std::runtime_error("ngspice raw sweep start does not match the requested range");
  const double last = samples.back()[ac ? "frequency" : "sweep"].get<double>();
  if ((ac && spec.scale == "lin") || !ac) {
    if (!close_enough(last, spec.stop))
      throw std::runtime_error("ngspice raw sweep stop does not match the requested range");
  } else if (last > spec.stop && !close_enough(last, spec.stop)) {
    throw std::runtime_error("ngspice raw logarithmic sweep exceeded the requested stop");
  }
  return Json{{"analysis", spec.analysis}, {"backend", "ngspice"}, {"samples", std::move(samples)}};
}

}  // namespace

Json solveSweep(const Json& deck, const fs::path& executable, const fs::path& directory)
{
  const SweepSpec spec = validate_sweep(deck);
  const std::string netlist = deck["netlist"].get<std::string>();
  std::size_t node_count = 512;
  if (deck.contains("nodes")) {
    if (!deck["nodes"].is_array() || deck["nodes"].size() > 513)
      throw std::invalid_argument("normalized deck nodes must be an array of at most 513 names");
    node_count = deck["nodes"].size();
  }
  validate_netlist(netlist, spec, node_count);
  if (!executable.is_absolute() || !fs::is_regular_file(executable))
    throw std::invalid_argument("ngspice executable must be an absolute regular file");
  if (!directory.is_absolute() || !fs::is_directory(directory))
    throw std::invalid_argument("SPICE work directory must be an existing absolute directory");

  const fs::path source = directory / "advanced-sweep.cir";
  const fs::path raw = directory / "advanced-sweep.raw";
  if (fs::exists(source) || fs::exists(raw))
    throw std::invalid_argument("SPICE work directory must be fresh");
  std::ofstream output(source, std::ios::binary);
  if (!output) throw std::runtime_error("Unable to create the normalized SPICE deck");
  output.write(netlist.data(), static_cast<std::streamsize>(netlist.size()));
  if (netlist.back() != '\n') output.put('\n');
  output.close();
  if (!output) throw std::runtime_error("Unable to write the normalized SPICE deck");

  const std::string log = runNgspice(executable, source, raw).at("diagnostics").get<std::string>();
  const std::string lower_log = lower_ascii(log);
  if (!fs::is_regular_file(raw) || lower_log.find("error:") != std::string::npos ||
      lower_log.find("simulation(s) aborted") != std::string::npos ||
      lower_log.find("singular matrix") != std::string::npos)
    throw std::runtime_error("ngspice sweep failed: " + log);
  const auto raw_size = fs::file_size(raw);
  if (raw_size == 0 || raw_size > kMaxRawBytes)
    throw std::runtime_error("ngspice raw output is empty or exceeds 16 MiB");
  std::ifstream input(raw, std::ios::binary);
  if (!input) throw std::runtime_error("Unable to read ngspice raw output");
  Json result = read_raw(input, spec);
  result["sweep"] = deck.at("sweep");
  if (lower_log.find("warning:") != std::string::npos) result["diagnostics"] = log;
  return result;
}

}  // namespace scadagent
