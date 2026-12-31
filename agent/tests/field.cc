#include "../field/field.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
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

void near(double actual, double expected, double relative, const std::string& message)
{
  if (!std::isfinite(actual) || std::abs(actual - expected) > relative * std::abs(expected)) {
    throw std::runtime_error(message + " (actual=" + std::to_string(actual) +
                             ", expected=" + std::to_string(expected) + ")");
  }
}

scadagent::Json base(const char *geometry, std::size_t nx, std::size_t ny)
{
  return scadagent::Json{{"geometry", geometry},
                         {"widthMm", 12.0},
                         {"gapMm", 1.0},
                         {"substrateHeightMm", 1.6},
                         {"airHeightMm", 3.0},
                         {"substrateEr", 4.2},
                         {"grid", {{"nx", nx}, {"ny", ny}}},
                         {"maxIterations", 6000},
                         {"tolerance", 2e-6}};
}

void test_parallel_plate_analytical()
{
  auto args = base("parallel_plate", 41, 25);
  args["widthMm"] = 18.0;
  args["gapMm"] = 1.2;
  args["substrateEr"] = 3.1;
  args["tolerance"] = 1e-11;
  args["maxIterations"] = 8000;
  const auto result = scadagent::eda::field(args);
  require(result.at("valid") == true, "parallel plate result should be valid");
  require(result.at("convergence").at("converged") == true, "parallel plate solve should converge");
  near(result.at("capacitancePerM").get<double>(),
       result.at("analytical").at("capacitancePerM").get<double>(), 1e-10,
       "parallel plate capacitance should match analytical solution");
  near(result.at("impedanceOhm").get<double>(), result.at("analytical").at("impedanceOhm").get<double>(),
       1e-10, "parallel plate impedance should match analytical solution");
  require(result.at("potential").at("values").size() == 25,
          "potential grid should contain y-major rows");
}

void test_microstrip_mesh_convergence()
{
  auto args = base("microstrip", 41, 33);
  args["widthMm"] = 0.8;
  args["refinements"] = scadagent::Json::array({{{"nx", 61}, {"ny", 49}}, {{"nx", 81}, {"ny", 65}}});
  const auto result = scadagent::eda::field(args);
  const auto& rows = result.at("refinement");
  require(rows.size() == 3, "all requested microstrip resolutions should be reported");
  const double coarse = rows.at(0).at("impedanceOhm").get<double>();
  const double medium = rows.at(1).at("impedanceOhm").get<double>();
  const double fine = rows.at(2).at("impedanceOhm").get<double>();
  require(std::isfinite(coarse) && std::isfinite(medium) && std::isfinite(fine),
          "microstrip impedance should be finite at every resolution");
  require(std::abs(fine - medium) / fine < std::abs(medium - coarse) / medium,
          "microstrip impedance should converge with mesh refinement: " + std::to_string(coarse) + ", " +
            std::to_string(medium) + ", " + std::to_string(fine));
  require(std::abs(fine - medium) / fine < 0.02, "mesh change must be under 2% for this fixture");
  const auto& x = result.at("potential").at("xMm");
  for (const double edge : {-0.4, 0.4})
    require(
      std::ranges::any_of(
        x, [edge](const scadagent::Json& node) { return std::abs(node.get<double>() - edge) < 1e-12; }),
      "mesh lost a conductor edge");
  require(result.at("effectivePermittivity").get<double>() > 1.0,
          "dielectric microstrip should have effective permittivity above air");
  require(result.at("delayPsPerMm").get<double>() > 0.0, "microstrip delay should be positive");
}

void test_odd_differential_drive_and_symmetry()
{
  auto args = base("microstrip", 81, 49);
  args["mode"] = "oddDifferential";
  args["widthMm"] = 0.8;
  args["gapMm"] = 0.4;
  const auto result = scadagent::eda::field(args);
  require(result.at("conductorVoltagesV") == scadagent::Json::array({1.0, -1.0}),
          "odd differential should drive traces at plus and minus one volt");
  require(result.at("conductors").size() == 3,
          "odd differential result should include ground and two traces");
  const auto& values = result.at("potential").at("values");
  const auto center = values.at(values.size() - 1).at(values.at(0).size() / 2).get<double>();
  require(std::abs(center) < 5e-5, "odd symmetry plane should stay at zero potential");
  require(result.at("impedanceOhm").get<double>() > 0.0, "odd-mode impedance should be positive");
  require(result.at("energyJPerM").get<double>() > 0.0, "field energy should be positive");
}

// Integrate each rectangular cell independently from the public potential.
void test_nonuniform_interface()
{
  auto args = base("microstrip", 51, 21);
  args["substrateHeightMm"] = 0.19;
  args["widthMm"] = 0.68;
  const auto result = scadagent::eda::field(args);
  const auto& potential = result.at("potential");
  const auto& x = potential.at("xMm");
  const auto& y = potential.at("yMm");
  const auto& v = potential.at("values");
  const auto sq = [](double a) { return a * a; };
  double energy = 0;
  for (std::size_t j = 1; j < y.size(); ++j) {
    const double dy = y[j].get<double>() - y[j - 1].get<double>();
    const double er = (y[j].get<double>() + y[j - 1].get<double>()) < 0 ? 4.2 : 1.;
    for (std::size_t i = 1; i < x.size(); ++i) {
      const double dx = x[i].get<double>() - x[i - 1].get<double>();
      const double a = v[j - 1][i - 1], b = v[j - 1][i], c = v[j][i - 1], d = v[j][i];
      energy += 0.25 * 8.8541878128e-12 * er *
                ((sq(b - a) + sq(d - c)) * dy / dx + (sq(c - a) + sq(d - b)) * dx / dy);
    }
  }
  near(result.at("energyJPerM").get<double>(), energy, 1e-10, "nonuniform dielectric energy");
}

void test_bounded_invalid_inputs()
{
  auto bad = base("parallel_plate", 41, 25);
  bad["grid"]["nx"] = 300;
  bool rejected = false;
  try {
    (void)scadagent::eda::field(bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  require(rejected, "oversized grid should be rejected");
  bad = base("microstrip", 25, 21);
  bad["maxIterations"] = 1;
  rejected = false;
  try {
    (void)scadagent::eda::field(bad);
  } catch (const std::runtime_error&) {
    rejected = true;
  }
  require(rejected, "an unconverged field must fail rather than return unreliable metrics");
}

}  // namespace

int main()
{
  try {
    test_parallel_plate_analytical();
    test_microstrip_mesh_convergence();
    test_odd_differential_drive_and_symmetry();
    test_nonuniform_interface();
    test_bounded_invalid_inputs();
    std::cout << "field solver tests passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << "field solver test failed: " << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
