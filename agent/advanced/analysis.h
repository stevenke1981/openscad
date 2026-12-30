#pragma once

#include "../agent.h"

namespace scadagent::advanced {

// Normalize one bounded SPICE analysis. `sources` entries contain name,
// normalized reference, and type fields from validated device definitions.
Json analysis(const Json& circuit, const Json& sources);

}  // namespace scadagent::advanced
