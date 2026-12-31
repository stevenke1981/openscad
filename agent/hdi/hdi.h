#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Deterministic HDI routing preview/apply. Optional BGA escape artifacts are
// supplied as {traces:[...], vias:[...]} in the same shape as pcb::escape.
Json hdi(const Json& args);

}  // namespace scadagent::eda
