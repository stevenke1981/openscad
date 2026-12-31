#include "../maxwell/maxwell.h"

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

scadagent::Json base(const char *mode, double length)
{
  return scadagent::Json{{"mode", mode},
                         {"aMm", 22.86},
                         {"bMm", 10.16},
                         {"lengthMm", length},
                         {"erInf", 1.0},
                         {"deltaEr", 0.0},
                         {"tauPs", 0.0},
                         {"conductivitySm", 0.0},
                         {"frequenciesHz", scadagent::Json::array({12e9, 14e9, 16e9})}};
}

void test_te10_cutoff_and_matched_slab()
{
  const auto args = base("te10", 28.0);
  const auto result = scadagent::eda::maxwell(args);
  const auto& samples = result.at("samples");
  constexpr double c0 = 299792458.0;
  const double expected_cutoff = c0 / (2.0 * 22.86e-3);
  require(std::abs(samples.at(0).at("cutoffHz").get<double>() - expected_cutoff) < 1e-3,
          "TE10 cutoff should equal c/(2a)");
  for (const auto& sample : samples) {
    require(std::abs(sample.at("s11").at("magnitude").get<double>()) < 1e-12,
            "air-filled matched TE10 section should have zero reflection");
    const double expected_phase =
      -2.0 * std::acos(-1.0) * sample.at("frequencyHz").get<double>() / c0 *
      std::sqrt(1.0 - std::pow(expected_cutoff / sample.at("frequencyHz").get<double>(), 2)) * 28e-3;
    const double actual_phase = sample.at("s21").at("phaseDeg").get<double>() * std::acos(-1.0) / 180.0;
    require(std::abs(std::remainder(actual_phase - expected_phase, 2.0 * std::acos(-1.0))) < 1e-10,
            "TE10 matched phase should follow analytic propagation constant");
  }
}

void test_tem_zero_length_identity()
{
  auto args = base("tem", 0.0);
  args["erInf"] = 3.8;
  args["deltaEr"] = 1.2;
  args["tauPs"] = 70.0;
  args["conductivitySm"] = 0.02;
  const auto result = scadagent::eda::maxwell(args);
  for (const auto& sample : result.at("samples")) {
    require(sample.at("s11").at("magnitude").get<double>() < 1e-12,
            "zero length TEM slab must have zero reflection");
    require(std::abs(sample.at("s21").at("magnitude").get<double>() - 1.0) < 1e-12,
            "zero length TEM slab must transmit identically");
  }
}

void test_debye_frequency_dispersion()
{
  auto args = base("tem", 5.0);
  args["erInf"] = 2.2;
  args["deltaEr"] = 4.0;
  args["tauPs"] = 50.0;
  args["conductivitySm"] = 0.01;
  args["frequenciesHz"] = scadagent::Json::array({0.2e9, 2.0e9, 20e9});
  const auto result = scadagent::eda::maxwell(args);
  const auto& samples = result.at("samples");
  require(samples.at(0).at("epsilonComplex").at("real") > samples.at(2).at("epsilonComplex").at("real"),
          "Debye real permittivity should disperse toward erInf at high frequency");
  require(samples.at(0).at("epsilonComplex").at("imag").get<double>() < 0.0,
          "Debye and conductive loss should use passive negative imaginary permittivity");
  require(std::abs(samples.at(0).at("s21").at("magnitude").get<double>() -
                   samples.at(2).at("s21").at("magnitude").get<double>()) > 1e-4,
          "dispersive slab should produce frequency-dependent transmission");
}

void test_errors()
{
  auto args = base("te10", 5.0);
  args["frequenciesHz"] = scadagent::Json::array({1e9});
  bool rejected = false;
  try {
    (void)scadagent::eda::maxwell(args);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, "TE10 frequency below cutoff must fail closed");
  args = base("tem", 5.0);
  args["frequenciesHz"] = scadagent::Json::array({1e9, 1e9});
  rejected = false;
  try {
    (void)scadagent::eda::maxwell(args);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, "frequency sweep must be strictly increasing");
}

}  // namespace

int main()
{
  try {
    test_te10_cutoff_and_matched_slab();
    test_tem_zero_length_identity();
    test_debye_frequency_dispersion();
    test_errors();
    std::cout << "Maxwell full-wave tests passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << "Maxwell full-wave test failed: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
