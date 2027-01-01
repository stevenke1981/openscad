#pragma once

#include "../agent.h"
#include "../pads/pads.h"

#include <string>
#include <vector>

namespace scadagent {
Json multilayerFiles(const Json& board);

// Excellon file of round holes and G85 slots. Positions and slot ends are rounded to the 0.0001 mm
// grid of the format, at most 0.00005 mm per coordinate, so that parts at any angle can be drilled.
// Tool diameters must already lie on that grid.
std::string excellon(const std::vector<pads::Hole>& holes);

// Refuses a plated hole that is not inside the copper of its pad.
void requireRing(const pads::Outline& outline, const pads::Hole& hole, const std::string& name);
}  // namespace scadagent
