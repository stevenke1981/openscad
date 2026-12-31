#include "../bsim/bsim.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include "agent.h"
#include <utility>

namespace {

void require(bool condition, const char *message)
{
  if (!condition) throw std::runtime_error(message);
}

void must_throw(auto&& action, const char *message)
{
  try {
    action();
  } catch (const std::exception&) {
    return;
  }
  throw std::runtime_error(message);
}

double scalar(const scadagent::Json& value, const char *key)
{
  const double result = value.at(key).get<double>();
  if (!std::isfinite(result)) throw std::runtime_error("non-finite BSIM sample");
  return result;
}

scadagent::Json request(std::string card, double start, double stop, double step, double vds)
{
  return {{"action", "measure"},
          {"model", {{"card", std::move(card)}}},
          {"measurement", "id_vg"},
          {"vds", vds},
          {"w", 10e-6},
          {"l", 1e-6},
          {"sweep", {{"start", start}, {"stop", stop}, {"step", step}}}};
}

void checkPolarity(const scadagent::Json& result, bool pmos)
{
  require(result.at("analysis") == "dc" && result.at("backend") == "ngspice", "ngspice result contract");
  const auto& samples = result.at("samples");
  require(samples.size() > 5, "sample count");
  const double off = std::abs(scalar(samples.front(), "id"));
  const double on = std::abs(scalar(samples.back(), "id"));
  if (!(on > off && on > 1e-9))
    throw std::runtime_error("BSIM current magnitude must rise from cutoff to conduction");
  for (const auto& sample : samples) {
    if (pmos ? scalar(sample, "id") > 1e-12 : scalar(sample, "id") < -1e-12)
      throw std::runtime_error("BSIM drain current has wrong polarity");
    if (!sample.at("voltages").contains("g") || !sample.at("voltages").contains("d"))
      throw std::runtime_error("BSIM sweep must include gate and drain voltages");
  }
  if (pmos && scalar(samples.back(), "sweep") >= 0)
    throw std::runtime_error("PMOS gate sweep must be negative");
  if (!pmos && scalar(samples.back(), "sweep") <= 0)
    throw std::runtime_error("NMOS gate sweep must be positive");
}

}  // namespace

#undef assert
#define assert(condition)                                                        \
  do {                                                                           \
    if (!(condition)) throw std::runtime_error("assertion failed: " #condition); \
  } while (false)

int main(int argc, char *const *argv)
{
  try {
    if (argc != 2) throw std::runtime_error("bsim test requires an absolute ngspice executable path");
    const std::filesystem::path executable(argv[1]);
    if (!executable.is_absolute()) throw std::runtime_error("ngspice path must be absolute");
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto root =
      std::filesystem::temp_directory_path() / ("openscad-agent-bsim-" + std::to_string(stamp));
    std::filesystem::create_directories(root / "nmos");
    std::filesystem::create_directories(root / "pmos");
    std::filesystem::create_directories(root / "bsim3");

    const auto nmos = scadagent::eda::bsim(
      request(".model NM NMOS LEVEL=54 VERSION=4.8.2", 0, 1.5, 0.1, 1.0), executable, root / "nmos");
    checkPolarity(nmos, false);
    assert(nmos.at("model").at("level") == 54);
    assert(nmos.at("polarity") == "positive_into_drain");
    const auto pmos = scadagent::eda::bsim(
      request(".model PM PMOS LEVEL=14 VERSION=4.3.0", 0, -1.5, -0.1, 1.0), executable, root / "pmos");
    checkPolarity(pmos, true);
    assert(pmos.at("model").at("version") == "4.3.0");
    assert(pmos.at("polarity") == "negative_into_drain");
    const auto bsim3 = scadagent::eda::bsim(
      request(".model N3 NMOS LEVEL=49 VERSION=3.3.0 TOX=3.5n NCH=2.4e17 NSUB=5e16 VTH0=0.15 RDSW=100",
              0, 1.5, 0.1, 1.0),
      executable, root / "bsim3");
    checkPolarity(bsim3, false);

    const auto inspected = scadagent::eda::bsim(
      {{"action", "inspect"},
       {"model", {{"card", ".model TEST NMOS LEVEL=49 VERSION=3.3.0 TOX=10n MYSTERY=2"}}}},
      {}, {});
    assert(inspected.at("model").at("parameters").at("tox") == 10e-9);
    assert(inspected.at("warnings") == scadagent::Json::array({"mystery"}));
    must_throw(
      [&] {
        scadagent::eda::bsim(request(".model TEST NMOS LEVEL=54 VERSION=4.8.2 MYSTERY=1", 0, 1, .1, 1),
                             executable, root / "nmos");
      },
      "measurement must reject unknown model parameters");
    must_throw(
      [&] {
        scadagent::eda::bsim({{"action", "inspect"}, {"model", {{"card", ".include arbitrary.lib"}}}},
                             {}, {});
      },
      "raw directives must be rejected");
    must_throw(
      [&] {
        scadagent::eda::bsim(request(".model BAD NMOS LEVEL=54 VERSION=4.8.2", 0, 1, .3, 1), executable,
                             root / "pmos");
      },
      "sweep that misses stop must be rejected");
    must_throw(
      [&] {
        scadagent::eda::bsim(request(".model BAD NMOS LEVEL=54 VERSION=4.8.2", 0, 1, .1, 1), {},
                             root / "pmos");
      },
      "missing ngspice backend must be rejected");
    std::filesystem::remove_all(root);
    std::cout << "bsim ngspice tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
