#include "../boardroute/boardroute.h"
#include "../eda/project.h"
#include "agent.h"

#include <cassert>
#include <cmath>
#include <exception>
#include <string>

namespace {
using scadagent::Json;

Json fixture(int width = 30, int height = 25)
{
  const Json design{
    {"sheets", Json::array({Json{{"id", "main"}}})},
    {"parts",
     Json::array(
       {Json{{"id", "ra"}, {"name", "R1"}, {"sheet", "main"}, {"type", "R"}, {"value", 1000}},
        Json{{"id", "rb"}, {"name", "R2"}, {"sheet", "main"}, {"type", "R"}, {"value", 1000}},
        Json{{"id", "rc"}, {"name", "R3"}, {"sheet", "main"}, {"type", "R"}, {"value", 1000}},
        Json{{"id", "rd"}, {"name", "R4"}, {"sheet", "main"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({Json{{"id", "route"}, {"name", "route"}, {"sheet", "main"}},
                               Json{{"id", "barrier"}, {"name", "barrier"}, {"sheet", "main"}},
                               Json{{"id", "spare"}, {"name", "0"}, {"sheet", "main"}},
                               Json{{"id", "second"}, {"name", "signal"}, {"sheet", "main"}}})},
    {"wires",
     Json::array(
       {Json{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:ra.1"}, {"to", "junction:route"}},
        Json{{"id", "w2"}, {"sheet", "main"}, {"from", "pin:rb.1"}, {"to", "junction:route"}},
        Json{{"id", "w3"}, {"sheet", "main"}, {"from", "pin:ra.2"}, {"to", "junction:barrier"}},
        Json{{"id", "w4"}, {"sheet", "main"}, {"from", "pin:rb.2"}, {"to", "junction:spare"}},
        Json{{"id", "w5"}, {"sheet", "main"}, {"from", "pin:rc.1"}, {"to", "junction:second"}},
        Json{{"id", "w6"}, {"sheet", "main"}, {"from", "pin:rd.1"}, {"to", "junction:second"}},
        Json{{"id", "w7"}, {"sheet", "main"}, {"from", "pin:rc.2"}, {"to", "junction:spare"}},
        Json{{"id", "w8"}, {"sheet", "main"}, {"from", "pin:rd.2"}, {"to", "junction:spare"}}})},
    {"board",
     {{"width", width},
      {"height", height},
      {"thickness", 1.6},
      {"clearance", 0.4},
      {"layers", 4},
      {"placements",
       Json::array(
         {Json{{"id", "p1"}, {"part", "ra"}, {"footprint", "CHIP_0805"}, {"x", 6}, {"y", 12}},
          Json{{"id", "p2"}, {"part", "rb"}, {"footprint", "CHIP_0805"}, {"x", 24}, {"y", 12}},
          Json{{"id", "p3"}, {"part", "rc"}, {"footprint", "CHIP_0805"}, {"x", 6}, {"y", 22}},
          Json{{"id", "p4"}, {"part", "rd"}, {"footprint", "CHIP_0805"}, {"x", 24}, {"y", 22}}})},
      {"traces",
       Json::array({Json{{"id", "wall"},
                         {"net", "barrier"},
                         {"width", 0.6},
                         {"layer", 1},
                         {"points", Json::array({Json::array({7, 12}), Json::array({15, 12}),
                                                 Json::array({15, 1}), Json::array({15, 24})})}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "boardroute-test"}, {"design", design}})
    .at("project");
}

Json request(const Json& project, const std::string& action = "preview")
{
  return {{"action", action}, {"project", project}, {"expectedRevision", 0},
          {"grid", 1.0},      {"width", 0.6},       {"viaCost", 5.0}};
}

template <typename Function>
bool rejects(Function&& function)
{
  try {
    function();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}
}  // namespace

int main()
{
  using scadagent::eda::boardroute;
  auto project = fixture();
  const auto preview = boardroute(request(project));
  assert(preview.at("valid") == true);
  assert(preview.at("project") == project);
  assert(preview.at("traces").size() >= 4);
  assert(preview.at("vias").size() >= 4);
  assert(preview.at("changes").size() == preview.at("traces").size() + preview.at("vias").size());
  assert(preview.at("metadata").at("nets").is_array());

  // Two routes start on surface pads behind the wall, so a via on the pad is the cheapest way down.
  const auto inspected = scadagent::eda::execute({{"action", "inspect"}, {"project", project}});
  const auto assembly = inspected.at("report").at("assembly");
  const auto inPad = [&](const Json& result) {
    int count = 0;
    const auto board = scadagent::pcb(assembly).at("expanded");
    for (const auto& via : result.at("vias"))
      for (const auto& pad : board.at("pads"))
        if (pad.value("drill", 0.0) == 0 && pad.at("net") == via.at("net") &&
            std::hypot(pad.at("x").get<double>() - via.at("x").get<double>(),
                       pad.at("y").get<double>() - via.at("y").get<double>()) < 0.6)
          ++count;
    return count;
  };
  assert(inPad(preview) > 0);
  auto clear = request(project);
  clear["viaInPad"] = false;
  const auto off = boardroute(clear);
  assert(off.at("valid") == true && off.at("vias").size() >= 4 && inPad(off) == 0);
  clear["viaInPad"] = 1;
  assert(rejects([&] { (void)boardroute(clear); }));

  // A fine grid on a larger board, and one that is too fine.
  auto fine = request(fixture(60, 50));
  fine["grid"] = 0.15;
  assert(boardroute(fine).at("valid") == true);
  fine["grid"] = 0.1;
  fine["project"] = fixture(90, 80);
  std::string message;
  try {
    (void)boardroute(fine);
  } catch (const std::exception& error) {
    message = error.what();
  }
  assert(message.find("grid exceeds") != std::string::npos);

  auto applyRequest = request(project, "apply");
  const auto applied = boardroute(applyRequest);
  assert(applied.at("revision") == 1);
  assert(applied.at("valid") == true);
  assert(applied.at("design").at("board").at("vias").size() == preview.at("vias").size());
  assert(applied.at("design").at("board").at("traces").size() == preview.at("traces").size() + 1);

  auto stale = request(project, "apply");
  stale["expectedRevision"] = 1;
  assert(rejects([&] { (void)boardroute(stale); }));

  auto blocked = request(project);
  blocked["layers"] = Json::array({1});
  assert(rejects([&] { (void)boardroute(blocked); }));
  blocked = request(project);
  blocked["layers"] = Json::array({4294967297LL});
  assert(rejects([&] { (void)boardroute(blocked); }));
  blocked = request(project);
  blocked["viaCost"] = -1.0;
  assert(rejects([&] { (void)boardroute(blocked); }));
  return 0;
}
