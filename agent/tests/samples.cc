#include "../eda/samples.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

void near(double actual, double expected, const std::string& message)
{
  if (std::abs(actual - expected) > 1e-10) throw std::runtime_error(message);
}

scadagent::Json ac_value(double real, double imaginary)
{
  const double magnitude = std::hypot(real, imaginary);
  return scadagent::Json{{"real", real},
                         {"imag", imaginary},
                         {"magnitude", magnitude},
                         {"db", 20.0 * std::log10(std::max(magnitude, 1e-15))},
                         {"phase", std::atan2(imaginary, real) * 180.0 / std::acos(-1.0)}};
}

void test_transient_postprocessing_and_reuse()
{
  const scadagent::Json raw{
    {"analysis", "tran"},
    {"samples",
     scadagent::Json::array({
       scadagent::Json{{"time", 0.0}, {"voltages", {{"out", 0.0}}}, {"currents", {{"v1", 0.001}}}},
       scadagent::Json{{"time", 0.001}, {"voltages", {{"out", 0.5}}}, {"currents", {{"v1", 0.0005}}}},
       scadagent::Json{{"time", 0.002}, {"voltages", {{"out", 1.0}}}, {"currents", {{"v1", 0.0}}}},
     })},
  };
  const auto data = scadagent::eda::samples(scadagent::Json{{"result", raw}, {"cursor", 0.0005}});
  require(data.at("axis").at("key") == "time", "transient axis should use time");
  require(data.at("units").at("v(out)") == "V", "voltage unit should be volts");
  require(data.at("units").at("i(v1)") == "A", "current unit should be amperes");
  near(data.at("cursor").at("readings").at("v(out)").at("value").get<double>(), 0.25,
       "transient cursor should linearly interpolate voltage");
  const std::string csv = data.at("csv").get<std::string>();
  require(csv.starts_with("time (s),"), "CSV should name and unit its time axis");
  require(csv.find("v(out) (V)") != std::string::npos, "CSV should include channel names and units");
  require(data.at("plot").at("analysis") == "tran" && data.at("plot").at("samples").size() == 3,
          "postprocessed plot should retain the shape expected by waveform");
}

void test_ac_and_dc_units()
{
  const scadagent::Json ac{
    {"analysis", "ac"},
    {"samples", scadagent::Json::array({
                  scadagent::Json{{"frequency", 10.0},
                                  {"voltages", {{"out", ac_value(1.0, 0.0)}}},
                                  {"currents", scadagent::Json::object()}},
                  scadagent::Json{{"frequency", 1000.0},
                                  {"voltages", {{"out", ac_value(0.0, -1.0)}}},
                                  {"currents", scadagent::Json::object()}},
                })},
  };
  const auto ac_data = scadagent::eda::samples(scadagent::Json{{"result", ac}, {"cursor", 100.0}});
  const auto reading = ac_data.at("cursor").at("readings").at("v(out)").at("value");
  near(reading.at("real").get<double>(), 0.5, "AC cursor should interpolate real part on log frequency");
  near(reading.at("imag").get<double>(), -0.5,
       "AC cursor should interpolate imaginary part on log frequency");
  require(reading.contains("db") && reading.contains("phase"), "AC cursor should derive dB and phase");
  const std::string ac_csv = ac_data.at("csv").get<std::string>();
  require(ac_csv.find("v(out).phase_deg") != std::string::npos, "AC CSV should expose phase in degrees");

  const scadagent::Json dc{
    {"analysis", "dc"},
    {"sweep", {{"source", "Vbias"}}},
    {"samples",
     scadagent::Json::array({
       scadagent::Json{
         {"sweep", 0.0}, {"voltages", {{"out", 0.0}}}, {"currents", scadagent::Json::object()}},
       scadagent::Json{
         {"sweep", 1.0}, {"voltages", {{"out", 1.0}}}, {"currents", scadagent::Json::object()}},
     })},
  };
  const auto dc_data = scadagent::eda::samples(scadagent::Json{{"result", dc}});
  require(dc_data.at("axis").at("unit") == "V", "voltage source sweep should use volts");
}

void test_errors()
{
  const scadagent::Json bad{
    {"result",
     scadagent::Json{
       {"analysis", "ac"},
       {"samples", scadagent::Json::array({
                     scadagent::Json{{"frequency", 0.0},
                                     {"voltages", {{"out", ac_value(1.0, 0.0)}}},
                                     {"currents", scadagent::Json::object()}},
                   })},
     }},
  };
  bool rejected = false;
  try {
    (void)scadagent::eda::samples(bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, "AC data must reject zero frequency");
}

}  // namespace

int main()
{
  try {
    test_transient_postprocessing_and_reuse();
    test_ac_and_dc_units();
    test_errors();
    std::cout << "sample postprocessing tests passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << "sample postprocessing test failed: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
