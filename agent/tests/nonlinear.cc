#include "../nonlinear/nonlinear.h"

#include <cassert>
#include <cmath>
#include <exception>
#include <stdexcept>
#include "agent.h"

namespace {

void near(double actual, double expected, double tolerance, const char *message)
{
  if (std::abs(actual - expected) > tolerance) throw std::runtime_error(message);
}

template <typename Fn>
void must_throw(Fn&& fn, const char *message)
{
  try {
    fn();
  } catch (const std::exception&) {
    return;
  }
  throw std::runtime_error(message);
}

scadagent::Json circuit()
{
  return {
    {"components",
     scadagent::Json::array(
       {scadagent::Json{{"name", "V1"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", 5}},
        scadagent::Json{{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 1000}},
        scadagent::Json{{"name", "D1"}, {"type", "D"}, {"a", "OUT"}, {"b", "0"}, {"model", "DIODE"}}})}};
}

}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::nonlinear;

  const Json op = nonlinear(circuit());
  assert(op.at("analysis") == "dc" && op.at("backend") == "nonlinear");
  assert(op.at("samples").size() == 1);
  const double voltage = op.at("samples")[0].at("voltages").at("out").get<double>();
  const double current = op.at("samples")[0].at("currents").at("d1").get<double>();
  near(current, (5.0 - voltage) / 1000.0, 1e-10, "diode KCL agrees with resistor current");
  assert(voltage > 0.6 && voltage < 0.8);
  assert(op.at("residuals").at("maxKcl").get<double>() <= 1e-10);
  assert(op.at("residuals").at("maxKvl").get<double>() <= 1e-8);

  Json ngspice_reference = circuit();
  ngspice_reference["components"][0]["value"] = 1.5;
  const auto reference = nonlinear(ngspice_reference);
  near(reference.at("samples")[0].at("voltages").at("out").get<double>(), 0.6508875561, 2.5e-7,
       "27 C Shockley default matches ngspice diode model");

  Json sweep_input = circuit();
  sweep_input["sweep"] = {{"type", "dc"}, {"source", "v1"}, {"start", 0}, {"stop", 1}, {"step", 0.1}};
  const Json sweep = nonlinear(sweep_input);
  assert(sweep.at("samples").size() == 11 && sweep.at("sweep").at("source") == "v1");
  near(sweep.at("samples").front().at("voltages").at("out").get<double>(), 0, 1e-8,
       "diode sweep starts at zero");
  assert(sweep.at("samples").back().at("voltages").at("out").get<double>() < voltage);

  Json custom = circuit();
  custom["components"][2]["is"] = 2e-14;
  custom["components"][2]["n"] = 1.2;
  custom["components"][2].erase("model");
  const auto customized = nonlinear(custom);
  assert(customized.at("samples")[0].at("currents").at("d1").get<double>() > 0);

  Json no_model = circuit();
  no_model["components"][2]["model"] = "NEX_BAT54";
  must_throw([&] { (void)nonlinear(no_model); }, "unknown vendor curve must not be fabricated");
  Json no_iterations = circuit();
  no_iterations["iterations"] = 1;
  must_throw([&] { (void)nonlinear(no_iterations); }, "nonconvergence must throw without a sample");
  Json bad_damping = circuit();
  bad_damping["damping"] = 0;
  must_throw([&] { (void)nonlinear(bad_damping); }, "invalid damping must fail");
  Json invalid_sweep = circuit();
  invalid_sweep["sweep"] = {{"type", "ac"}, {"scale", "lin"}, {"points", 2}, {"start", 1}, {"stop", 10}};
  must_throw([&] { (void)nonlinear(invalid_sweep); }, "AC is unsupported by nonlinear DC solver");
  Json waveform = circuit();
  waveform["components"][0]["waveform"] = {{"type", "pulse"}};
  must_throw([&] { (void)nonlinear(waveform); }, "transient waveforms must not be ignored");
  must_throw(
    [] {
      (void)nonlinear(Json{
        {"components",
         Json::array(
           {Json{{"name", "D1"}, {"type", "D"}, {"a", "0"}, {"b", "0"}, {"is", 1e-14}, {"n", 1}}})}});
    },
    "same-node diode must fail");
  Json capacitor = circuit();
  capacitor["components"][2] = {
    {"type", "C"}, {"name", "C1"}, {"a", "OUT"}, {"b", "0"}, {"value", 1e-6}};
  const auto open = nonlinear(capacitor).at("samples")[0];
  assert(open.at("currents").at("c1") == 0);
  assert(open.at("voltages").at("out") == 5);
  const auto floating =
    Json::parse(R"({"components":[{"type":"R","name":"R1","a":"a","b":"b","value":1}]})");
  must_throw([&] { (void)nonlinear(floating); }, "zero residual cannot certify a singular system");
  return 0;
}
