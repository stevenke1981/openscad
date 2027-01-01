#include "electrical/electrical.h"
#include "agent.h"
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

Json analyze(const Json& args, const Json& report)
{
  const auto action = args.at("action").get<std::string>();
  Json circuit{{"components", report.at("components")}};
  if (action == "schematic") return schematic(circuit);
  if (report.at("erc").at("valid") != true || !report.at("violations").empty())
    throw std::invalid_argument("Resolve connectivity and ERC findings before analysis or export");
  for (const auto *key : {"step", "steps", "sweep", "uic"})
    if (args.contains(key)) circuit[key] = args.at(key);
  if (action == "netlist") return netlist(circuit);
  auto result = eda::mna(circuit);
  if (action == "solve") return result;
  Json options{{"result", std::move(result)}};
  if (args.contains("cursor")) options["cursor"] = args.at("cursor");
  auto data = eda::samples(options);
  if (action == "waveform") return waveform(data.at("plot"));
  return data;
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
  if (isAnalysis(action)) return analyze(args, report);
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
