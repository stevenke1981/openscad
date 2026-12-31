#pragma once

#include "agent.h"

namespace scadagent::eda {

// Convert a normalized electronic design into the legacy board/assembly shape
// consumed by the existing placement, PCB, DRC and fabrication functions.
Json layout(const Json& design, const Json& components);

}  // namespace scadagent::eda
