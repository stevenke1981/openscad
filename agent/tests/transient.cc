#include "agent.h"
#include <cstddef>
#include <exception>
#include "../transient/transient.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void check(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

void near(double actual, double expected, double tolerance, const std::string& message)
{
  check(std::isfinite(actual) && std::abs(actual - expected) <= tolerance,
        message + ": got " + std::to_string(actual) + ", expected " + std::to_string(expected));
}

scadagent::Json rc_pulse()
{
  return {
    {"components", scadagent::Json::array(
                     {{{"name", "V1"},
                       {"type", "V"},
                       {"a", "vin"},
                       {"b", "0"},
                       {"value", 0.0},
                       {"waveform",
                        {{"type", "pulse"},
                         {"low", 0.0},
                         {"high", 1.0},
                         {"delay", 0.0},
                         {"rise", 0.0001},
                         {"fall", 0.0001},
                         {"width", 0.1},
                         {"period", 0.2}}}},
                      {{"name", "R1"}, {"type", "R"}, {"a", "vin"}, {"b", "out"}, {"value", 1000.0}},
                      {{"name", "C1"}, {"type", "C"}, {"a", "out"}, {"b", "0"}, {"value", 1e-6}}})},
    {"step", 0.0001},
    {"steps", 20},
    {"uic", true}};
}

void rc_adaptive_response()
{
  auto result = scadagent::eda::transient(rc_pulse());
  check(result.at("analysis") == "tran", "analysis token");
  check(result.at("samples").size() == 20, "requested output count");
  check(result.at("samples").at(0).at("time").get<double>() == 0.0001, "first requested output time");
  const double expected = 1.0 - std::exp(-0.001 / 0.001);
  near(result.at("samples").at(9).at("voltages").at("out").get<double>(), expected, 0.025,
       "RC transient response");
  check(result.at("adaptive").at("accepted").get<std::size_t>() > 0, "accepted adaptive steps");
  check(result.at("adaptive").at("trials").get<std::size_t>() ==
          result.at("adaptive").at("accepted").get<std::size_t>() +
            result.at("adaptive").at("rejected").get<std::size_t>(),
        "adaptive accounting");
  check(result.at("residuals").at("maxKcl").get<double>() < 1e-8, "KCL residual");
}

void nonlinear_switch_models()
{
  scadagent::Json circuit = {
    {"components",
     scadagent::Json::array(
       {{{"name", "VCC"}, {"type", "V"}, {"a", "vcc"}, {"b", "0"}, {"value", 5.0}},
        {{"name", "RB"}, {"type", "R"}, {"a", "base"}, {"b", "0"}, {"value", 10000.0}},
        {{"name", "RC"}, {"type", "R"}, {"a", "vcc"}, {"b", "out"}, {"value", 1000.0}},
        {{"name", "Q1"}, {"type", "Q"}, {"c", "out"}, {"b", "base"}, {"e", "0"}, {"model", "NPN"}}})},
    {"step", 1e-6},
    {"steps", 8},
    {"uic", false}};
  auto q = scadagent::eda::transient(circuit);
  near(q.at("samples").back().at("voltages").at("out").get<double>(), 5.0, 1e-6, "off NPN collector");

  circuit["components"].push_back({{"name", "V1"},
                                   {"type", "V"},
                                   {"a", "gate"},
                                   {"b", "0"},
                                   {"value", 0.0},
                                   {"waveform",
                                    {{"type", "pulse"},
                                     {"low", 0.0},
                                     {"high", 3.3},
                                     {"delay", 0.0},
                                     {"rise", 1e-6},
                                     {"fall", 1e-6},
                                     {"width", 1e-3},
                                     {"period", 2e-3}}}});
  circuit["components"].push_back(
    {{"name", "RD"}, {"type", "R"}, {"a", "vcc"}, {"b", "drain"}, {"value", 1000.0}});
  circuit["components"].push_back({{"name", "M1"},
                                   {"type", "M"},
                                   {"d", "drain"},
                                   {"g", "gate"},
                                   {"s", "0"},
                                   {"bulk", "0"},
                                   {"model", "NMOS"}});
  circuit["step"] = 1e-6;
  circuit["steps"] = 8;
  circuit["uic"] = true;
  auto m = scadagent::eda::transient(circuit);
  check(m.at("samples").back().at("voltages").at("drain").get<double>() < 5.0, "NMOS pulls drain down");
}

void rejects_invalid_or_singular_inputs()
{
  bool failed = false;
  try {
    auto bad = rc_pulse();
    bad["step"] = -1;
    (void)scadagent::eda::transient(bad);
  } catch (const std::invalid_argument&) {
    failed = true;
  }
  check(failed, "negative output step must fail");
  failed = false;
  try {
    scadagent::Json const bad = {{"components", scadagent::Json::array({{{"name", "R1"},
                                                                         {"type", "R"},
                                                                         {"a", "floating_a"},
                                                                         {"b", "floating_b"},
                                                                         {"value", 1000.0}}})},
                                 {"step", 1e-3},
                                 {"steps", 2}};
    (void)scadagent::eda::transient(bad);
  } catch (const std::invalid_argument&) {
    failed = true;
  }
  check(failed, "floating resistor circuit must fail singularity check");
}

}  // namespace

int main()
{
  try {
    rc_adaptive_response();
    nonlinear_switch_models();
    rejects_invalid_or_singular_inputs();
    std::cout << "transient tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
