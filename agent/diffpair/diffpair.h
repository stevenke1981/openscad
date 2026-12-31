#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Generate and atomically preview/apply a symmetric differential pair route.
Json diffpair(const Json& args);

}  // namespace scadagent::eda
