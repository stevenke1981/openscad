#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Preview/apply a single interactive board trace edit, or expose a route-oriented view.
Json routing(const Json& args);

}  // namespace scadagent::eda
