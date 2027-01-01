#pragma once

#include "agent.h"

#include <string>
#include <vector>

// Components of the component editor inside an EDA design.
//
//   "library": [{"id", "component": <openscad.component/1 document>, "height"?: mm above the board,
//                "model"?: SPICE subcircuit (electrical/model.h), "mesh"?: 3D body}]
//   "parts":   [{..., "type":"U", "component":"<library id>", "value"?: text, "noConnect"?: ["3"],
//                "excludeFromSim"?: bool}]
//
// Type U has one wire endpoint "pin:<part>.<pin number>" per pin number. It takes part in the
// simulation if the library entry has a model. Parts of type R, L, C, V or I may name a component with
// exactly the pins 1 and 2. They keep their own value and take symbol and footprint from the component.
namespace scadagent::electrical {

// Structure, document checks and references. Throws std::invalid_argument.
void checkLibrary(const Json& design);

// Structure of the 3D body of an entry.
void checkMesh(const Json& mesh, const std::string& id);

// Library entry by id. Throws if the design has none.
const Json& libraryEntry(const Json& design, const std::string& id);

struct Pin {
  std::string number, name, type;
};
// One entry per pin number in document order. Pins sharing a number are one connection.
std::vector<Pin> componentPins(const Json& component);

}  // namespace scadagent::electrical
