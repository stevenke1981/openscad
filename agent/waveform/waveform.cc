#include "waveform.h"
#include "agent.h"
#include "viewer_data.h"
#include <algorithm>
#include <cstddef>
#include <string_view>

#include <algorithm>
#include <cmath>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent {
namespace {

constexpr std::size_t kMaxSamples = 20000;
constexpr std::size_t kMaxSignals = 64;
constexpr std::size_t kMaxSelectedSignals = 16;
constexpr std::size_t kMaxLabelLength = 128;
constexpr std::size_t kMaxPoints = 500000;

struct Trace {
  std::string name;
  std::string unit;
  std::vector<std::optional<double>> primary;
  std::vector<std::optional<double>> secondary;
};

double finite_number(const Json& value, const std::string& where)
{
  if (!value.is_number()) throw std::invalid_argument(where + " must be a number");
  const double number = value.get<double>();
  if (!std::isfinite(number)) throw std::invalid_argument(where + " must be finite");
  return number;
}

const Json& object_member(const Json& object, const std::string& key, const std::string& where)
{
  if (!object.is_object() || !object.contains(key)) {
    throw std::invalid_argument(where + " is missing '" + key + "'");
  }
  return object.at(key);
}

double ac_metric(const Json& value, const char *key, const std::string& where, double fallback)
{
  if (value.contains(key)) return finite_number(value.at(key), where + "." + key);
  return fallback;
}

std::string safe_json_for_script(const Json& value)
{
  std::string const serialized = value.dump();
  std::string escaped;
  escaped.reserve(serialized.size());
  for (const char character : serialized) {
    switch (character) {
    case '<': escaped += "\\u003c"; break;
    case '>': escaped += "\\u003e"; break;
    case '&': escaped += "\\u0026"; break;
    default:  escaped.push_back(character); break;
    }
  }
  return escaped;
}

std::string html_page(const Json& model)
{
  constexpr std::string_view marker = "@PAYLOAD@";
  std::string html(viewerTemplate);
  html.replace(html.find(marker), marker.size(), safe_json_for_script(model));
  return html;
}

}  // namespace

