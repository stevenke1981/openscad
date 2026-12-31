#include "../fem/fem.h"
#include "../gpufem/gpufem.h"
#include "../sparsefem/sparsefem.h"
#include "agent.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace {
using scadagent::Json;

Json request()
{
  return {{"width", 20},
          {"height", 16},
          {"thickness", 8},
          {"mesh", {3, 3, 3}},
          {"epsr", 4.2},
          {"conductivity", 0.01},
          {"frequenciesHz", {5.9e9}},
          {"source", {{"x", 10}, {"y", 8}, {"z", 4}, {"axis", "x"}, {"amplitude", 1}}},
          {"slice", {{"z", 4}, {"nx", 7}, {"ny", 5}}}};
}

Json example()
{
  const auto path =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "sparsefem.json";
  std::ifstream input(path);
  assert(input.good());
  return Json::parse(input);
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
  using scadagent::eda::sparsefem;
  const auto small = request();
  const auto dense = fem(small);
  auto sparseRequest = small;
  sparseRequest["tolerance"] = 1e-10;
  const auto sparse = sparsefem(sparseRequest);
  assert(sparse.at("mesh") == dense.at("mesh"));
  assert(sparse.at("samples").size() == dense.at("samples").size());
  const double densePeak = dense.at("samples")[0].at("peakField").get<double>();
  const double sparsePeak = sparse.at("samples")[0].at("peakField").get<double>();
  assert(std::abs(sparsePeak - densePeak) / std::max(densePeak, 1e-30) < 1e-7);
  assert(sparse.at("samples")[0].at("residual").get<double>() <= 1e-10);
  for (std::size_t j = 0; j < dense.at("fieldSlice").size(); ++j)
    for (std::size_t i = 0; i < dense.at("fieldSlice")[j].size(); ++i) {
      const double exact = dense.at("fieldSlice")[j][i].get<double>();
      const double approximate = sparse.at("fieldSlice")[j][i].get<double>();
      assert(std::abs(approximate - exact) / std::max(exact, 1e-30) < 1e-7);
    }

  auto zero = request();
  zero["source"]["amplitude"] = 0;
  const auto silence = sparsefem(zero);
  assert(silence.at("samples")[0].at("peakField") == 0);
  auto blocked = example();
  blocked["source"]["z"] = 5;
  assert(rejects([&] { (void)sparsefem(blocked); }));
  auto largeRequest = request();
  largeRequest["mesh"] = {5, 5, 4};
  largeRequest["slice"] = {{"z", 4}, {"nx", 8}, {"ny", 7}};
  const auto largeResult = sparsefem(largeRequest);
  assert(largeResult.at("mesh").at("edges") > 512);
  assert(largeResult.at("samples")[0].at("residual").get<double>() <= 1e-8);
  assert(largeResult.at("solver").at("method") == "jacobi-bicgstab-complex");
  std::cout << "sparse FEM: edges=" << largeResult.at("mesh").at("edges")
            << " tetrahedra=" << largeResult.at("mesh").at("tetrahedra")
            << " iterations=" << largeResult.at("samples")[0].at("iterations")
            << " residual=" << largeResult.at("samples")[0].at("residual") << '\n';

  auto failed = largeRequest;
  failed["tolerance"] = 1e-12;
  failed["maxIterations"] = 1;
  assert(rejects([&] { (void)sparsefem(failed); }));
  auto automaticRequest = small;
  automaticRequest["backend"] = "auto";
  const auto automatic = sparsefem(automaticRequest);
  assert(automatic.at("backend") == "cpu" || automatic.at("backend") == "opencl");
  const auto devices = scadagent::eda::gpu::openclDevices();
  if (!devices.empty()) {
    auto gpuRequest = sparseRequest;
    gpuRequest["backend"] = "opencl";
    gpuRequest["deviceIndex"] = 0;
    const auto gpuResult = sparsefem(gpuRequest);
    assert(gpuResult.at("backend") == "opencl");
    const double gpuPeak = gpuResult.at("samples")[0].at("peakField").get<double>();
    assert(std::abs(gpuPeak - sparsePeak) / std::max(sparsePeak, 1e-30) < 1e-7);
    const double cpuResidual = sparse.at("samples")[0].at("residual").get<double>();
    const double gpuResidual = gpuResult.at("samples")[0].at("residual").get<double>();
    assert(std::isfinite(gpuResidual));
    assert(cpuResidual <= 1.01e-10 && gpuResidual <= 1.01e-10);
    for (std::size_t j = 0; j < sparse.at("fieldSlice").size(); ++j)
      for (std::size_t i = 0; i < sparse.at("fieldSlice")[j].size(); ++i) {
        const double cpuValue = sparse.at("fieldSlice")[j][i].get<double>();
        const double gpuValue = gpuResult.at("fieldSlice")[j][i].get<double>();
        assert(std::abs(gpuValue - cpuValue) <= 1e-6 * std::max(1.0, std::abs(cpuValue)));
      }
    std::cout << "OpenCL agreement: device=" << gpuResult.at("device")
              << " relativePeakError=" << std::abs(gpuPeak - sparsePeak) / std::max(sparsePeak, 1e-30)
              << '\n';
    auto invalidDevice = gpuRequest;
    invalidDevice["deviceIndex"] = devices.size();
    assert(rejects([&] { (void)sparsefem(invalidDevice); }));
    auto automaticInvalidDevice = automaticRequest;
    automaticInvalidDevice["deviceIndex"] = devices.size();
    const auto fallback = sparsefem(automaticInvalidDevice);
    assert(fallback.at("backend") == "cpu" && fallback.contains("fallbackReason"));
  } else {
    auto gpuRequest = small;
    gpuRequest["backend"] = "opencl";
    assert(rejects([&] { (void)sparsefem(gpuRequest); }));
    assert(automatic.at("backend") == "cpu");
    assert(automatic.contains("fallbackReason"));
  }
  auto exampleRequest = example();
  exampleRequest["backend"] = "auto";
  const auto sample = sparsefem(exampleRequest);
  assert(sample.at("fieldSlice").is_array());
  return 0;
}
