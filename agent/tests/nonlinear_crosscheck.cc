#include "agent.h"
#include "../nonlinear/nonlinear.h"
#include "../spice/spice.h"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <iomanip>
#include <sstream>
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
            ("openscad-nonlinear-crosscheck-" + label + "-" + std::to_string(stamp));
    if (!std::filesystem::create_directory(path_))
      throw std::runtime_error("cannot create nonlinear test directory");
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

void near(double actual, double expected, double absolute, double relative, const std::string& label)
{
  if (!std::isfinite(actual) || !std::isfinite(expected) ||
      std::abs(actual - expected) > absolute + relative * std::abs(expected)) {
    std::ostringstream message;
    message << std::setprecision(17) << label << " mismatch: actual=" << actual
            << " expected=" << expected;
    throw std::runtime_error(message.str());
  }
}

Json circuit(double source_voltage)
{
  return Json{
    {"components",
     Json::array({{{"name", "V1"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", source_voltage}},
                  {{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 1000.0}},
                  {{"name", "D1"}, {"type", "D"}, {"a", "OUT"}, {"b", "0"}, {"model", "DIODE"}}})}};
}

Json ngspice(const Json& input, const std::filesystem::path& executable, const std::string& label)
{
  WorkDirectory const work(label);
  const Json result = scadagent::spice(input, executable, work.path());
  if (result.contains("diagnostics"))
    throw std::runtime_error(label +
                             " ngspice diagnostic: " + result.at("diagnostics").get<std::string>());
  return result;
}

Json named_value(const Json& values, std::string name, const std::string& kind)
{
  if (!values.is_object()) throw std::runtime_error("expected named " + kind + " object");
  const auto lowercase = [](std::string text) {
    std::ranges::transform(text, text.begin(),
                           [](unsigned char ch) { return static_cast<char>(std::tolower(ch)); });
    return text;
  };
  name = lowercase(std::move(name));
  for (auto it = values.begin(); it != values.end(); ++it)
    if (lowercase(it.key()) == name) return it.value();
  throw std::runtime_error("missing " + kind + " " + name);
}

double current(const Json& sample, const std::string& name)
{
  const Json value = named_value(sample.at("currents"), name, "current");
  if (!value.is_number()) throw std::runtime_error("expected real current " + name);
  return value.get<double>();
}

double voltage(const Json& sample, const std::string& name)
{
  const Json value = named_value(sample.at("voltages"), name, "voltage");
  if (!value.is_number()) throw std::runtime_error("expected real voltage " + name);
  return value.get<double>();
}

double shockley(double voltage_value)
{
  constexpr double saturation_current = 1e-14;
  constexpr double emission = 1.0;
  constexpr double boltzmann_ev = 8.617333262145e-5;
  constexpr double temperature_kelvin = 300.15;
  const double thermal_voltage = boltzmann_ev * temperature_kelvin;
  return saturation_current * std::expm1(voltage_value / (emission * thermal_voltage));
}

void check_point(const Json& ng, const Json& mna, double source_voltage, const std::string& label)
{
  constexpr double resistance = 1000.0;
  const double ng_node = voltage(ng, "out");
  const double mna_node = voltage(mna, "OUT");
  const double mna_diode = current(mna, "D1");
  const double mna_resistor = (source_voltage - mna_node) / resistance;

  // ngspice's default .dc warm-start convergence can differ from a converged .op
  // point by a few tenths of a millivolt; the MNA residual checks below stay tight.
  near(ng_node, mna_node, 5e-4, 3e-5, label + " diode voltage crosscheck");
  near(mna_resistor, mna_diode, 3e-8, 3e-5, label + " MNA KCL residual");
  near(mna_diode, shockley(mna_node), 3e-8, 3e-5, label + " MNA analytic Shockley residual");
}

}  // namespace

int main(int argc, char *const *argv)
{
  if (argc != 2) throw std::runtime_error("nonlinear crosscheck requires an absolute ngspice path");
  const std::filesystem::path executable(argv[1]);
  if (!executable.is_absolute()) throw std::runtime_error("ngspice path must be absolute");

  const Json operating = circuit(5.0);
  const Json ng_op = ngspice(operating, executable, "op");
  const Json mna_op = scadagent::eda::nonlinear(operating);
  if (mna_op.at("samples").size() != 1) throw std::runtime_error("OP must produce one nonlinear sample");
  check_point(Json{{"voltages", ng_op.at("voltages")}, {"currents", ng_op.at("currents")}},
              mna_op.at("samples").at(0), 5.0, "OP");

  Json sweep = circuit(0.0);
  sweep["sweep"] = {{"type", "dc"}, {"source", "V1"}, {"start", 0.0}, {"stop", 5.0}, {"step", 0.5}};
  const Json ng_sweep = ngspice(sweep, executable, "dc-sweep");
  const Json mna_sweep = scadagent::eda::nonlinear(sweep);
  const auto& ng_samples = ng_sweep.at("samples");
  const auto& mna_samples = mna_sweep.at("samples");
  if (ng_samples.size() != 11 || mna_samples.size() != ng_samples.size())
    throw std::runtime_error("diode DC sweep sample count mismatch");
  for (std::size_t index = 0; index < ng_samples.size(); ++index) {
    const double source_voltage = 0.5 * static_cast<double>(index);
    near(ng_samples[index].at("sweep").get<double>(), source_voltage, 1e-12, 0, "ngspice sweep grid");
    near(mna_samples[index].at("sweep").get<double>(), source_voltage, 1e-12, 0, "MNA sweep grid");
    check_point(ng_samples[index], mna_samples[index], source_voltage,
                "DC sweep point " + std::to_string(index));
  }
  return 0;
}
