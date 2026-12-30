#include "analysis.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include "agent.h"
#include <utility>

namespace scadagent::advanced {
namespace {

constexpr std::uint64_t max_points = 100000;
constexpr double max_value = 1e12;

std::string upper(std::string_view value)
{
  std::string result(value);
  for (char& ch : result)
    if (ch >= 'a' && ch <= 'z') ch = static_cast<char>(ch - 'a' + 'A');
  return result;
}

std::string lower(std::string_view value)
{
  std::string result(value);
  for (char& ch : result)
    if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
  return result;
}

double finite(const Json& value, const std::string& field, double minimum, double maximum)
{
  if (!value.is_number()) throw std::invalid_argument(field + " must be a finite number");
  const double number = value.get<double>();
  if (!std::isfinite(number) || number < minimum || number > maximum)
    throw std::invalid_argument(field + " is outside its supported range");
  return number;
}

std::uint64_t integer(const Json& value, const std::string& field, std::uint64_t minimum,
                      std::uint64_t maximum)
{
  if (!value.is_number_integer() && !value.is_number_unsigned())
    throw std::invalid_argument(field + " must be an integer");
  std::uint64_t number = 0;
  if (value.is_number_unsigned()) number = value.get<std::uint64_t>();
  else {
    const std::int64_t signed_number = value.get<std::int64_t>();
    if (signed_number > 0) number = static_cast<std::uint64_t>(signed_number);
  }
  if (number < minimum || number > maximum)
    throw std::invalid_argument(field + " is outside its supported range");
  return number;
}

std::string number(double value)
{
  std::array<char, 64> buffer{};
  const auto result =
    std::to_chars(buffer.data(), buffer.data() + buffer.size(), value, std::chars_format::general);
  if (result.ec != std::errc{}) throw std::invalid_argument("cannot format analysis value");
  return {buffer.data(), result.ptr};
}

void check_exact_keys(const Json& object, std::initializer_list<std::string_view> keys,
                      const std::string& label)
{
  if (!object.is_object()) throw std::invalid_argument(label + " must be an object");
  for (const auto& [key, unused] : object.items()) {
    (void)unused;
    bool allowed = false;
    for (const auto key_name : keys)
      if (key == key_name) allowed = true;
    if (!allowed)
      throw std::invalid_argument(
        std::string(label).append(" has unsupported field '").append(key).append("'"));
  }
  for (const auto key : keys) {
    if (!object.contains(std::string(key)))
      throw std::invalid_argument(label + " is missing '" + std::string(key) + "'");
  }
}

Json transient(const Json& circuit)
{
  const bool has_step = circuit.contains("step");
  const bool has_steps = circuit.contains("steps");
  if (has_step != has_steps) throw std::invalid_argument("step and steps must be provided together");
  if (!has_step) {
    if (circuit.contains("uic")) throw std::invalid_argument("uic requires a transient analysis");
    return Json{{"analysis", "op"}, {"line", ".op"}};
  }
  const double step = finite(circuit.at("step"), "step", std::numeric_limits<double>::min(), max_value);
  const std::uint64_t steps = integer(circuit.at("steps"), "steps", 1, max_points);
  const double stop = step * static_cast<double>(steps);
  if (!std::isfinite(stop) || stop <= 0 || stop > max_value)
    throw std::invalid_argument("transient stop time is outside its supported range");
  bool uic = true;
  if (circuit.contains("uic")) {
    if (!circuit["uic"].is_boolean()) throw std::invalid_argument("uic must be a boolean");
    uic = circuit["uic"].get<bool>();
  }
  return Json{{"analysis", "tran"},
              {"line", ".tran " + number(step) + " " + number(stop) + (uic ? " uic" : "")}};
}

}  // namespace

Json analysis(const Json& circuit, const Json& sources)
{
  if (!circuit.is_object()) throw std::invalid_argument("circuit must be an object");
  if (!sources.is_array()) throw std::invalid_argument("validated sources must be an array");
  if (!circuit.contains("sweep")) return transient(circuit);
  if (circuit.contains("step") || circuit.contains("steps") || circuit.contains("uic"))
    throw std::invalid_argument("sweep cannot be combined with transient fields");

  const Json& sweep = circuit.at("sweep");
  if (!sweep.is_object() || !sweep.contains("type") || !sweep["type"].is_string())
    throw std::invalid_argument("sweep must contain a string type");
  const std::string type = lower(sweep["type"].get<std::string>());
  if (type == "ac") {
    check_exact_keys(sweep, {"type", "scale", "points", "start", "stop"}, "AC sweep");
    if (!sweep["scale"].is_string()) throw std::invalid_argument("AC scale must be dec, lin, or oct");
    const std::string scale = lower(sweep["scale"].get<std::string>());
    if (scale != "dec" && scale != "lin" && scale != "oct")
      throw std::invalid_argument("AC scale must be dec, lin, or oct");
    const std::uint64_t points = integer(sweep["points"], "AC points", scale == "lin" ? 2 : 1, 10000);
    const double start =
      finite(sweep["start"], "AC start frequency", std::numeric_limits<double>::min(), max_value);
    const double stop = finite(sweep["stop"], "AC stop frequency", start, max_value);
    if (scale != "lin") {
      if (stop <= start) throw std::invalid_argument("logarithmic AC stop must be greater than start");
      const double base = scale == "dec" ? 10.0 : 2.0;
      const double count =
        std::ceil(std::log(stop / start) / std::log(base) * static_cast<double>(points)) + 1;
      if (!std::isfinite(count) || count > static_cast<double>(max_points))
        throw std::invalid_argument("AC sweep exceeds 100000 points");
    }
    Json metadata{
      {"type", "ac"}, {"scale", scale}, {"points", points}, {"start", start}, {"stop", stop}};
    return Json{
      {"analysis", "ac"},
      {"line", ".ac " + scale + " " + std::to_string(points) + " " + number(start) + " " + number(stop)},
      {"sweep", std::move(metadata)}};
  }
  if (type == "dc") {
    check_exact_keys(sweep, {"type", "source", "start", "stop", "step"}, "DC sweep");
    if (!sweep["source"].is_string())
      throw std::invalid_argument("DC sweep source must be a V or I source ID");
    const std::string source = upper(sweep["source"].get<std::string>());
    std::string reference;
    for (const auto& candidate : sources) {
      if (!candidate.is_object() || !candidate.contains("name") || !candidate.contains("reference") ||
          !candidate.contains("type"))
        throw std::invalid_argument("invalid validated source metadata");
      if (upper(candidate["name"].get<std::string>()) == source ||
          upper(candidate["reference"].get<std::string>()) == source) {
        const std::string source_type = upper(candidate["type"].get<std::string>());
        if (source_type != "V" && source_type != "I")
          throw std::invalid_argument("DC sweep target must be a V or I source");
        if (!reference.empty()) throw std::invalid_argument("DC sweep source ID is ambiguous");
        reference = upper(candidate["reference"].get<std::string>());
      }
    }
    if (reference.empty()) throw std::invalid_argument("DC sweep source was not found");
    const double start = finite(sweep["start"], "DC sweep start", -max_value, max_value);
    const double stop = finite(sweep["stop"], "DC sweep stop", -max_value, max_value);
    const double step = finite(sweep["step"], "DC sweep step", -max_value, max_value);
    if (step == 0 || start == stop || (stop > start && step < 0) || (stop < start && step > 0))
      throw std::invalid_argument("DC sweep step must point from start to stop");
    const double count = (stop - start) / step;
    const double rounded = std::round(count);
    if (!std::isfinite(count) || rounded < 1 || rounded >= static_cast<double>(max_points) ||
        std::abs(count - rounded) > 1e-9 * std::max(1.0, std::abs(count)))
      throw std::invalid_argument("DC sweep must contain 1 to 99999 equal steps ending at stop");
    Json metadata{
      {"type", "dc"}, {"source", reference}, {"start", start}, {"stop", stop}, {"step", step}};
    return Json{
      {"analysis", "dc"},
      {"line", ".dc " + reference + " " + number(start) + " " + number(stop) + " " + number(step)},
      {"sweep", std::move(metadata)}};
  }
  throw std::invalid_argument("sweep type must be ac or dc");
}

}  // namespace scadagent::advanced
