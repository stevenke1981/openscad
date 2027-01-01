#pragma once

#include "../agent.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

// Parser and flattener of SPICE .SUBCKT text. Pure values: no files and no simulator, so the
// electrical library can use it without the transient solver. Names are case-insensitive.
namespace scadagent::eda {

struct SpiceModel {
  std::string name;
  std::string type;
  std::map<std::string, double> values;
};

struct SpiceDefinition {
  std::string name;               // upper case
  std::vector<std::string> pins;  // upper case, in declaration order
  std::map<std::string, double> defaults;
  std::vector<std::pair<std::string, std::string>> locals;
  std::vector<std::string> lines;
  std::map<std::string, SpiceModel> models;
};

struct SpiceDeck {
  std::map<std::string, SpiceDefinition> definitions;
  std::map<std::string, SpiceModel> models;
  std::map<std::string, double> params;
};

// Throws std::invalid_argument. .INCLUDE, .LIB and top-level elements are refused.
SpiceDeck parseSubcircuits(const std::string& source);

// {"subcircuits": [...], "models": [...]}
Json inspectSubcircuits(const SpiceDeck& deck);

// Appends the elements of `name` and of its nested X calls to `output` as JSON components of type
// R, C, L, V, I, E, G, F, H, D, Q or M. `pins` are the nodes of the ports in declaration order and are
// used as given. Internal names are lower case, the instance and local names joined by `separator`.
// Node 0 stays 0. With another separator than "__" a node "gnd" that is no port is ground, as in
// ngspice, and local names may not contain the separator.
void flattenSubcircuit(const SpiceDeck& deck, const std::string& name, const std::string& instance,
                       const std::vector<std::string>& pins, const std::map<std::string, double>& params,
                       Json& output, Json& assumptions, const std::string& separator = "__");

}  // namespace scadagent::eda
