#include "../fem/fem.h"
#include "agent.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
scadagent::Json request()
{
  return {{"width", 20},
          {"height", 16},
          {"thickness", 8},
          {"mesh", {3, 3, 3}},
          {"epsr", 4.2},
          {"conductivity", 0.01},
          {"frequenciesHz", {4.7e9, 5.4e9, 5.9e9, 6.4e9, 7.2e9}},
          {"source", {{"x", 10}, {"y", 8}, {"z", 4}, {"axis", "x"}, {"amplitude", 1}}},
          {"slice", {{"z", 4}, {"nx", 9}, {"ny", 7}}},
          {"materials",
           {{"boxes",
             {{{"min", {0, 0, 0}}, {"max", {3, 3, 1}}, {"er", 4.2}, {"sigmaSm", 0.01}},
              {{"min", {1, 1, 1}}, {"max", {2, 2, 2}}, {"er", 4.2}, {"sigmaSm", 0}, {"pec", true}}}}}}};
}

scadagent::Json example()
{
  const auto path =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "fem.json";
  std::ifstream input(path);
  assert(input.good());
  return scadagent::Json::parse(input);
}

template <typename Function>
bool rejects(Function&& function)
{
  try {
    function();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}
}  // namespace

int main()
{
  using scadagent::eda::fem;
  auto analyticRequest = request();
  analyticRequest.erase("materials");
  assert(fem(analyticRequest).at("validation").at("applicable") == false);
  analyticRequest["conductivity"] = 0;
  for (const auto *axis : {"x", "y", "z"}) {
    auto outside = analyticRequest;
    outside["source"][axis] = 21;
    assert(rejects([&] { (void)fem(outside); }));
  }
  const auto result = fem(analyticRequest);
  assert(result.at("mesh").at("element") == "first-order-nedelec-tetra");
  assert(result.at("mesh").at("tetrahedra") == 162);
  assert(result.at("samples").size() == 5);
  assert(result.at("validation").at("relativeError") < 0.01);
  assert(result.at("validation").at("applicable") == true);
  for (const auto& sample : result.at("samples")) {
    assert(std::isfinite(sample.at("peakField").get<double>()));
    assert(sample.at("residual").get<double>() < 1e-7);
  }
  std::cout << "Nedelec FEM: edges=" << result.at("mesh").at("edges")
            << " analytic_Hz=" << result.at("validation").at("analyticModeHz")
            << " peak_Hz=" << result.at("validation").at("peakFrequencyHz")
            << " relative_error=" << result.at("validation").at("relativeError")
            << " residual_max=" << result.at("samples").back().at("residual") << '\n';
  assert(result.at("fieldSlice").size() == 7);
  assert(result.at("fieldSlice").at(0).size() == 9);
  auto peak = 0.0;
  for (const auto& row : result.at("fieldSlice"))
    for (const auto& value : row) peak = std::max(peak, value.get<double>());
  assert(peak > 0);
  const auto sample = fem(example());
  assert(sample.at("fieldSlice").is_array());
  assert(sample.at("validation").at("applicable") == false);

  auto invalid = request();
  invalid["mesh"] = {9, 9, 9};
  assert(rejects([&] { (void)fem(invalid); }));
  invalid = request();
  invalid["materials"]["boxes"][0]["max"] = {3, 3, 5};
  assert(rejects([&] { (void)fem(invalid); }));
  return 0;
}
