#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Rip up only explicitly listed copper, retry deterministic orders, and atomically replace it.
Json reroute(const Json& args);

}  // namespace scadagent::eda
