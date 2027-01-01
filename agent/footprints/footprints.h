#pragma once

#include "agent.h"

namespace scadagent {
Json footprints(const Json& args);
// Expands placements into pads, 3D bodies, BOM and placement checks. A placement with "land" (see
// eda/land.h) brings its own pads, all others name a footprint of the catalog.
// A placement has "x", "y" and optionally
//   "rotation"  degrees in [0,360), counterclockwise as seen from the top
//   "side"      "top" (default) or "bottom". A bottom footprint is mirrored (x to -x), then turned
//   "overhang"  true lets the body reach past the board edge. Copper and holes are still checked
Json place(const Json& board);
}  // namespace scadagent
