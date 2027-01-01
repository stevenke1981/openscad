#pragma once

#include "agent.h"

#include <set>
#include <string>

namespace scadagent::eda {
// Turns "put this component into the project" into ordinary ID-addressed changes:
//   {"action":"place", "project", "expectedRevision",
//    "component": <document> | "library": <existing id>, "id"?: library id for a new document,
//    "height"?, "model"?, "mesh"?, "part": {"id","sheet","name","type"?,"value"?,...},
//    "connect"?: {"<pin number>": "<net name>"},
//    "placement"?: {"id"?,"x","y","rotation"?,"side"?,"overhang"?}}
// `report` is the inspection of `design`. Existing nets are reused, other names become junctions.
Json placeChanges(const Json& design, const Json& report, const Json& request);
std::set<std::string> placeFields();
}  // namespace scadagent::eda
