#pragma once

#include "agent.h"

namespace scadagent::eda {
// Board geometry of a library entry for footprints placement "land", board Y up, mm:
//   {"name", "pads":[{"number","x","y","diameter","outline"?,"drill"?,"bottom"?}],
//    "holes":[{"x","y","diameter"}], "body":{"x","y","width","height"}, "height"?, "inBom"}
// Throws for copper that the board model cannot represent: custom and trapezoid pads, slots, pad
// offsets and unplated holes with a copper ring.
Json land(const Json& entry);
}  // namespace scadagent::eda
