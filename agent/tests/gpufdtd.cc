#include "../gpufdtd/gpufdtd.h"
#include "../fdtd/fdtd.h"
#include "../absorber/absorber.h"
#include "agent.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void need(bool ok, const std::string& why)
{
  if (!ok) throw std::runtime_error(why);
}
scadagent::Json fixture()
{
  scadagent::Json a = {{"nx", 12},    {"ny", 10},          {"nz", 8},
                       {"dxMm", 1.0}, {"dyMm", 1.0},       {"dzMm", 1.0},
                       {"steps", 72}, {"sampleStride", 2}, {"cflSafety", 0.91}};
  a["materials"] = {
    {"backgroundEr", 1.0},
    {"boxes", scadagent::Json::array({scadagent::Json{
                {"min", {6, 2, 2}}, {"max", {8, 8, 6}}, {"er", 3.4}, {"sigmaSm", 0.01}}})}};
  a["source"] = {{"component", "ex"},
                 {"index", {3, 5, 4}},
                 {"frequencyHz", 2.2e9},
                 {"amplitudeVPerM", 1.0},
                 {"pulseWidthCycles", 2.0}};
  a["probe"] = {{"component", "ex"}, {"index", {8, 5, 4}}};
  a["frequenciesHz"] = {1.8e9, 2.2e9, 2.6e9};
  a["slice"] = {{"component", "ex"}, {"axis", "z"}, {"index", 4}};
  return a;
}
void test_cpu_entry_matches_existing()
{
  auto a = fixture();
  auto old = scadagent::eda::fdtd(a);
  a["backend"] = "cpu";
  auto r = scadagent::eda::gpufdtd(a);
  need(r.at("backend") == "cpu" && r.at("device") == "CPU", "CPU backend must be explicit");
  need(r.at("samples") == old.at("samples"), "CPU backend should preserve existing FDTD samples");
  need(r.at("frequencyResponse") == old.at("frequencyResponse"),
       "CPU backend should preserve existing FDTD response");
}
void test_device_listing_and_explicit_failure()
{
  auto devices = scadagent::eda::gpufdtd(scadagent::Json{{"action", "devices"}});
  need(devices.contains("available") && devices.contains("devices"),
       "device query should report availability");
  if (devices.at("available").get<bool>() && !devices.at("devices").empty())
    std::cout << "OpenCL device: " << devices.at("devices").at(0).at("name").get<std::string>() << '\n';
  if (!devices.at("available").get<bool>()) {
    auto a = fixture();
    a["backend"] = "opencl";
    bool rejected = false;
    try {
      (void)scadagent::eda::gpufdtd(a);
    } catch (const std::exception& e) {
      rejected = std::string(e.what()).find("OpenCL") != std::string::npos ||
                 std::string(e.what()).find("GPU") != std::string::npos;
    }
    need(rejected, "explicit unavailable GPU backend must fail clearly");
    return;
  }
  auto a = fixture();
  auto cpu = scadagent::eda::fdtd(a);
  a["backend"] = "opencl";
  auto gpu = scadagent::eda::gpufdtd(a);
  need(gpu.at("backend") == "opencl" && !gpu.at("device").get<std::string>().empty(),
       "GPU result must identify its actual OpenCL device");
  need(gpu.at("deviceIndex") == 0, "default GPU selection should report index zero");
  auto invalidDevice = a;
  invalidDevice["deviceIndex"] = devices.at("devices").size();
  bool rejectedDevice = false;
  try {
    (void)scadagent::eda::gpufdtd(invalidDevice);
  } catch (const std::invalid_argument&) {
    rejectedDevice = true;
  }
  need(rejectedDevice, "out-of-range GPU device index must be rejected");
  const auto& x = cpu.at("samples");
  const auto& y = gpu.at("samples");
  need(x.size() == y.size(), "GPU and CPU sample counts should match");
  for (std::size_t i = 0; i < x.size(); ++i) {
    const double cv = x[i].at("fieldVPerM").get<double>(), gv = y[i].at("fieldVPerM").get<double>();
    need(std::abs(cv - gv) <= 1e-7 + std::abs(cv) * 2e-5, "GPU probe must numerically match CPU FDTD");
  }
  const auto& cs = cpu.at("fieldSlice");
  const auto& gs = gpu.at("fieldSlice");
  need(cs.size() == gs.size(), "GPU and CPU slices should have equal shape");
  for (std::size_t j = 0; j < cs.size(); ++j)
    for (std::size_t i = 0; i < cs[j].size(); ++i) {
      const double cv = cs[j][i].get<double>(), gv = gs[j][i].get<double>();
      need(std::abs(cv - gv) <= 1e-7 + std::abs(cv) * 2e-5, "GPU field slice must match CPU FDTD");
    }
  const auto& cr = cpu.at("frequencyResponse");
  const auto& gr = gpu.at("frequencyResponse");
  for (std::size_t i = 0; i < cr.size(); ++i) {
    const double cv = cr[i].at("magnitude").get<double>(), gv = gr[i].at("magnitude").get<double>();
    need(std::abs(cv - gv) <= 1e-7 + std::abs(cv) * 2e-5, "GPU DFT must match CPU FDTD");
  }
}
void test_gpu_input_bounds()
{
  auto a = fixture();
  a["backend"] = "opencl";
  a["materials"]["boxes"][0]["max"] = scadagent::Json::array({1000, 8, 6});
  bool rejected = false;
  try {
    (void)scadagent::eda::gpufdtd(a);
  } catch (const std::exception&) {
    rejected = true;
  }
  need(rejected, "out-of-range voxel boxes must be rejected before GPU buffer use");
}
void test_graded_absorber()
{
  scadagent::Json cfg{
    {"boundary",
     {{"type", "gradedLoss"}, {"thicknessCells", 7}, {"targetReflection", 0.01}, {"order", 3}}}};
  scadagent::eda::absorber::Grid const grid{.nx = 24, .ny = 24, .nz = 24};
  auto const boundary = scadagent::eda::absorber::configure(cfg, grid, 1e-3, 1e-3, 1e-3, 1.0);
  const std::vector<double> er(24uz * 24 * 24, 1.0);
  std::vector<double> sigma(er.size(), 0.0);
  scadagent::eda::absorber::apply(boundary, grid, 1e-3, 1e-3, 1e-3, er, sigma);
  need(boundary.sigmaMaxSm > 0 && sigma[0] > sigma[(12 * 24 + 12) * 24 + 12],
       "graded absorber should taper conductivity toward the interior");
  auto a = fixture();
  a["nx"] = 24;
  a["ny"] = 24;
  a["nz"] = 24;
  a["steps"] = 2000;
  a["source"]["index"] = {12, 12, 12};
  a["probe"]["index"] = {12, 12, 12};
  a["source"]["frequencyHz"] = 8e9;
  a["frequenciesHz"] = {6e9, 8e9, 10e9};
  auto pec = scadagent::eda::fdtd(a);
  a["boundary"] = cfg.at("boundary");
  auto absorbed = scadagent::eda::fdtd(a);
  need(absorbed.at("boundary").at("type") == "gradedLoss", "absorber configuration should be reported");
  const double energyRatio = absorbed.at("energyJ").get<double>() / pec.at("energyJ").get<double>();
  need(energyRatio < 0.7, "graded absorbing boundary should reduce late reflected field energy, ratio=" +
                            std::to_string(energyRatio));
  const auto& pecSamples = pec.at("samples");
  const auto& absSamples = absorbed.at("samples");
  double pecLate = 0, absLate = 0;
  for (std::size_t i = 0; i < pecSamples.size(); ++i)
    if (pecSamples[i].at("timeS").get<double>() > 1.5e-9) {
      pecLate = std::max(pecLate, std::abs(pecSamples[i].at("fieldVPerM").get<double>()));
      absLate = std::max(absLate, std::abs(absSamples[i].at("fieldVPerM").get<double>()));
    }
  need(absLate < pecLate * 0.98, "graded layer should reduce the late reflected probe pulse, ratio=" +
                                   std::to_string(absLate / pecLate));
  auto devices = scadagent::eda::gpufdtd(scadagent::Json{{"action", "devices"}});
  if (devices.at("available").get<bool>()) {
    a["steps"] = 120;
    a["backend"] = "opencl";
    auto gpu = scadagent::eda::gpufdtd(a);
    auto cpuSmall = a;
    cpuSmall.erase("backend");
    auto reference = scadagent::eda::fdtd(cpuSmall);
    const auto& x = reference.at("samples");
    const auto& y = gpu.at("samples");
    for (std::size_t i = 0; i < x.size(); ++i) {
      const double xv = x[i].at("fieldVPerM").get<double>(), yv = y[i].at("fieldVPerM").get<double>();
      need(std::abs(xv - yv) <= 1e-7 + std::abs(xv) * 2e-5,
           "graded boundary GPU and CPU fields must agree");
    }
  }
}
void test_cpml_cpu_gpu_and_reflection()
{
  scadagent::Json cpArgs{{"boundary",
                          {{"type", "cpml"},
                           {"thicknessCells", 7},
                           {"targetReflection", 0.01},
                           {"order", 3},
                           {"kappaMax", 5.0}}}};
  auto a = fixture();
  a["nx"] = 24;
  a["ny"] = 24;
  a["nz"] = 24;
  a["steps"] = 1800;
  a["source"]["index"] = {12, 12, 12};
  a["probe"]["index"] = {12, 12, 12};
  a["source"]["frequencyHz"] = 8e9;
  a["frequenciesHz"] = {6e9, 8e9, 10e9};
  a["boundary"] = cpArgs.at("boundary");
  auto cp = scadagent::eda::fdtd(a);
  a.erase("boundary");
  auto pec = scadagent::eda::fdtd(a);
  const double ratio = cp.at("energyJ").get<double>() / pec.at("energyJ").get<double>();
  need(
    cp.at("boundary").at("type") == "cpml" && ratio < 0.7,
    "CPML recursive memory should reduce PEC-reflected cavity energy; ratio=" + std::to_string(ratio));
  auto bad = a;
  bad["boundary"] = {{"type", "cpml"}, {"thicknessCells", 100}};
  bool rejected = false;
  try {
    (void)scadagent::eda::fdtd(bad);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  need(rejected, "invalid CPML thickness must be rejected");
  auto info = scadagent::eda::gpufdtd(scadagent::Json{{"action", "devices"}});
  if (info.at("available").get<bool>()) {
    a["boundary"] = cpArgs.at("boundary");
    a["steps"] = 120;
    a["backend"] = "opencl";
    auto gpu = scadagent::eda::gpufdtd(a);
    a.erase("backend");
    auto cpu = scadagent::eda::fdtd(a);
    const auto& x = cpu.at("samples");
    const auto& y = gpu.at("samples");
    need(x.size() == y.size(), "CPML GPU/CPU sample count mismatch");
    for (std::size_t i = 0; i < x.size(); ++i) {
      const double u = x[i].at("fieldVPerM").get<double>(), v = y[i].at("fieldVPerM").get<double>();
      need(std::abs(u - v) <= 1e-7 + std::abs(u) * 3e-5,
           "CPML convolution history differs between CPU and GPU");
    }
  }
}
}  // namespace
int main()
{
  try {
    test_cpu_entry_matches_existing();
    test_device_listing_and_explicit_failure();
    test_gpu_input_bounds();
    test_graded_absorber();
    test_cpml_cpu_gpu_and_reflection();
    std::cout << "GPU FDTD tests passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& e) {
    std::cerr << "GPU FDTD test failed: " << e.what() << '\n';
    return EXIT_FAILURE;
  }
}
