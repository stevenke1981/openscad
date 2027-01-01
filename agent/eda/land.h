#pragma once

#include "agent.h"

namespace scadagent::eda {
// Board geometry of a library entry for footprints placement "land", board Y up, mm:
//   {"name", "pads":[{"number","x","y","diameter","outline"?,"drill"?,"oblong"?,"bottom"?,"ring"?}],
//    "holes":[{"x","y","diameter","oblong"?,"number"?}], "body":{"x","y","width","height"},
//    "height"?, "mesh"?, "inBom"}
// "outline" is the four numbers of pads.h where they are exact, else its convex shapes. "drill" is the
// hole diameter or the width of a slot. Copper offset from a hole keeps the pad at the hole, without a
// hole the pad moves to the copper. An unplated hole inside copper gets its number and two "ring" pads.
// Curved copper is approximated outward by at most 5 um. Throws for copper that the board model cannot
// represent: padstacks, self crossing outlines, pads of more than 256 shapes, unplated holes that the
// copper only partly surrounds and more than 512 pads.
Json land(const Json& entry);
}  // namespace scadagent::eda
