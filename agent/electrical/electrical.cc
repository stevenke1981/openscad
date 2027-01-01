#include "electrical/electrical.h"
#include "agent.h"
#include "electrical/library.h"
#include "rules/rules.h"
#include "eda/mna.h"
#include "eda/samples.h"
#include "schematic/schematic.h"
#include "spice/spice.h"
#include "waveform/waveform.h"

#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace scadagent::electrical {

bool isAnalysis(const std::string& action)
{
  return action == "schematic" || action == "netlist" || action == "solve" || action == "csv" ||
         action == "waveform";
}

std::set<std::string> requestFields(const std::string& action)
{
  if (action == "create") return {"action", "id", "design"};
  if (action == "inspect" || action == "schematic") return {"action", "project"};
  if (action == "preview" || action == "apply")
    return {"action", "project", "changes", "expectedRevision"};
  if (action == "undo" || action == "redo") return {"action", "project", "expectedRevision"};
  if (action == "netlist" || action == "solve" || action == "waveform")
    return {"action", "project", "step", "steps", "sweep", "uic"};
  if (action == "csv") return {"action", "project", "step", "steps", "sweep", "uic", "cursor"};
  return {};
}

namespace {
// The modelled rest of the circuit must be complete without the parts left out.
Json withoutModel(const Json& report)
{
  Json excluded = Json::array();
  if (!report.contains("custom")) return excluded;
  std::string missing;
  for (const auto& part : report.at("custom")) {
    const auto name = part.at("name").get<std::string>();
    if (part.at("excludeFromSim") == true) excluded.push_back(name);
    else missing += (missing.empty() ? "" : ", ") + name;
  }
  if (!missing.empty())
    throw std::invalid_argument("No simulation model for " + missing +
                                ". Set excludeFromSim on the part to analyse the rest of the circuit");
  if (report.at("components").empty())
    throw std::invalid_argument("The design has no part with a simulation model");
  const auto rest = erc({{"components", report.at("components")}});
  if (rest.at("valid") != true)
    throw std::invalid_argument(
      "The circuit is incomplete without the parts excluded from simulation: " +
      rest.at("violations").dump());
  return excluded;
}
}  // namespace

Json analyze(const Json& args, const Json& design, const Json& report)
{
  const auto action = args.at("action").get<std::string>();
  Json circuit{{"components", report.at("components")}};
  if (action == "schematic") {
    if (report.contains("custom")) {
      circuit["custom"] = report.at("custom");
      for (auto& part : circuit.at("custom"))
        part["symbol"] =
          libraryEntry(design, part.at("component").get<std::string>()).at("component").at("symbol");
    }
    return schematic(circuit);
  }
  if (report.at("erc").at("valid") != true || !report.at("violations").empty())
    throw std::invalid_argument("Resolve connectivity and ERC findings before analysis or export");
  for (const auto *key : {"step", "steps", "sweep", "uic"})
    if (args.contains(key)) circuit[key] = args.at(key);
  const auto excluded = withoutModel(report);
  const auto noted = [&](Json result) {
    if (!excluded.empty()) result["excluded"] = excluded;
    return result;
  };
  if (action == "netlist") return noted(netlist(circuit));
  auto result = eda::mna(circuit);
  if (action == "solve") return noted(std::move(result));
  Json options{{"result", std::move(result)}};
  if (args.contains("cursor")) options["cursor"] = args.at("cursor");
  auto data = eda::samples(options);
  if (action == "waveform") return noted(waveform(data.at("plot")));
  return noted(std::move(data));
}

Json execute(const Json& args)
{
  const auto action = args.at("action").get<std::string>();
  const auto allowed = requestFields(action);
  if (allowed.empty())
    throw std::invalid_argument("Unknown electrical action: " + action +
                                ". Use OpenSCAD::EDA for board, case and manufacturing");
  for (const auto& [key, value] : args.items())
    if (!allowed.contains(key))
      throw std::invalid_argument(
        std::string("Unexpected field for ").append(action).append(": ").append(key));

  auto state = project(args, inspect);
  const bool board = state.at("design").contains("board");
  if (board && (action == "preview" || action == "apply" || action == "undo" || action == "redo"))
    throw std::invalid_argument("This design has a board. Edit it with OpenSCAD::EDA to check the PCB");
  auto report = inspect(state.at("design"));
  if (isAnalysis(action)) return analyze(args, state.at("design"), report);
  const bool valid = report.at("valid").get<bool>();
  if (!valid && action == "apply")
    throw std::invalid_argument("Edit rejected by connectivity/ERC. Preview for findings");
  if (board) report["boardChecked"] = false;
  state["valid"] = valid;
  state["report"] = std::move(report);
  state["revision"] = state.at("project").at("revision");
  return state;
}

}  // namespace scadagent::electrical
