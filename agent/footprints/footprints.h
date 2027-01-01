#pragma once

#include "agent.h"

namespace scadagent {
Json footprints(const Json& args);
// Expands placements into pads, 3D bodies, BOM and placement checks. A placement with "land" (see
// eda/land.h) brings its own pads, all others name a footprint of the catalog.
Json place(const Json& board);
}  // namespace scadagent
