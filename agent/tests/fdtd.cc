#include "../fdtd/fdtd.h"
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {
void need(bool ok, const std::string& message)
{
  if (!ok) throw std::runtime_error(message);
}
scadagent::Json args_base()
{
  return scadagent::Json{{"nx", 5},
                         {"ny", 15},
                         {"nz", 11},
                         {"dxMm", 1.0},
                         {"dyMm", 1.0},
                         {"dzMm", 1.0},
                         {"steps", 8000},
                         {"cflSafety", 0.95},
                         {"materials", {{"backgroundEr", 1.0}}},
                         {"source",
                          {{"component", "ex"},
                           {"index", {2, 7, 5}},
                           {"frequencyHz", 1e9},
                           {"amplitudeVPerM", 1.0},
                           {"pulseWidthCycles", 2.0}}},
                         {"probe", {{"component", "ex"}, {"index", {2, 7, 5}}}},
                         {"frequenciesHz", scadagent::Json::array()},
                         {"slice", {{"component", "ex"}, {"axis", "z"}, {"index", 5}}}};
}
void test_cavity_mode_against_discrete_yee_dispersion()
{
  auto a = args_base();
  const double dx = 1e-3, dy = 1e-3, dz = 1e-3;
  const double dt = 0.95 / (299792458.0 * std::sqrt(1 / (dx * dx) + 1 / (dy * dy) + 1 / (dz * dz)));
  const double ly = 14 * dy, lz = 10 * dz;
  const double ky = std::acos(-1.0) / ly, kz = std::acos(-1.0) / lz;
  const double omega = 2 / dt *
                       std::asin(299792458.0 * dt *
                                 std::sqrt(std::pow(std::sin(ky * dy / 2) / dy, 2) +
                                           std::pow(std::sin(kz * dz / 2) / dz, 2)));
  const double expected = omega / (2 * std::acos(-1.0));
  a["source"]["frequencyHz"] = expected;
  for (int i = 0; i <= 40; ++i) a["frequenciesHz"].push_back(expected * (0.96 + 0.002 * i));
  const auto r = scadagent::eda::fdtd(a);
  const auto& spectrum = r.at("frequencyResponse");
  std::size_t best = 0;
  for (std::size_t i = 1; i < spectrum.size(); ++i)
    if (spectrum[i].at("magnitude").get<double>() > spectrum[best].at("magnitude").get<double>())
      best = i;
  const double measured = spectrum[best].at("frequencyHz").get<double>();
  need(std::abs(measured - expected) / expected < 0.01,
       "3D cavity resonance should match discrete Yee analytic mode");
  need(r.at("dtS").get<double>() <= r.at("cflLimitS").get<double>(), "CFL time step must be stable");
  need(r.at("fieldSlice").size() == 15 && r.at("fieldSlice").at(0).size() == 5,
       "field slice should be numeric y by x rows");
}
void test_material_box_and_loss()
{
  auto a = args_base();
  a["steps"] = 80;
  a["source"]["frequencyHz"] = 3e9;
  a["materials"]["backgroundEr"] = 2.2;
  a["materials"]["boxes"] =
    scadagent::Json::array({{{"min", {2, 5, 3}}, {"max", {3, 9, 7}}, {"er", 4.0}, {"sigmaSm", 0.02}}});
  a["frequenciesHz"] = scadagent::Json::array({2e9, 3e9, 4e9});
  const auto r = scadagent::eda::fdtd(a);
  need(r.at("summary").at("materialBoxCount") == 1, "material boxes should be applied and reported");
  need(std::isfinite(r.at("energyJ").get<double>()) && r.at("energyJ").get<double>() >= 0,
       "lossy field energy should remain finite");
}
void test_zero_source_and_rejections()
{
  auto a = args_base();
  a["steps"] = 20;
  a["source"]["amplitudeVPerM"] = 0.0;
  a["frequenciesHz"] = scadagent::Json::array({1e9});
  auto r = scadagent::eda::fdtd(a);
  need(r.at("maxAbsFieldVPerM").get<double>() == 0.0,
       "zero amplitude source should produce a zero field");
  a["cflSafety"] = 1.01;
  bool rejected = false;
  try {
    (void)scadagent::eda::fdtd(a);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  need(rejected, "super-CFL time-step request must be rejected");
  a["cflSafety"] = 0.95;
  a["source"]["pulseWidthCycle"] = 1.0;
  rejected = false;
  try {
    (void)scadagent::eda::fdtd(a);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  need(rejected, "A misspelled source field must be rejected");
}
}  // namespace
int main()
{
  try {
    test_cavity_mode_against_discrete_yee_dispersion();
    test_material_box_and_loss();
    test_zero_source_and_rejections();
    std::cout << "3D Yee FDTD tests passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& e) {
    std::cerr << "3D Yee FDTD test failed: " << e.what() << '\n';
    return EXIT_FAILURE;
  }
}
