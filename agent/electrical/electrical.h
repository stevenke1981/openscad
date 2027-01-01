#pragma once

#include "agent.h"

#include <functional>
#include <set>
#include <string>

// Electrical half of OpenSCAD::EDA with the same JSON request and result values. Needs no board,
// geometry, renderer, simulator or Qt. OpenSCAD::EDA calls these functions, so both targets share
// one implementation of the project journal, connectivity, ERC and analysis.
namespace scadagent::electrical {

using Inspector = std::function<Json(const Json&)>;

// create, inspect, preview, apply, undo, redo, schematic, netlist, solve, csv, waveform.
// The request fields and project format equal scadagent::eda::execute. A design with a board can be
// read and analysed, and inspect then reports "boardChecked": false. Changes to such a design throw,
// because only OpenSCAD::EDA can check the copper.
Json execute(const Json& request);

// Building blocks used by OpenSCAD::EDA.
Json project(const Json& request, const Inspector& inspector);  // journal and edits
Json inspect(const Json& design);                               // connectivity and ERC, board ignored
// schematic to waveform. Parts of type U whose library entry has a model are flattened into the
// circuit and listed as "modelled" (see electrical/model.h). The others need excludeFromSim and are
// listed as "excluded".
Json analyze(const Json& request, const Json& design, const Json& report);
bool isAnalysis(const std::string& action);
std::set<std::string> requestFields(const std::string& action);  // empty for unknown actions

}  // namespace scadagent::electrical