Json waveform(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("waveform arguments must be an object");
  if (!args.contains("analysis") || !args.contains("samples"))
    throw std::invalid_argument("Expected analysis and samples");
  const Json& analysis_value = args.at("analysis");
  if (!analysis_value.is_string()) throw std::invalid_argument("analysis must be a string");
  const std::string analysis = analysis_value.get<std::string>();
  if (analysis != "tran" && analysis != "ac" && analysis != "dc") {
    throw std::invalid_argument("analysis must be tran, ac, or dc");
  }

  const Json& samples = args.at("samples");
  if (!samples.is_array() || samples.empty() || samples.size() > kMaxSamples) {
    throw std::invalid_argument("samples must be a non-empty array with at most 20000 entries");
  }
  const char *axis_key = analysis == "ac" ? "frequency" : analysis == "dc" ? "sweep" : "time";
  std::vector<double> x_values;
  x_values.reserve(samples.size());
  std::set<std::string> available_names;
  for (std::size_t index = 0; index < samples.size(); ++index) {
    const Json& sample = samples[index];
    const std::string where = "samples[" + std::to_string(index) + "]";
    if (!sample.is_object()) throw std::invalid_argument(where + " must be an object");
    const double x = finite_number(object_member(sample, axis_key, where), where + "." + axis_key);
    if (analysis == "ac" && x <= 0.0) {
      throw std::invalid_argument(where +
                                  ".frequency must be greater than zero for logarithmic plotting");
    }
    x_values.push_back(x);
    for (const char *container : {"voltages", "currents"}) {
      if (!sample.contains(container)) continue;
      const Json& values = sample.at(container);
      if (!values.is_object())
        throw std::invalid_argument(where + "." + container + " must be an object");
      for (auto it = values.begin(); it != values.end(); ++it) {
        if (it.key().empty() || it.key().size() > kMaxLabelLength) {
          throw std::invalid_argument(where + "." + container + " has an invalid signal name");
        }
        const std::string prefix = std::string(container) == "voltages" ? "v(" : "i(";
        const std::string name = prefix + it.key() + ")";
        available_names.insert(name);
      }
    }
  }
  if (available_names.empty())
    throw std::invalid_argument("samples contain no voltage or current signals");
  if (available_names.size() > kMaxSignals)
    throw std::invalid_argument("at most 64 signals can be displayed");
  if (samples.size() > kMaxPoints / available_names.size()) {
    throw std::invalid_argument("waveform exceeds 500000 sample-signal points");
  }
  int direction = 0;
  std::vector<std::size_t> sample_order(samples.size());
  for (std::size_t i = 0; i < sample_order.size(); ++i) sample_order[i] = i;
  for (std::size_t i = 1; i < x_values.size(); ++i) {
    if (x_values[i] == x_values[i - 1]) throw std::invalid_argument("sample axis values must be unique");
    const int current = x_values[i] > x_values[i - 1] ? 1 : -1;
    if (direction != 0 && current != direction) {
      throw std::invalid_argument("sample axis values must be monotonic");
    }
    direction = current;
  }
  if (direction < 0) {
    std::ranges::reverse(x_values);
    std::ranges::reverse(sample_order);
  }

  std::vector<std::string> names(available_names.begin(), available_names.end());
  std::vector<std::string> initial;
  if (args.contains("signals")) {
    const Json& requested = args.at("signals");
    if (!requested.is_array()) throw std::invalid_argument("signals must be an array");
    if (requested.size() > kMaxSelectedSignals) {
      throw std::invalid_argument("signals may contain at most 16 selected traces");
    }
    std::set<std::string> seen;
    for (const auto& i : requested) {
      if (!i.is_string()) throw std::invalid_argument("signals entries must be strings");
      const std::string name = i.get<std::string>();
      if (!available_names.contains(name))
        throw std::invalid_argument("unknown waveform signal: " + name);
      if (!seen.insert(name).second) throw std::invalid_argument("signals must not contain duplicates");
      initial.push_back(name);
    }
  }
  if (initial.empty()) {
    for (const auto& name : names) {
      if (name.starts_with("v(") && name != "v(0)") initial.push_back(name);
      if (initial.size() == 4) break;
    }
    if (initial.empty()) initial.push_back(names.front());
  }

  std::vector<Trace> traces;
  traces.reserve(names.size());
  for (const std::string& name : names) {
    Trace trace{
      .name = name, .unit = name.starts_with("v(") ? "V" : "A", .primary = {}, .secondary = {}};
    trace.primary.reserve(samples.size());
    trace.secondary.reserve(samples.size());
    const bool voltage = name.starts_with("v(");
    const std::string key = name.substr(2, name.size() - 3);
    for (const std::size_t sample_index : sample_order) {
      const Json& sample = samples[sample_index];
      const char *container = voltage ? "voltages" : "currents";
      if (!sample.contains(container) || !sample.at(container).contains(key)) {
        trace.primary.emplace_back(std::nullopt);
        trace.secondary.emplace_back(std::nullopt);
        continue;
      }
      const Json& value = sample.at(container).at(key);
      const std::string where = name + " sample";
      if (analysis != "ac") {
        trace.primary.emplace_back(finite_number(value, where));
        trace.secondary.emplace_back(std::nullopt);
      } else {
        if (!value.is_object()) throw std::invalid_argument(where + " must be an AC value object");
        const double magnitude =
          finite_number(object_member(value, "magnitude", where), where + ".magnitude");
        const double db_fallback = magnitude == 0.0 ? -600.0 : 20.0 * std::log10(magnitude);
        const double db = ac_metric(value, "db", where, db_fallback);
        const double phase = finite_number(object_member(value, "phase", where), where + ".phase");
        trace.primary.emplace_back(db);
        trace.secondary.emplace_back(phase);
      }
    }
    traces.push_back(std::move(trace));
  }

  std::string title;
  if (args.contains("title")) {
    if (!args.at("title").is_string()) throw std::invalid_argument("title must be a string");
    title = args.at("title").get<std::string>();
    if (title.size() > kMaxLabelLength) throw std::invalid_argument("title must not exceed 128 bytes");
  }
  double x_min = x_values.front();
  double x_max = x_values.back();
  if (x_min == x_max) {
    if (analysis == "ac") {
      x_min /= std::sqrt(10.0);
      x_max *= std::sqrt(10.0);
    } else {
      const double padding = std::max(std::abs(x_min) * 0.05, 1.0);
      x_min -= padding;
      x_max += padding;
    }
  }
  std::string unit = analysis == "tran" ? "s" : "";
  if (analysis == "dc" && args.contains("sweep")) {
    const auto source = args.at("sweep").value("source", std::string{});
    if (source.starts_with('V') || source.starts_with('v')) unit = "V";
    if (source.starts_with('I') || source.starts_with('i')) unit = "A";
  }
  Json model{{"analysis", analysis}, {"title", title},    {"samples", samples.size()},
             {"xLabel", axis_key},   {"xUnit", unit},     {"xMin", x_min},
             {"xMax", x_max},        {"initial", initial}};
  Json trace_data = Json::array();
  for (const Trace& trace : traces) {
    Json item{{"name", trace.name},
              {"unit", trace.unit},
              {"value", Json::array()},
              {"db", Json::array()},
              {"phase", Json::array()}};
    for (std::size_t index = 0; index < x_values.size(); ++index) {
      const auto& primary = trace.primary[index];
      const Json point = primary ? Json{{"x", x_values[index]}, {"y", *primary}} : Json(nullptr);
      item[analysis == "ac" ? "db" : "value"].push_back(point);
      if (analysis == "ac") {
        const auto& secondary = trace.secondary[index];
        const Json phase = secondary ? Json{{"x", x_values[index]}, {"y", *secondary}} : Json(nullptr);
        item["phase"].push_back(phase);
      }
    }
    trace_data.push_back(std::move(item));
  }
  model["traces"] = std::move(trace_data);
  const std::string html = html_page(model);
  Json summary{{"analysis", analysis}, {"samples", samples.size()},
               {"signals", names},     {"selected", initial},
               {"x_min", x_min},       {"x_max", x_max}};
  return Json{{"html", html}, {"summary", std::move(summary)}};
}

}  // namespace scadagent
