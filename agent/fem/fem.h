#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Bounded 3D vector Maxwell curl-curl FEM using lowest-order Nedelec edges.
Json fem(const Json& args);

}  // namespace scadagent::eda
