#pragma once

#include "agent.h"
#include "pads/pads.h"

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace scadagent {
Json multilayer(const Json& board);

// Board geometry that the checks of single layer boards share with multilayer().

// Copper of one item as convex parts: one for a trace or a simple pad, one for each shape of a pad.
using CopperParts = std::vector<pads::Core>;
CopperParts copperParts(const pads::Outline& shape);
// Smallest copper to copper gap of two items. Negative or 0 if they touch.
double copperGap(const CopperParts& a, const CopperParts& b);
// Summed edges of the parts, the unit of the geometry workload limits.
std::size_t edgeCount(const CopperParts& copper);

// Plated hole of a pad. Throws if it breaks out of the copper.
std::optional<pads::Hole> platedHole(const Json& pad, const pads::Outline& shape);

// A pad on the net of an unplated hole whose copper holds the whole hole is a ring of that hole.
struct CopperRings {
  std::vector<std::vector<std::size_t>> around;  // for each board pad: indices of the holes it rings
  // Nets without anything to connect: their only copper is undrilled rings, and these are the rings of
  // one pad number of one part or of one hole. The hole does not join top and bottom, and need not.
  std::set<std::string> mechanical;
};
CopperRings copperRings(const Json& board, const std::vector<pads::Hole>& unplated);
}  // namespace scadagent
