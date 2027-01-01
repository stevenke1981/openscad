#pragma once

#include "agent.h"

namespace scadagent::eda {

// Convert a normalized electronic design into the legacy board/assembly shape
// consumed by the existing placement, PCB, DRC and fabrication functions. `custom` lists the parts
// without an electrical model as reported by connectivity(). Parts that name a library component take
// their footprint from it, so "footprint" is optional in their placement.
Json layout(const Json& design, const Json& components, const Json& custom = Json::array());

}  // namespace scadagent::eda
