#include "multigpu.h"

#include "../gpufdtd/gpufdtd.h"
#include "../sparsefem/sparsefem.h"
#include "agent.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {
void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

bool safeId(const std::string& value)
{
  if (value.empty() || value.size() > 64) return false;
  for (const unsigned char c : value)
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
          c == '-'))
      return false;
  return true;
}

struct Job {
  std::string id;
  std::string tool;
  Json arguments;
};
}  // namespace

Json multigpuWithDevices(const Json& request, const Json& deviceReport, const MultiGpuRunner& run)
{
  require(request.is_object(), "multigpu request must be an object");
  for (auto it = request.begin(); it != request.end(); ++it)
    require(it.key() == "jobs" || it.key() == "fallback",
            "multigpu request has unsupported field: " + it.key());
  require(request.contains("jobs") && request.at("jobs").is_array() && !request.at("jobs").empty() &&
            request.at("jobs").size() <= 128,
          "jobs must contain 1 to 128 independent jobs");
  require(static_cast<bool>(run), "multigpu runner is empty");

  const std::string fallback = request.value("fallback", std::string("none"));
  require(fallback == "none" || fallback == "cpu", "fallback must be none or cpu");
  require(deviceReport.is_object() && deviceReport.contains("available") &&
            deviceReport.at("available").is_boolean() && deviceReport.contains("devices") &&
            deviceReport.at("devices").is_array(),
          "OpenCL device report is malformed");
  const auto& devices = deviceReport.at("devices");
  require(deviceReport.at("available").get<bool>() == !devices.empty(),
          "OpenCL device report availability does not match its device list");
  if (devices.empty() && fallback != "cpu")
    throw std::runtime_error(
      "No OpenCL devices are available; choose fallback: cpu to run portable CPU jobs.");

  std::vector<std::string> deviceNames;
  deviceNames.reserve(devices.size());
  for (const auto& device : devices) {
    require(device.is_object() && device.contains("name") && device.at("name").is_string() &&
              !device.at("name").get<std::string>().empty(),
            "OpenCL device report contains an invalid device");
    deviceNames.push_back(device.at("name").get<std::string>());
  }

  std::vector<Job> jobs;
  std::vector<std::string> ids;
  jobs.reserve(request.at("jobs").size());
  for (const auto& item : request.at("jobs")) {
    require(item.is_object() && item.size() == 3 && item.contains("id") && item.at("id").is_string() &&
              item.contains("tool") && item.at("tool").is_string() && item.contains("arguments") &&
              item.at("arguments").is_object(),
            "each job must contain only id, tool and object arguments");
    const std::string id = item.at("id").get<std::string>();
    require(safeId(id), "job id must use 1-64 ASCII letters, digits, underscore or hyphen");
    require(std::ranges::find(ids, id) == ids.end(), "job ids must be unique");
    ids.push_back(id);
    const std::string tool = item.at("tool").get<std::string>();
    require(tool == "gpufdtd" || tool == "sparsefem", "job tool must be gpufdtd or sparsefem");
    require(!item.at("arguments").contains("backend") && !item.at("arguments").contains("deviceIndex"),
            "backend and deviceIndex are assigned by multigpu");
    jobs.push_back({.id = id, .tool = tool, .arguments = item.at("arguments")});
  }

  const bool cpuFallback = devices.empty();
  const std::size_t lanes = cpuFallback ? std::min<std::size_t>(jobs.size(), 4)
                                        : std::min<std::size_t>(jobs.size(), devices.size());
  std::vector<Json> rows(jobs.size());
  std::vector<std::jthread> workers;
  workers.reserve(lanes);
  for (std::size_t lane = 0; lane < lanes; ++lane) {
    workers.emplace_back([&, lane] {
      for (std::size_t index = lane; index < jobs.size(); index += lanes) {
        const auto& job = jobs[index];
        const std::size_t deviceIndex = cpuFallback ? 0 : lane;
        const std::string device = cpuFallback ? "CPU" : deviceNames.at(deviceIndex);
        Json arguments = job.arguments;
        arguments["backend"] = cpuFallback ? "cpu" : "opencl";
        if (cpuFallback) arguments.erase("deviceIndex");
        else arguments["deviceIndex"] = deviceIndex;
        try {
          Json value = run(job.tool, arguments);
          require(value.is_object(), "solver returned a non-object result");
          const std::string backend =
            value.value("backend", std::string(cpuFallback ? "cpu" : "opencl"));
          require(backend == (cpuFallback ? "cpu" : "opencl"),
                  "solver reported a backend different from its assigned device");
          const std::string actualDevice = value.value("device", device);
          const bool valid = !value.contains("valid") ||
                             (value.at("valid").is_boolean() && value.at("valid").get<bool>());
          rows[index] = {{"id", job.id},
                         {"tool", job.tool},
                         {"deviceIndex", cpuFallback ? Json(nullptr) : Json(deviceIndex)},
                         {"device", actualDevice},
                         {"backend", backend},
                         {"valid", valid},
                         {"result", std::move(value)}};
        } catch (const std::exception& error) {
          rows[index] = {{"id", job.id},
                         {"tool", job.tool},
                         {"deviceIndex", cpuFallback ? Json(nullptr) : Json(deviceIndex)},
                         {"device", device},
                         {"backend", cpuFallback ? "cpu" : "opencl"},
                         {"valid", false},
                         {"error", error.what()}};
        } catch (...) {
          rows[index] = {{"id", job.id},
                         {"tool", job.tool},
                         {"deviceIndex", cpuFallback ? Json(nullptr) : Json(deviceIndex)},
                         {"device", device},
                         {"backend", cpuFallback ? "cpu" : "opencl"},
                         {"valid", false},
                         {"error", "unknown solver failure"}};
        }
      }
    });
  }
  workers.clear();

  bool valid = true;
  for (const auto& row : rows) valid = valid && row.value("valid", false);
  return {{"valid", valid},
          {"deviceCount", devices.size()},
          {"devices", devices},
          {"fallback", fallback},
          {"fallbackUsed", cpuFallback},
          {"ordered", true},
          {"results", std::move(rows)}};
}

Json multigpu(const Json& args)
{
  const Json inventory = gpufdtd({{"action", "devices"}});
  return multigpuWithDevices(args, inventory, [](const std::string& tool, const Json& arguments) {
    if (tool == "gpufdtd") return gpufdtd(arguments);
    return sparsefem(arguments);
  });
}

}  // namespace scadagent::eda
