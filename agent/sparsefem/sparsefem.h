#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Bounded 3D vector Maxwell curl-curl FEM using lowest-order Nedelec edges.
Json sparsefem(const Json& args);

}  // namespace scadagent::eda
