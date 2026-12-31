#include <cstddef>
#include "agent.h"
#include "../transient/transient.h"
#include "../spice/spice.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <filesystem>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace {
using scadagent::Json;

class WorkDirectory
{
public:
  explicit WorkDirectory(const std::string& label)
  {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() /
            ("openscad-transient-crosscheck-" + label + "-" + std::to_string(stamp));
    if (!std::filesystem::create_directory(path_))
      throw std::runtime_error("cannot create transient test directory");
  }
  ~WorkDirectory()
  {
    std::error_code error;
    std::filesystem::remove_all(path_, error);
  }
  const std::filesystem::path& path() const { return path_; }

private:
  std::filesystem::path path_;
};

Json named_value(const Json& values, std::string name, const std::string& kind)
{
  if (!values.is_object()) throw std::runtime_error("expected named " + kind + " values");
  const auto lowercase = [](std::string value) {
    std::ranges::transform(value, value.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
  };
  name = lowercase(std::move(name));
  for (auto it = values.begin(); it != values.end(); ++it)
    if (lowercase(it.key()) == name) return it.value();
  throw std::runtime_error("missing " + kind + " " + name);
}

double scalar(const Json& values, const std::string& name)
{
  const Json value = named_value(values, name, "voltage");
  if (!value.is_number()) throw std::runtime_error("expected real voltage " + name);
  return value.get<double>();
}

void near(double actual, double expected, double absolute, double relative, const std::string& label)
{
  if (!std::isfinite(actual) || !std::isfinite(expected) ||
      std::abs(actual - expected) > absolute + relative * std::abs(expected))
    throw std::runtime_error(label + " mismatch: actual=" + std::to_string(actual) +
                             " expected=" + std::to_string(expected));
}

double interpolate_voltage(const Json& samples, double time, const std::string& node)
{
  const auto right = std::ranges::lower_bound(samples, time, [](const Json& sample, double query) {
    return sample.at("time").get<double>() < query;
  });
  if (right == samples.end())
    throw std::runtime_error("ngspice transient ended before requested sample");
  const double right_time = right->at("time").get<double>();
  const double right_value = scalar(right->at("voltages"), node);
  if (right_time == time || right == samples.begin()) return right_value;
  const auto left = std::prev(right);
  const double left_time = left->at("time").get<double>();
  const double left_value = scalar(left->at("voltages"), node);
  if (!(right_time > left_time)) throw std::runtime_error("ngspice transient times are not increasing");
  const double fraction = (time - left_time) / (right_time - left_time);
  return left_value + fraction * (right_value - left_value);
}

Json run_ngspice(const Json& circuit, const std::filesystem::path& executable, const std::string& label)
{
  WorkDirectory const work(label);
  const Json result = scadagent::spice(circuit, executable, work.path());
  if (result.contains("diagnostics"))
    throw std::runtime_error(label +
                             " ngspice diagnostic: " + result.at("diagnostics").get<std::string>());
  return result;
}

Json switch_circuit(const bool mos)
{
  Json components = Json::array({
    {{"name", "VCC"}, {"type", "V"}, {"a", "vcc"}, {"b", "0"}, {"value", 5.0}},
    {{"name", "RC"}, {"type", "R"}, {"a", "vcc"}, {"b", mos ? "drain" : "collector"}, {"value", 1000.0}},
    {{"name", "CLOAD"}, {"type", "C"}, {"a", mos ? "drain" : "collector"}, {"b", "0"}, {"value", 2e-9}},
  });
  if (mos) {
    components.push_back({{"name", "VG"},
                          {"type", "V"},
                          {"a", "gate_src"},
                          {"b", "0"},
                          {"value", 0.0},
                          {"waveform",
                           {{"type", "pulse"},
                            {"low", 0.0},
                            {"high", 3.3},
                            {"delay", 0.0},
                            {"rise", 1e-8},
                            {"fall", 1e-8},
                            {"width", 15e-6},
                            {"period", 50e-6}}}});
    components.push_back(
      {{"name", "RG"}, {"type", "R"}, {"a", "gate_src"}, {"b", "gate"}, {"value", 100.0}});
    components.push_back({{"name", "M1"},
                          {"type", "M"},
                          {"model", "NMOS"},
                          {"d", "drain"},
                          {"g", "gate"},
                          {"s", "0"},
                          {"bulk", "0"}});
  } else {
    components.push_back({{"name", "VB"},
                          {"type", "V"},
                          {"a", "base_src"},
                          {"b", "0"},
                          {"value", 0.0},
                          {"waveform",
                           {{"type", "pulse"},
                            {"low", 0.0},
                            {"high", 0.85},
                            {"delay", 0.0},
                            {"rise", 1e-8},
                            {"fall", 1e-8},
                            {"width", 15e-6},
                            {"period", 50e-6}}}});
    components.push_back(
      {{"name", "RB"}, {"type", "R"}, {"a", "base_src"}, {"b", "base"}, {"value", 10000.0}});
    components.push_back(
      {{"name", "Q1"}, {"type", "Q"}, {"model", "NPN"}, {"c", "collector"}, {"b", "base"}, {"e", "0"}});
  }
  return Json{{"components", std::move(components)}, {"step", 5e-7}, {"steps", 80}, {"uic", true}};
}

void crosscheck_switch(const std::filesystem::path& executable, const bool mos)
{
  const std::string label = mos ? "nmos" : "npn";
  const std::string output_node = mos ? "drain" : "collector";
  const Json circuit = switch_circuit(mos);
  const Json reference = run_ngspice(circuit, executable, label);
  const Json independent = scadagent::eda::transient(circuit);
  const Json& ng_samples = reference.at("samples");
  const Json& solver_samples = independent.at("samples");
  if (reference.at("analysis") != "tran" || independent.at("analysis") != "tran" ||
      solver_samples.size() != 80 || ng_samples.empty())
    throw std::runtime_error(label + " transient sample count/backend mismatch");
  if (independent.at("adaptive").at("accepted").get<std::size_t>() == 0 ||
      independent.at("adaptive").at("rejected").get<std::size_t>() == 0)
    throw std::runtime_error(label + " transient did not exercise adaptive step control");

  double first_output = 0;
  double last_output = 0;
  double on_output = 0;
  double off_output = 0;
  for (std::size_t index = 0; index < solver_samples.size(); ++index) {
    const double time = 5e-7 * static_cast<double>(index + 1);
    const Json& sample = solver_samples[index];
    near(sample.at("time").get<double>(), time, 1e-12, 1e-10, label + " solver time grid");
    const double solver_voltage = scalar(sample.at("voltages"), output_node);
    const double ng_voltage = interpolate_voltage(ng_samples, time, output_node);
    if (solver_voltage < -0.05 || solver_voltage > 5.1 || ng_voltage < -0.05 || ng_voltage > 5.1)
      throw std::runtime_error(label + " output escaped physical voltage bounds");
    // Device transient models and adaptive integration differ slightly near switching edges.
    near(ng_voltage, solver_voltage, 0.12, 0.04,
         label + " ngspice voltage crosscheck at t=" + std::to_string(time));
    if (index == 0) first_output = solver_voltage;
    if (index + 1 == solver_samples.size()) last_output = solver_voltage;
    if (std::abs(time - 10e-6) < 1e-12) on_output = solver_voltage;
    if (std::abs(time - 35e-6) < 1e-12) off_output = solver_voltage;
  }
  if (!(on_output < 4.5 && off_output > 4.5 && last_output > 4.5))
    throw std::runtime_error(label + " output did not switch on and recover after the pulse");
  if (!(first_output < 4.5))
    throw std::runtime_error(label + " did not begin in the conducting interval");
  const Json& residuals = independent.at("residuals");
  if (!residuals.at("maxKcl").is_number() || !residuals.at("maxKvl").is_number() ||
      residuals.at("maxKcl").get<double>() > 2e-5 || residuals.at("maxKvl").get<double>() > 2e-5)
    throw std::runtime_error(label + " transient KCL/KVL residuals exceed 20 uA / 20 uV bounds");
}

}  // namespace

int main(int argc, char *const *argv)
{
  if (argc != 2) throw std::runtime_error("transient crosscheck requires an absolute ngspice path");
  const std::filesystem::path executable(argv[1]);
  if (!executable.is_absolute()) throw std::runtime_error("ngspice path must be absolute");
  crosscheck_switch(executable, false);
  crosscheck_switch(executable, true);
  return 0;
}
