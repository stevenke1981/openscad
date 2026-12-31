#include "samples.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::eda {
namespace {

constexpr std::size_t kMaxChannelSamples = 250000;

struct Channel {
  std::string name;
  std::string kind;
  std::string unit;
  std::string key;
  std::vector<Json> values;
};

double finite_number(const Json& value, const std::string& where)
{
  if (!value.is_number()) throw std::invalid_argument(where + " must be a number");
  const double number = value.get<double>();
  if (!std::isfinite(number)) throw std::invalid_argument(where + " must be finite");
  return number;
}

void require_member(const Json& object, const char *key, const std::string& where)
{
  if (!object.is_object() || !object.contains(key)) {
    throw std::invalid_argument(where + " is missing '" + key + "'");
  }
}

double complex_number(const Json& value, const char *key, const std::string& where)
{
  require_member(value, key, where);
  return finite_number(value.at(key), where + "." + key);
}

void validate_value(const Json& value, bool ac, const std::string& where)
{
  if (!ac) {
    (void)finite_number(value, where);
    return;
  }
  if (!value.is_object()) throw std::invalid_argument(where + " must be a complex AC value object");
  for (const char *field : {"real", "imag", "magnitude", "db", "phase"}) {
    (void)complex_number(value, field, where);
  }
}

std::string csv_field(std::string value)
{
  if (value.find_first_of(",\"\r\n") == std::string::npos) return value;
  std::string quoted = "\"";
  for (const char character : value) {
    if (character == '"') quoted.push_back('"');
    quoted.push_back(character);
  }
  quoted.push_back('"');
  return quoted;
}

std::string number_text(double value)
{
  std::ostringstream stream;
  stream.imbue(std::locale::classic());
  stream << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
  return stream.str();
}

Json ac_value(double real, double imaginary)
{
  const double magnitude = std::hypot(real, imaginary);
  if (!std::isfinite(magnitude)) throw std::invalid_argument("interpolated AC magnitude is not finite");
  constexpr double floor_magnitude = 1e-15;
  return Json{{"real", real},
              {"imag", imaginary},
              {"magnitude", magnitude},
              {"db", 20.0 * std::log10(std::max(magnitude, floor_magnitude))},
              {"phase", std::atan2(imaginary, real) * (180.0 / std::acos(-1.0))}};
}

Json interpolate(const std::vector<double>& x_values, const std::vector<Json>& values, double x, bool ac,
                 int direction)
{
  if (values.size() == 1) return values.front();
  const auto to_ordered = [direction](double value) { return direction < 0 ? -value : value; };
  const double target = to_ordered(x);
  std::size_t upper = 0;
  while (upper < x_values.size() && to_ordered(x_values[upper]) < target) ++upper;
  if (upper < x_values.size() && x_values[upper] == x) return values[upper];
  if (upper == 0) return values.front();
  if (upper == x_values.size()) return values.back();
  const std::size_t lower = upper - 1;
  if (values[lower].is_null() || values[upper].is_null()) return nullptr;
  const double left_x = x_values[lower];
  const double right_x = x_values[upper];
  double fraction = 0.0;
  if (ac) {
    fraction = (std::log(x) - std::log(left_x)) / (std::log(right_x) - std::log(left_x));
  } else {
    const double scale = std::max({std::abs(left_x), std::abs(right_x), std::abs(x)});
    fraction = (x / scale - left_x / scale) / (right_x / scale - left_x / scale);
  }
  if (!ac) {
    const double left = values[lower].get<double>();
    const double right = values[upper].get<double>();
    const double value = std::lerp(left, right, fraction);
    if (!std::isfinite(value)) throw std::invalid_argument("interpolated cursor value is not finite");
    return value;
  }
  const double left_real = values[lower].at("real").get<double>();
  const double left_imag = values[lower].at("imag").get<double>();
  const double right_real = values[upper].at("real").get<double>();
  const double right_imag = values[upper].at("imag").get<double>();
  return ac_value(std::lerp(left_real, right_real, fraction),
                  std::lerp(left_imag, right_imag, fraction));
}

std::string_view axis_unit(const std::string& analysis, const Json& result)
{
  if (analysis == "tran") return "s";
  if (analysis == "ac") return "Hz";
  if (result.contains("sweep") && result.at("sweep").is_object() &&
      result.at("sweep").contains("source") && result.at("sweep").at("source").is_string()) {
    const std::string source = result.at("sweep").at("source").get<std::string>();
    if (!source.empty() && (source[0] == 'V' || source[0] == 'v')) return "V";
    if (!source.empty() && (source[0] == 'I' || source[0] == 'i')) return "A";
  }
  return "";
}

}  // namespace

