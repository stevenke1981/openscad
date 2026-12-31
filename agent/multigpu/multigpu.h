#pragma once

#include "../agent.h"

#include <functional>
#include <string>

namespace scadagent::eda {

using MultiGpuRunner = std::function<Json(const std::string&, const Json&)>;

Json multigpuWithDevices(const Json& request, const Json& deviceReport, const MultiGpuRunner& run);
Json multigpu(const Json& args);

}  // namespace scadagent::eda
