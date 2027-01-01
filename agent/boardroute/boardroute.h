#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Deterministic whole-board multi-layer routing preview/apply. "viaInPad": false keeps vias of a net
// off its surface mount pads, which would otherwise lose solder into the hole. The default is true.
Json boardroute(const Json& args);

// The eda action "place" (see eda/place.h) with an optional "route": {"grid","width","diameter",
// "drill","viaCost","layers","searchBudget"}. It adds the traces that connect the new part, so that
// "changes" can be applied in one step.
Json placeComponent(const Json& args);

}  // namespace scadagent::eda
