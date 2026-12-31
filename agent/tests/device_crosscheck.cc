#include "agent.h"
#include "../device/device.h"
#include "../spice/spice.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <iterator>
#include <iostream>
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
            ("openscad-device-crosscheck-" + label + "-" + std::to_string(stamp));
    if (!std::filesystem::create_directory(path_))
      throw std::runtime_error("cannot create device comparison directory");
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

Json named_value(const Json& values, std::string name)
{
  if (!values.is_object()) throw std::runtime_error("expected named voltage object");
  const auto lowercase = [](std::string value) {
    std::ranges::transform(value, value.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return value;
  };
  name = lowercase(std::move(name));
  for (auto it = values.begin(); it != values.end(); ++it)
    if (lowercase(it.key()) == name) return it.value();
  throw std::runtime_error("missing voltage " + name);
}

double voltage(const Json& sample, const std::string& name)
{
  const Json value = named_value(sample.at("voltages"), name);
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
  if (right == samples.end()) throw std::runtime_error("ngspice transient ended before device sample");
  const double right_time = right->at("time").get<double>();
  const double right_value = voltage(*right, node);
  if (right_time == time || right == samples.begin()) return right_value;
  const auto left = std::prev(right);
  const double left_time = left->at("time").get<double>();
  const double left_value = voltage(*left, node);
  if (!(right_time > left_time)) throw std::runtime_error("ngspice transient times are not increasing");
  return left_value + (time - left_time) / (right_time - left_time) * (right_value - left_value);
}

Json circuit_for(const bool mos)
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
                          {"model", "AOS_AO3400A"},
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
    components.push_back({{"name", "Q1"},
                          {"type", "Q"},
                          {"model", "ON_2N3904"},
                          {"c", "collector"},
                          {"b", "base"},
                          {"e", "0"}});
  }
  return Json{{"components", std::move(components)}, {"step", 5e-7}, {"steps", 80}, {"uic", true}};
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

void crosscheck_model(const std::filesystem::path& executable, const bool mos,
                      const bool reverse = false)
{
  const std::string label = reverse ? (mos ? "ao3401a" : "2n3906") : (mos ? "ao3400a" : "2n3904");
  const std::string node = mos ? "drain" : "collector";
  auto circuit = circuit_for(mos);
  const std::string expected_model =
    reverse ? (mos ? "AOS_AO3401A" : "ON_2N3906") : (mos ? "AOS_AO3400A" : "ON_2N3904");
  if (reverse) {
    auto& parts = circuit.at("components");
    parts[0]["value"] = -5.0;
    parts[3]["waveform"]["high"] = mos ? -3.3 : -0.85;
    parts.back()["model"] = expected_model;
  }
  const double sign = reverse ? -1.0 : 1.0;
  const Json reference = run_ngspice(circuit, executable, label);
  Json request = circuit;
  request["action"] = "simulate";
  const Json simulated = scadagent::eda::device(request);
  if (reference.at("analysis") != "tran" || simulated.at("analysis") != "tran" ||
      !reference.contains("samples") || !simulated.contains("samples") ||
      simulated.at("samples").size() != 80 || reference.at("samples").empty())
    throw std::runtime_error(label + " transient result shape mismatch");
  if (!simulated.contains("models") || !simulated.at("models").is_array() ||
      simulated.at("models").empty() || !simulated.contains("assumptions") ||
      !simulated.at("assumptions").is_array())
    throw std::runtime_error(label + " device model metadata is missing");
  const bool model_reported = std::ranges::any_of(simulated.at("models"), [&](const Json& model) {
    return model.is_object() && model.contains("id") && model.at("id") == expected_model;
  });
  if (!model_reported) throw std::runtime_error(label + " device metadata omitted " + expected_model);

  double peakError = 0;
  double on_voltage = 0;
  double off_voltage = 0;
  double final_voltage = 0;
  const Json& samples = simulated.at("samples");
  for (std::size_t index = 0; index < samples.size(); ++index) {
    const double time = 5e-7 * static_cast<double>(index + 1);
    const Json& sample = samples[index];
    near(sample.at("time").get<double>(), time, 1e-12, 1e-10, label + " device output grid");
    const double device_voltage = sign * voltage(sample, node);
    const double ng_voltage = sign * interpolate_voltage(reference.at("samples"), time, node);
    peakError = std::max(peakError, std::abs(device_voltage - ng_voltage));
    if (device_voltage < -0.1 || device_voltage > 5.2 || ng_voltage < -0.1 || ng_voltage > 5.2)
      throw std::runtime_error(label + " output escaped the 0..5.2 V envelope");
    // Catalog expansion is a bounded device approximation; switching-edge parasitics vary by model.
    near(device_voltage, ng_voltage, 0.25, 0.08,
         label + " catalog/device voltage crosscheck at t=" + std::to_string(time));
    if (std::abs(time - 10e-6) < 1e-12) on_voltage = device_voltage;
    if (std::abs(time - 35e-6) < 1e-12) off_voltage = device_voltage;
    if (index + 1 == samples.size()) final_voltage = device_voltage;
  }
  std::cout << label << " peak voltage difference (V) " << peakError << '\n';
  if (!(on_voltage < 4.5 && off_voltage > 4.5 && final_voltage > 4.5))
    throw std::runtime_error(label + " catalog device failed the switching and recovery bounds");
}

}  // namespace

int main(int argc, char *const *argv)
{
  if (argc != 2) throw std::runtime_error("device crosscheck requires an absolute ngspice path");
  const std::filesystem::path executable(argv[1]);
  if (!executable.is_absolute()) throw std::runtime_error("ngspice path must be absolute");
  crosscheck_model(executable, false);
  crosscheck_model(executable, true);
  crosscheck_model(executable, true, true);
  crosscheck_model(executable, false, true);
  return 0;
}
