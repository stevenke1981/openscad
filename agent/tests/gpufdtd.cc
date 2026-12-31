#include "../gpufdtd/gpufdtd.h"
#include "../fdtd/fdtd.h"
#include "agent.h"
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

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
}  // namespace
int main()
{
  try {
    test_cpu_entry_matches_existing();
    test_device_listing_and_explicit_failure();
    test_gpu_input_bounds();
    std::cout << "GPU FDTD tests passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception& e) {
    std::cerr << "GPU FDTD test failed: " << e.what() << '\n';
    return EXIT_FAILURE;
  }
}
