#include "../multigpu/multigpu.h"
#include "../gpufdtd/gpufdtd.h"
#include "../sparsefem/sparsefem.h"
#include "agent.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <string>

namespace {
using scadagent::Json;
using scadagent::eda::MultiGpuRunner;
using scadagent::eda::multigpuWithDevices;

Json fdtdJob()
{
  return {{"nx", 10},
          {"ny", 10},
          {"nz", 8},
          {"dxMm", 1.5},
          {"dyMm", 1.5},
          {"dzMm", 1.5},
          {"steps", 40},
          {"sampleStride", 2},
          {"materials", {{"backgroundEr", 1.0}}},
          {"source", {{"component", "ex"}, {"index", {2, 5, 4}}, {"frequencyHz", 2.4e9}}},
          {"probe", {{"component", "ex"}, {"index", {7, 5, 4}}}},
          {"frequenciesHz", {2.0e9, 2.4e9}},
          {"slice", {{"component", "ex"}, {"axis", "z"}, {"index", 4}}}};
}

Json femJob()
{
  return {{"width", 20},
          {"height", 16},
          {"thickness", 8},
          {"mesh", {2, 2, 2}},
          {"epsr", 4.2},
          {"conductivity", 0.01},
          {"frequenciesHz", {5.9e9}},
          {"source", {{"x", 10}, {"y", 8}, {"z", 4}, {"axis", "x"}, {"amplitude", 1}}},
          {"slice", {{"z", 4}, {"nx", 5}, {"ny", 5}}}};
}

Json jobs()
{
  return {{"fallback", "none"},
          {"jobs", Json::array({{{"id", "first"}, {"tool", "gpufdtd"}, {"arguments", fdtdJob()}},
                                {{"id", "failure"}, {"tool", "sparsefem"}, {"arguments", femJob()}},
                                {{"id", "third"}, {"tool", "gpufdtd"}, {"arguments", fdtdJob()}},
                                {{"id", "fourth"}, {"tool", "sparsefem"}, {"arguments", femJob()}}})}};
}

void testParallelStableOrderingAndPartialFailure()
{
  const Json devices{{"available", true},
                     {"devices", Json::array({{{"name", "GPU-A"}, {"backend", "opencl"}},
                                              {{"name", "GPU-B"}, {"backend", "opencl"}}})}};
  std::atomic<int> active{0};
  std::atomic<int> peak{0};
  std::mutex gateMutex;
  std::condition_variable gate;
  const MultiGpuRunner runner = [&](const std::string& tool, const Json& args) {
    assert(tool == "gpufdtd" || tool == "sparsefem");
    assert(args.at("backend") == "opencl");
    assert(args.at("deviceIndex").is_number_integer());
    const int now = active.fetch_add(1) + 1;
    int seen = peak.load();
    while (now > seen && !peak.compare_exchange_weak(seen, now)) {
    }
    {
      std::unique_lock lock(gateMutex);
      gate.notify_all();
      gate.wait_for(lock, std::chrono::seconds(2), [&] { return active.load() >= 2; });
    }
    active.fetch_sub(1);
    gate.notify_all();
    if (args.value("tag", std::string{}) == "failure")
      throw std::runtime_error("injected solver failure");
    return Json{{"backend", "opencl"},
                {"device", args.at("deviceIndex") == 0 ? "GPU-A" : "GPU-B"},
                {"tag", args.value("tag", std::string{})},
                {"valid", true}};
  };

  Json request = jobs();
  request["jobs"][0]["arguments"]["tag"] = "first";
  request["jobs"][1]["arguments"]["tag"] = "failure";
  request["jobs"][2]["arguments"]["tag"] = "third";
  request["jobs"][3]["arguments"]["tag"] = "fourth";
  const Json result = multigpuWithDevices(request, devices, runner);
  assert(peak.load() >= 2);
  assert(result.at("valid") == false);
  assert(result.at("ordered") == true);
  const auto& rows = result.at("results");
  assert(rows.size() == 4);
  assert(rows[0].at("id") == "first" && rows[0].at("deviceIndex") == 0);
  assert(rows[1].at("id") == "failure" && rows[1].at("deviceIndex") == 1);
  assert(rows[1].at("valid") == false && rows[1].at("error") == "injected solver failure");
  assert(rows[2].at("id") == "third" && rows[2].at("deviceIndex") == 0);
  assert(rows[3].at("id") == "fourth" && rows[3].at("deviceIndex") == 1);
}

void testExplicitCpuFallbackAndMissingDeviceRejection()
{
  Json request{
    {"fallback", "cpu"},
    {"jobs", Json::array({{{"id", "cpu-fdtd"}, {"tool", "gpufdtd"}, {"arguments", fdtdJob()}},
                          {{"id", "cpu-fem"}, {"tool", "sparsefem"}, {"arguments", femJob()}}})}};
  const Json noDevices{{"available", false}, {"devices", Json::array()}};
  const MultiGpuRunner runner = [](const std::string& tool, const Json& args) {
    assert(args.at("backend") == "cpu");
    assert(!args.contains("deviceIndex"));
    return tool == "gpufdtd" ? scadagent::eda::gpufdtd(args) : scadagent::eda::sparsefem(args);
  };
  const Json fallback = multigpuWithDevices(request, noDevices, runner);
  assert(fallback.at("valid") == true && fallback.at("deviceCount") == 0 &&
         fallback.at("fallback") == "cpu");
  assert(fallback.at("results").size() == 2 && fallback.at("results")[0].at("device") == "CPU");
  assert(fallback.at("results")[0].at("backend") == "cpu");
  assert(fallback.at("results")[1].at("backend") == "cpu");

  request["fallback"] = "none";
  bool rejected = false;
  try {
    (void)multigpuWithDevices(request, noDevices, runner);
  } catch (const std::exception&) {
    rejected = true;
  }
  assert(rejected);
}

void testRequestValidation()
{
  const Json devices{{"available", true}, {"devices", Json::array({{{"name", "GPU-A"}}})}};
  const MultiGpuRunner runner = [](const std::string&, const Json&) { return Json{{"valid", true}}; };
  auto duplicate = jobs();
  duplicate["jobs"][1]["id"] = "first";
  bool rejected = false;
  try {
    (void)multigpuWithDevices(duplicate, devices, runner);
  } catch (const std::exception&) {
    rejected = true;
  }
  assert(rejected);
}

void testRealOpenClDeviceWhenAvailable()
{
  const Json inventory = scadagent::eda::gpufdtd({{"action", "devices"}});
  if (!inventory.value("available", false) || inventory.at("devices").empty()) {
    std::cout << "OpenCL card test skipped: no device enumerated\n";
    return;
  }
  const Json request{
    {"jobs", Json::array({{{"id", "real-fdtd"}, {"tool", "gpufdtd"}, {"arguments", fdtdJob()}},
                          {{"id", "real-fem"}, {"tool", "sparsefem"}, {"arguments", femJob()}}})}};
  const Json result = scadagent::eda::multigpu(request);
  assert(result.at("valid") == true);
  assert(result.at("deviceCount") >= 1);
  assert(result.at("results")[0].at("backend") == "opencl");
  assert(!result.at("results")[0].at("device").get<std::string>().empty());
  assert(result.at("results")[1].at("backend") == "opencl");
  assert(!result.at("results")[1].at("device").get<std::string>().empty());
  std::cout << "OpenCL card verified for FDTD and FEM: "
            << result.at("results")[0].at("device").get<std::string>() << '\n';
}

}  // namespace

int main()
{
  try {
    testParallelStableOrderingAndPartialFailure();
    testExplicitCpuFallbackAndMissingDeviceRejection();
    testRequestValidation();
    testRealOpenClDeviceWhenAvailable();
    std::cout << "multigpu tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "multigpu test failed: " << error.what() << '\n';
    return 1;
  }
}
