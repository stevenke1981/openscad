#include "agent.h"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

void near(double actual, double expected, const std::string& message)
{
  require(std::abs(actual - expected) <= 1e-9 * std::max(1.0, std::abs(expected)),
          message + ": expected " + std::to_string(expected) + ", got " + std::to_string(actual));
}

template <typename Fn>
void must_throw(Fn&& fn, const std::string& fragment)
{
  try {
    fn();
  } catch (const std::invalid_argument& error) {
    require(std::string(error.what()).find(fragment) != std::string::npos,
            "diagnostic did not contain '" + fragment + "': " + error.what());
    return;
  }
  throw std::runtime_error("expected invalid_argument containing '" + fragment + "'");
}

}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::simulate;
  must_throw([] { simulate(Json{{"components", Json::array()}}); }, "must not be empty");

  const Json dc = simulate(Json{
    {"components",
     Json::array({Json{{"name", "V1"}, {"type", "V"}, {"a", "vin"}, {"b", "0"}, {"value", 10.0}},
                  Json{{"name", "R1"}, {"type", "R"}, {"a", "vin"}, {"b", "out"}, {"value", 1000.0}},
                  Json{{"name", "R2"}, {"type", "R"}, {"a", "out"}, {"b", "0"}, {"value", 1000.0}}})}});
  near(dc["voltages"]["vin"].get<double>(), 10.0, "voltage source node");
  near(dc["voltages"]["out"].get<double>(), 5.0, "resistor divider");
  near(dc["currents"]["R1"].get<double>(), 0.005, "resistor current");
  near(dc["currents"]["V1"].get<double>(), -0.005, "voltage source current sign");

  const Json current_source = simulate(Json{
    {"components",
     Json::array({Json{{"name", "I1"}, {"type", "I"}, {"a", "n"}, {"b", "0"}, {"value", 0.002}},
                  Json{{"name", "R1"}, {"type", "R"}, {"a", "n"}, {"b", "0"}, {"value", 500.0}}})}});
  near(current_source["voltages"]["n"].get<double>(), -1.0, "current source polarity");
  near(current_source["currents"]["I1"].get<double>(), 0.002, "current source current");

  const Json transient = simulate(Json{
    {"step", 0.001},
    {"steps", 2},
    {"components",
     Json::array({Json{{"name", "V1"}, {"type", "V"}, {"a", "vin"}, {"b", "0"}, {"value", 1.0}},
                  Json{{"name", "R1"}, {"type", "R"}, {"a", "vin"}, {"b", "out"}, {"value", 1000.0}},
                  Json{{"name", "C1"}, {"type", "C"}, {"a", "out"}, {"b", "0"}, {"value", 1e-6}}})}});
  near(transient["samples"][0]["voltages"]["out"].get<double>(), 0.5, "first backward Euler sample");
  near(transient["samples"][1]["voltages"]["out"].get<double>(), 0.75, "second backward Euler sample");
  near(transient["currents"]["C1"].get<double>(), 0.00025, "final capacitor current");

  must_throw(
    [] {
      simulate(Json{
        {"components",
         Json::array(
           {Json{{"name", "R1"}, {"type", "R"}, {"a", "floating"}, {"b", "other"}, {"value", 1.0}}})}});
    },
    "singular circuit");
  must_throw([] { simulate(Json{{"step", 0.0}, {"steps", 1}, {"components", Json::array()}}); },
             "step must be greater");
  must_throw(
    [] {
      simulate(Json{
        {"components",
         Json::array({Json{{"name", "R1"}, {"type", "R"}, {"a", "n"}, {"b", "0"}, {"value", 0.0}}})}});
    },
    "greater than zero");

  std::cout << "simulate tests passed\n";
  return 0;
}
