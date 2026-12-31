#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Balance an already routed differential pair using the project's trace/via IDs.
Json delay(const Json& args);

}  // namespace scadagent::eda
