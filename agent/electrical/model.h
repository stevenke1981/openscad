#pragma once

#include "agent.h"
#include "spice/spice.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

// Electrical models of custom parts.
//
//   "library": [{"id", "component", "height"?, "mesh"?,
//     "model"?: {"spice": "<text with .SUBCKT ..>", "name"?: "SUBCKT_NAME",
//                "pins"?: {"<pin number>": "<port name>"}, "params"?: {"NAME": number}}}]
//
// Every port of the subcircuit needs exactly one component pin. Pins that are not listed carry no
// current. "name", "pins" and "params" may be left out when the symbol of the component has the fields
// that KiCad writes for Sim.Device SUBCKT: Sim.Name, Sim.Pins "1=IN 2=OUT" and Sim.Params
// "gain=2 r = 1k". "model" wins over the fields: name and pins replace them, params replace them name by
// name. The name may also be left out if the text has one .SUBCKT only. Sim.Library names a file and is
// never read.
namespace scadagent::electrical {

// {"spice","name"?,"pins","params"?} of a library entry with the symbol fields filled in. Checks the
// form of the values only, checkModel also checks them against the subcircuit.
Json resolveModel(const Json& entry);

// Parses the text, maps the pins and expands the subcircuit once. Throws std::invalid_argument that
// names the library id. The component of the entry must be valid.
void checkModel(const Json& entry);

// The parts of a design that have a model and take part in the simulation, as one flat circuit.
struct Modelled {
  Json parts = Json::array();  // {"name","library","subckt","pins":{number:port},"unmodelled":[number]}
  // eda::mna components. Ports are replaced by the nets of the design, internal names are
  // "<part>.<name>" in lower case, which no name of a design can be.
  Json elements = Json::array();
  Json exported = Json::array();  // the same for the netlist: devices with their .MODEL, no parasitics
  // {"part","model","parameters"?,"fixedCapacitance"?}: .MODEL parameters that the solver does not use,
  // and capacitances that it takes at zero bias. The netlist keeps both for ngspice.
  Json ignored = Json::array();
  Json erc = Json::array();     // the "modelled" input of erc()
  Json others = Json::array();  // items of report.custom without a simulated model
  // Element terminals behind every mapped pin, by "<part>.<pin number>".
  std::map<std::string, std::vector<std::pair<std::string, std::size_t>>> pins;

  bool empty() const { return parts.empty(); }
};
// `custom` is report.custom of the connectivity check. Parts with excludeFromSim are not flattened.
Modelled flattenModels(const Json& design, const Json& custom);

// Keeps voltages of nets and currents of parts of the design only. The current of pin n of the
// modelled part U is "u.n", positive from the net into the part.
void userView(Json& result, const Modelled& models);

// ngspice element and .MODEL lines of the flattened parts.
SpiceLines spiceLines(const Modelled& models);

}  // namespace scadagent::electrical
