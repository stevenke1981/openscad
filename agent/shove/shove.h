#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Preview/apply a trace edit while deterministically displacing unlocked traces.
Json shove(const Json& args);

}  // namespace scadagent::eda
