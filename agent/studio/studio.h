#pragma once
#include "agent.h"

namespace scadagent::studio {
// In-memory API only. No workspace paths, file writes or process execution.
std::string page();
Json dispatch(const Json& request);
Json demo();
Json pairDemo();
Json engineeringExample(const std::string& name);
}  // namespace scadagent::studio
