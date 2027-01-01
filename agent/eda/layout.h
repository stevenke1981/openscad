#pragma once

#include "agent.h"

#include <map>
#include <string>
#include <vector>

namespace scadagent::eda {

// Convert a normalized electronic design into the legacy board/assembly shape
// consumed by the existing placement, PCB, DRC and fabrication functions. `custom` lists the parts
// without an electrical model as reported by connectivity(). Parts that name a library component take
// their footprint from it, so "footprint" is optional in their placement.
Json layout(const Json& design, const Json& components, const Json& custom = Json::array());

// Net of every pad of a custom land, in pad order. `pins` maps pin numbers to nets. A pad without a pin
// gets an "NC_" net of its own, but the copper of one ring shares it. Adds "pin_without_pad" findings.
std::vector<std::string> landNets(const std::string& name,
                                  const std::map<std::string, std::string>& pins, const Json& land,
                                  Json& violations);

}  // namespace scadagent::eda
