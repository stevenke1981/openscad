#pragma once

#include "../agent.h"

namespace scadagent::eda {
Json readback(const Json& args);
std::string pnpCsv(const Json& placements);
}  // namespace scadagent::eda
