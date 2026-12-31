#include "agent.h"
#include "../eda/mna.h"
#include "../spice/spice.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <numbers>
#include <stdexcept>
#include <string>
#include <system_error>

namespace {
using scadagent::Json;

struct TempDirectory {
  std::filesystem::path path;
  explicit TempDirectory(const std::string& label)
  {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path = std::filesystem::temp_directory_path() /
           ("openscad-crosscheck-" + label + "-" + std::to_string(stamp));
    if (!std::filesystem::create_directory(path))
      throw std::runtime_error("cannot create crosscheck directory");
  }
  ~TempDirectory()
  {
    std::error_code error;
    std::filesystem::remove_all(path, error);
  }
};

void near(double actual, double expected, double absolute, double relative, const std::string& label)
{
  if (!std::isfinite(actual) || !std::isfinite(expected) ||
      std::abs(actual - expected) > absolute + relative * std::abs(expected))
    throw std::runtime_error(label + " mismatch: actual=" + std::to_string(actual) +
                             " expected=" + std::to_string(expected));
}

Json by_name(const Json& values, std::string name)
{
  if (!values.is_object()) throw std::runtime_error("expected a named result object");
  for (auto iterator = values.begin(); iterator != values.end(); ++iterator) {
    std::string key = iterator.key();
    std::ranges::transform(key, key.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    std::ranges::transform(name, name.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    if (key == name) return iterator.value();
  }
  throw std::runtime_error("missing result entry " + name);
}

double scalar(const Json& values, const std::string& name)
{
  const Json value = by_name(values, name);
  if (!value.is_number()) throw std::runtime_error("expected real result for " + name);
  return value.get<double>();
}

double interpolate_voltage(const Json& samples, double time, const std::string& node)
{
  const auto right = std::ranges::lower_bound(samples, time, [](const Json& sample, double query) {
    return sample.at("time").get<double>() < query;
  });
  if (right == samples.end()) throw std::runtime_error("ngspice transient ended before MNA sample time");
  const double right_time = right->at("time").get<double>();
  const double right_value = scalar(right->at("voltages"), node);
  if (right_time == time || right == samples.begin()) return right_value;
  const auto left = std::prev(right);
  const double left_time = left->at("time").get<double>();
  const double left_value = scalar(left->at("voltages"), node);
  const double fraction = (time - left_time) / (right_time - left_time);
  return left_value + fraction * (right_value - left_value);
}

Json base_rc(double voltage, double capacitance = 0.001)
{
  return Json{
    {"components",
     Json::array({{{"name", "V1"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", voltage}},
                  {{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 1000.0}},
                  {{"name", "R2"}, {"type", "R"}, {"a", "OUT"}, {"b", "0"}, {"value", 1000.0}},
                  {{"name", "C1"}, {"type", "C"}, {"a", "OUT"}, {"b", "0"}, {"value", capacitance}}})}};
}

Json run_ngspice(const Json& circuit, const std::filesystem::path& executable, const std::string& label)
{
  TempDirectory const work(label);
  const Json result = scadagent::spice(circuit, executable, work.path);
  if (result.contains("diagnostics"))
    throw std::runtime_error(label + " ngspice diagnostic: " + result["diagnostics"].get<std::string>());
  return result;
}

void crosscheck_op(const std::filesystem::path& executable)
{
  const Json circuit = base_rc(5.0);
  const Json reference = run_ngspice(circuit, executable, "op");
  const Json independent = scadagent::eda::mna(circuit);
  const Json& mna_point = independent.at("samples").at(0);
  const double ng_mid = scalar(reference.at("voltages"), "out");
  const double mna_mid = scalar(mna_point.at("voltages"), "out");
  near(ng_mid, 2.5, 1e-10, 0, "ngspice OP divider residual");
  near(mna_mid, 2.5, 1e-10, 0, "MNA OP divider residual");
  near(ng_mid, mna_mid, 1e-10, 0, "OP voltage crosscheck");
  near(scalar(reference.at("currents"), "v1"), -0.0025, 1e-10, 0, "ngspice OP source-current residual");
  near(scalar(mna_point.at("currents"), "v1"), -0.0025, 1e-10, 0, "MNA OP source-current residual");
}

void crosscheck_dc(const std::filesystem::path& executable)
{
  Json circuit = base_rc(0.0);
  circuit["sweep"] = {{"type", "dc"}, {"source", "V1"}, {"start", 0.0}, {"stop", 5.0}, {"step", 1.0}};
  const Json reference = run_ngspice(circuit, executable, "dc");
  const Json independent = scadagent::eda::mna(circuit);
  const Json& ng_samples = reference.at("samples");
  const Json& mna_samples = independent.at("samples");
  if (ng_samples.size() != 6 || mna_samples.size() != ng_samples.size())
    throw std::runtime_error("DC sweep sample count mismatch");
  for (std::size_t index = 0; index < ng_samples.size(); ++index) {
    const auto sweep = static_cast<double>(index);
    const double ng_out = scalar(ng_samples[index].at("voltages"), "out");
    const double mna_out = scalar(mna_samples[index].at("voltages"), "out");
    near(scalar(ng_samples[index], "sweep"), sweep, 1e-12, 0, "ngspice DC sweep grid");
    near(scalar(mna_samples[index], "sweep"), sweep, 1e-12, 0, "MNA DC sweep grid");
    near(ng_out, sweep / 2.0, 1e-10, 0, "ngspice DC divider residual");
    near(mna_out, sweep / 2.0, 1e-10, 0, "MNA DC divider residual");
    near(ng_out, mna_out, 1e-10, 0, "DC sweep voltage crosscheck");
    near(scalar(ng_samples[index].at("currents"), "v1"), -sweep / 2000.0, 1e-10, 0,
         "ngspice DC source-current residual");
    near(scalar(mna_samples[index].at("currents"), "v1"), -sweep / 2000.0, 1e-10, 0,
         "MNA DC source-current residual");
  }
}

void crosscheck_ac(const std::filesystem::path& executable)
{
  Json circuit{
    {"components",
     Json::array({{{"name", "V1"},
                   {"type", "V"},
                   {"a", "IN"},
                   {"b", "0"},
                   {"value", 0.0},
                   {"ac", 1.0},
                   {"phase", 30.0}},
                  {{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 1000.0}},
                  {{"name", "C1"}, {"type", "C"}, {"a", "OUT"}, {"b", "0"}, {"value", 1e-6}}})},
    {"sweep", {{"type", "ac"}, {"scale", "lin"}, {"points", 5}, {"start", 100.0}, {"stop", 10000.0}}}};
  const Json reference = run_ngspice(circuit, executable, "ac");
  const Json independent = scadagent::eda::mna(circuit);
  const Json& ng_samples = reference.at("samples");
  const Json& mna_samples = independent.at("samples");
  if (ng_samples.size() != 5 || mna_samples.size() != ng_samples.size())
    throw std::runtime_error("AC sweep sample count mismatch");
  constexpr double pi = std::numbers::pi;
  for (std::size_t index = 0; index < ng_samples.size(); ++index) {
    const double frequency = 100.0 + 2475.0 * static_cast<double>(index);
    const double x = 2.0 * pi * frequency * 1000.0 * 1e-6;
    const double magnitude = 1.0 / std::hypot(1.0, x);
    const double phase = 30.0 - std::atan(x) * 180.0 / pi;
    const Json ng_voltage = by_name(ng_samples[index].at("voltages"), "out");
    const Json mna_voltage = by_name(mna_samples[index].at("voltages"), "out");
    near(scalar(ng_samples[index], "frequency"), frequency, 1e-8, 1e-12, "ngspice AC frequency grid");
    near(scalar(mna_samples[index], "frequency"), frequency, 1e-8, 1e-12, "MNA AC frequency grid");
    near(ng_voltage.at("magnitude").get<double>(), magnitude, 1e-8, 1e-8,
         "ngspice AC RC magnitude residual");
    near(mna_voltage.at("magnitude").get<double>(), magnitude, 1e-8, 1e-8,
         "MNA AC RC magnitude residual");
    near(ng_voltage.at("phase").get<double>(), phase, 1e-6, 1e-8, "ngspice AC phase residual");
    near(mna_voltage.at("phase").get<double>(), phase, 1e-6, 1e-8, "MNA AC phase residual");
    near(ng_voltage.at("magnitude").get<double>(), mna_voltage.at("magnitude").get<double>(), 1e-8, 1e-8,
         "AC magnitude crosscheck");
    const double source_current = x / (1000.0 * std::hypot(1.0, x));
    const Json ng_current = by_name(ng_samples[index].at("currents"), "v1");
    const Json mna_current = by_name(mna_samples[index].at("currents"), "v1");
    near(ng_current.at("magnitude").get<double>(), source_current, 1e-8, 1e-8,
         "ngspice AC source-current residual");
    near(mna_current.at("magnitude").get<double>(), source_current, 1e-8, 1e-8,
         "MNA AC source-current residual");
  }
}

void crosscheck_transient(const std::filesystem::path& executable)
{
  Json circuit{
    {"components",
     Json::array({{{"name", "V1"},
                   {"type", "V"},
                   {"a", "IN"},
                   {"b", "0"},
                   {"value", 0.0},
                   {"waveform",
                    {{"type", "pulse"},
                     {"low", 0.0},
                     {"high", 5.0},
                     {"delay", 0.0},
                     {"rise", 1e-9},
                     {"fall", 1e-9},
                     {"width", 0.002},
                     {"period", 0.005}}}},
                  {{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 1000.0}},
                  {{"name", "C1"}, {"type", "C"}, {"a", "OUT"}, {"b", "0"}, {"value", 1e-6}}})},
    {"step", 1e-5},
    {"steps", 100},
    {"uic", true}};
  const Json reference = run_ngspice(circuit, executable, "tran");
  const Json independent = scadagent::eda::mna(circuit);
  const Json& ng_samples = reference.at("samples");
  const Json& mna_samples = independent.at("samples");
  if (mna_samples.size() != 100 || ng_samples.empty())
    throw std::runtime_error("transient sample count mismatch");
  constexpr double tau = 1000.0 * 1e-6;
  // Backward-Euler MNA and adaptive ngspice differ slightly at the fixed 10 us grid.
  for (std::size_t index = 0; index < mna_samples.size(); ++index) {
    const double time = mna_samples[index].at("time").get<double>();
    near(time, 1e-5 * static_cast<double>(index + 1), 1e-12, 1e-12, "MNA transient sample grid");
    const double expected = 5.0 * (1.0 - std::exp(-time / tau));
    // The 1 ns rise changes the ideal step result by less than 5 uV for this tau.
    const double ng_out = interpolate_voltage(ng_samples, time, "out");
    const double mna_out = scalar(mna_samples[index].at("voltages"), "out");
    near(ng_out, expected, 0.025, 0.01,
         "ngspice transient RC analytic residual at t=" + std::to_string(time));
    near(mna_out, expected, 0.025, 0.01,
         "MNA transient RC analytic residual at t=" + std::to_string(time));
    near(ng_out, mna_out, 0.035, 0.01, "transient voltage crosscheck");
  }
}

}  // namespace

int main(int argc, char *const *argv)
{
  if (argc != 2) throw std::runtime_error("crosscheck requires an absolute ngspice path");
  const std::filesystem::path executable(argv[1]);
  if (!executable.is_absolute()) throw std::runtime_error("ngspice path must be absolute");
  crosscheck_op(executable);
  crosscheck_dc(executable);
  crosscheck_ac(executable);
  crosscheck_transient(executable);
  return 0;
}
