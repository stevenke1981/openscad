#include "electrical/electrical.h"
#include "agent.h"

#include <cassert>
#include <cmath>
#include <exception>
#include <fstream>
#include <string>

namespace {
using scadagent::Json;
using scadagent::electrical::execute;

bool rejects(const Json& request, const std::string& reason)
{
  try {
    execute(request);
  } catch (const std::exception& error) {
    return std::string(error.what()).find(reason) != std::string::npos;
  }
  return false;
}

double mid(const Json& result)
{
  return result.at("samples").at(0).at("voltages").at("mid").get<double>();
}
}  // namespace

int main()
{
  std::ifstream input(DIVIDER_EXAMPLE);
  auto create = Json::parse(input);

  // The P1 divider has a board. Reading works and says that the copper was not checked.
  const auto full = execute(create);
  assert(full.at("valid") == true && full.at("report").at("boardChecked") == false);
  assert(!full.at("report").contains("drc") && !full.at("report").contains("assembly"));
  assert(full.at("report").at("nets").size() == 3);
  const auto solved = execute({{"action", "solve"}, {"project", full.at("project")}});
  assert(std::abs(mid(solved) - 2.5) < 1e-12);
  assert(std::abs(solved.at("samples")[0].at("currents").at("v1").get<double>() + 0.0025) < 1e-12);

  const Json change{{{"collection", "parts"},
                     {"id", "lower"},
                     {"after",
                      {{"id", "lower"}, {"sheet", "main"}, {"name", "R2"}, {"type", "R"}, {"value", 2000}}}}};
  for (const auto *action : {"preview", "apply"})
    assert(rejects({{"action", action},
                    {"project", full.at("project")},
                    {"expectedRevision", 0},
                    {"changes", change}},
                   "OpenSCAD::EDA"));

  // Without a board the same journal supports editing, undo and redo.
  create.at("design").erase("board");
  create.at("design").erase("netClasses");
  const auto base = execute(create);
  assert(base.at("valid") == true && !base.at("report").contains("boardChecked"));
  const Json edit{{"action", "apply"},
                  {"project", base.at("project")},
                  {"expectedRevision", 0},
                  {"changes", change}};
  const auto next = execute(edit);
  assert(next.at("revision") == 1 && next.at("previous").at("valid") == true);
  assert(std::abs(mid(execute({{"action", "solve"}, {"project", next.at("project")}})) - 10.0 / 3) < 1e-12);
  auto stale = edit;
  stale["expectedRevision"] = 3;
  assert(rejects(stale, "Stale"));
  const auto undo = execute({{"action", "undo"}, {"project", next.at("project")}, {"expectedRevision", 1}});
  assert(std::abs(mid(execute({{"action", "solve"}, {"project", undo.at("project")}})) - 2.5) < 1e-12);

  const Json sweep{{"type", "dc"}, {"source", "V1"}, {"start", 0}, {"stop", 5}, {"step", 0.5}};
  const auto csv = execute(
    {{"action", "csv"}, {"project", base.at("project")}, {"sweep", sweep}, {"cursor", 1.5}});
  assert(csv.at("samples").size() == 11);
  assert(std::abs(csv.at("cursor").at("readings").at("v(mid)").at("value").get<double>() - 0.75) < 1e-12);
  assert(execute({{"action", "netlist"}, {"project", base.at("project")}}).dump().find(".op") !=
         std::string::npos);
  assert(execute({{"action", "schematic"}, {"project", base.at("project")}}).dump().find("<svg") !=
         std::string::npos);

  // An open circuit is reported by inspect and refused by every analysis.
  auto open = create;
  open.at("design").at("wires").erase(5);
  const auto broken = execute(open);
  assert(broken.at("valid") == false);
  for (const auto *action : {"solve", "netlist", "csv", "waveform"})
    assert(rejects({{"action", action}, {"project", broken.at("project")}}, "Resolve connectivity"));

  for (const auto *action : {"pcb", "manufacture", "case", "fit", "unknown"})
    assert(rejects({{"action", action}, {"project", base.at("project")}}, "Unknown electrical action"));
  assert(rejects({{"action", "inspect"}, {"project", base.at("project")}, {"housing", 1}}, "Unexpected field"));
  return 0;
}