Json samples(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("samples arguments must be an object");
  require_member(args, "result", "samples arguments");
  const Json& result = args.at("result");
  if (!result.is_object()) throw std::invalid_argument("result must be an object");
  require_member(result, "analysis", "result");
  const Json& analysis_value = result.at("analysis");
  if (!analysis_value.is_string()) throw std::invalid_argument("result.analysis must be a string");
  const std::string analysis = analysis_value.get<std::string>();
  if (analysis != "tran" && analysis != "ac" && analysis != "dc") {
    throw std::invalid_argument("result.analysis must be tran, ac, or dc");
  }
  const char *axis_key = analysis == "tran" ? "time" : analysis == "ac" ? "frequency" : "sweep";
  const char *axis_label = analysis == "tran" ? "Time" : analysis == "ac" ? "Frequency" : "Sweep";
  require_member(result, "samples", "result");
  const Json& raw_samples = result.at("samples");
  if (!raw_samples.is_array() || raw_samples.empty() || raw_samples.size() > 100000) {
    throw std::invalid_argument("result.samples must contain between 1 and 100000 samples");
  }

  std::vector<double> x_values;
  x_values.reserve(raw_samples.size());
  std::set<std::string> voltage_keys;
  std::set<std::string> current_keys;
  int direction = 0;
  for (std::size_t index = 0; index < raw_samples.size(); ++index) {
    const Json& sample = raw_samples[index];
    const std::string where = "result.samples[" + std::to_string(index) + "]";
    if (!sample.is_object()) throw std::invalid_argument(where + " must be an object");
    require_member(sample, axis_key, where);
    const double x = finite_number(sample.at(axis_key), where + "." + axis_key);
    if (analysis == "ac" && x <= 0.0) {
      throw std::invalid_argument(where + ".frequency must be greater than zero");
    }
    if (index != 0) {
      const int current_direction = x > x_values.back() ? 1 : x < x_values.back() ? -1 : 0;
      if (current_direction == 0) throw std::invalid_argument("sample axis values must be unique");
      if (direction != 0 && direction != current_direction) {
        throw std::invalid_argument("sample axis values must be monotonic");
      }
      direction = current_direction;
    }
    x_values.push_back(x);
    for (const auto& [field, keys] :
         {std::pair{"voltages", &voltage_keys}, std::pair{"currents", &current_keys}}) {
      require_member(sample, field, where);
      const Json& values = sample.at(field);
      if (!values.is_object()) throw std::invalid_argument(where + "." + field + " must be an object");
      for (auto it = values.begin(); it != values.end(); ++it) {
        if (it.key().empty() || it.key().size() > 128) {
          throw std::invalid_argument(where + "." + field + " has an invalid vector name");
        }
        validate_value(it.value(), analysis == "ac", where + "." + field + "." + it.key());
        keys->insert(it.key());
      }
    }
  }
  if (voltage_keys.empty() && current_keys.empty()) {
    throw std::invalid_argument("result.samples contain no voltage or current vectors");
  }
  if (raw_samples.size() > kMaxChannelSamples / (voltage_keys.size() + current_keys.size())) {
    throw std::invalid_argument("result exceeds 250000 sample-channel values");
  }

  std::vector<Channel> channels;
  channels.reserve(voltage_keys.size() + current_keys.size());
  const auto add_channels = [&](const std::set<std::string>& keys, const std::string& kind,
                                const std::string& prefix, const std::string& unit) {
    for (const std::string& key : keys) {
      Channel channel{.name = std::string(prefix).append("(").append(key).append(")"),
                      .kind = kind,
                      .unit = unit,
                      .key = key,
                      .values = {}};
      channel.values.reserve(raw_samples.size());
      for (const Json& sample : raw_samples) {
        const Json& values = sample.at(kind == "voltage" ? "voltages" : "currents");
        if (values.contains(key)) channel.values.push_back(values.at(key));
        else channel.values.emplace_back(nullptr);
      }
      channels.push_back(std::move(channel));
    }
  };
  add_channels(voltage_keys, "voltage", "v", "V");
  add_channels(current_keys, "current", "i", "A");

  Json channel_data = Json::array();
  Json units = Json::object();
  std::ostringstream csv;
  csv.imbue(std::locale::classic());
  csv << csv_field(std::string(axis_key) +
                   (axis_unit(analysis, result).empty()
                      ? ""
                      : std::string(" (").append(axis_unit(analysis, result)).append(")")));
  for (const Channel& channel : channels) {
    units[channel.name] = channel.unit;
    if (analysis == "ac") {
      for (const char *suffix : {"real", "imag", "magnitude", "db", "phase_deg"}) {
        csv << ',' << csv_field(channel.name + "." + suffix);
      }
    } else {
      csv << ',' << csv_field(channel.name + " (" + channel.unit + ")");
    }
    channel_data.push_back(Json{{"name", channel.name},
                                {"kind", channel.kind},
                                {"unit", channel.unit},
                                {"values", channel.values}});
  }
  csv << "\r\n";
  for (std::size_t index = 0; index < raw_samples.size(); ++index) {
    csv << number_text(x_values[index]);
    for (const Channel& channel : channels) {
      const Json& value = channel.values[index];
      if (value.is_null()) {
        if (analysis == "ac") csv << ",,,,,";
        else csv << ',';
      } else if (analysis == "ac") {
        for (const char *field : {"real", "imag", "magnitude", "db", "phase"}) {
          csv << ',' << number_text(value.at(field).get<double>());
        }
      } else {
        csv << ',' << number_text(value.get<double>());
      }
    }
    csv << "\r\n";
  }

  Json plot{{"analysis", analysis}, {"samples", raw_samples}};
  if (args.contains("title")) plot["title"] = args.at("title");
  else if (result.contains("title")) plot["title"] = result.at("title");
  if (args.contains("signals")) plot["signals"] = args.at("signals");
  else if (result.contains("signals")) plot["signals"] = result.at("signals");

  Json output{
    {"analysis", analysis},
    {"axis", Json{{"key", axis_key}, {"label", axis_label}, {"unit", axis_unit(analysis, result)}}},
    {"samples", raw_samples},
    {"plot", std::move(plot)},
    {"channels", std::move(channel_data)},
    {"units", std::move(units)},
    {"csv", csv.str()}};
  if (args.contains("cursor")) {
    const double cursor = finite_number(args.at("cursor"), "cursor");
    const auto [minimum, maximum] = std::ranges::minmax_element(x_values);
    if (cursor < *minimum || cursor > *maximum) {
      throw std::invalid_argument("cursor must be within the sample axis range");
    }
    Json readings = Json::object();
    if (channels.size() > 0) {
      for (const Channel& channel : channels) {
        const Json value = interpolate(x_values, channel.values, cursor, analysis == "ac", direction);
        readings[channel.name] = Json{{"value", value}, {"unit", channel.unit}};
      }
    }
    output["cursor"] =
      Json{{"x", cursor}, {"unit", axis_unit(analysis, result)}, {"readings", std::move(readings)}};
  }
  return output;
}

}  // namespace scadagent::eda
