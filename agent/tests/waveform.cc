#include "../waveform/waveform.h"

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

scadagent::Json ac_point(double magnitude, double db, double phase)
{
  return scadagent::Json{{"magnitude", magnitude}, {"db", db}, {"phase", phase}};
}

void test_transient_viewer()
{
  const scadagent::Json input{
    {"analysis", "tran"},
    {"title", "RC step response"},
    {"samples",
     scadagent::Json::array({
       scadagent::Json{{"time", 0.0}, {"voltages", {{"out", 0.0}}}, {"currents", {{"v1", 0.001}}}},
       scadagent::Json{{"time", 0.001}, {"voltages", {{"out", 0.63}}}, {"currents", {{"v1", 0.00037}}}},
       scadagent::Json{{"time", 0.002}, {"voltages", {{"out", 0.86}}}, {"currents", {{"v1", 0.00014}}}},
     })},
    {"signals", scadagent::Json::array({"v(out)", "i(v1)"})},
  };
  const auto result = scadagent::waveform(input);
  require(result.at("html").is_string(), "transient viewer must return complete HTML");
  const std::string html = result.at("html").get<std::string>();
  require(html.find("RC step response") != std::string::npos, "title should be embedded safely");
  require(html.find("wheel") != std::string::npos, "viewer should support wheel zoom");
  require(html.find("Reset view") != std::string::npos, "viewer should expose reset control");
  require(html.find("https://") == std::string::npos, "viewer must not depend on remote resources");
  require(result.at("summary").at("selected").size() == 2, "requested signals should be selected");
}

void test_ac_and_dc()
{
  const scadagent::Json ac{
    {"analysis", "ac"},
    {"samples",
     scadagent::Json::array({
       scadagent::Json{{"frequency", 10.0}, {"voltages", {{"out", ac_point(1.0, 0.0, -5.0)}}}},
       scadagent::Json{{"frequency", 1000.0}, {"voltages", {{"out", ac_point(0.5, -6.0206, -90.0)}}}},
     })},
  };
  const auto ac_result = scadagent::waveform(ac);
  const std::string ac_html = ac_result.at("html").get<std::string>();
  require(ac_html.find("AC · Bode") != std::string::npos, "AC view should identify Bode mode");
  require(ac_html.find("Logarithmic frequency axis") != std::string::npos,
          "AC view should label its logarithmic frequency axis");
  require(ac_html.find("Phase · °") != std::string::npos, "AC view should include phase panel");

  const scadagent::Json dc{
    {"analysis", "dc"},
    {"samples", scadagent::Json::array({
                  scadagent::Json{{"sweep", 2.0}, {"voltages", {{"out", 2.0}}}},
                  scadagent::Json{{"sweep", 0.0}, {"voltages", {{"out", 0.0}}}},
                })},
  };
  const auto dc_result = scadagent::waveform(dc);
  require(dc_result.at("summary").at("x_min").get<double>() == 0.0,
          "descending DC samples should be normalized to an ascending plot axis");
  require(dc_result.at("summary").at("x_max").get<double>() == 2.0,
          "descending DC samples should retain the final sweep bound");
}

void test_validation_and_escaping()
{
  scadagent::Json hostile{
    {"analysis", "tran"},
    {"title", "</script><script>window.pwned=true</script>"},
    {"samples", scadagent::Json::array({
                  scadagent::Json{{"time", 0.0}, {"voltages", {{"out", 1.0}}}},
                  scadagent::Json{{"time", 1.0}, {"voltages", {{"out", 0.0}}}},
                })},
  };
  const std::string html = scadagent::waveform(hostile).at("html").get<std::string>();
  require(html.find("</script><script>window.pwned=true") == std::string::npos,
          "hostile data must not break out of the inline script");
  require(html.find("\\u003c/script\\u003e") != std::string::npos,
          "hostile title should be script-safe escaped");

  hostile["samples"][1]["time"] = 0.0;
  bool rejected_duplicate_axis = false;
  try {
    (void)scadagent::waveform(hostile);
  } catch (const std::invalid_argument&) {
    rejected_duplicate_axis = true;
  }
  require(rejected_duplicate_axis, "duplicate axis samples should be rejected");
}

}  // namespace

int main()
{
  try {
    test_transient_viewer();
    test_ac_and_dc();
    test_validation_and_escaping();
    std::cout << "waveform tests passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << "waveform test failed: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
