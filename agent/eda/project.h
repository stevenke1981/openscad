#pragma once
#include "agent.h"

namespace scadagent::eda {
// Pure value API. The caller owns the project and chooses when to publish it.
Json project(const Json& request);
Json inspect(const Json& design);
Json execute(const Json& request);
std::string bomCsv(const Json& parts);
}  // namespace scadagent::eda
