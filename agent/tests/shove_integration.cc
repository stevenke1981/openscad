#include "agent.h"
#include "../eda/project.h"
#include "../shove/shove.h"

#include <algorithm>
#include <cassert>
#include <fstream>

int main()
{
  using scadagent::Json;
  using scadagent::eda::execute;
  using scadagent::eda::shove;

  const auto examples = std::filesystem::path(__FILE__).parent_path().parent_path() / "examples";
  std::ifstream input(examples / "eda-create.json");
  assert(input.good());
  const Json create = Json::parse(input);
  const auto initial = execute(create);
  assert(initial.at("valid") == true);
  assert(initial.at("revision") == 0);

  const auto& originalTraces = initial.at("design").at("board").at("traces");
  const auto original =
    *std::ranges::find_if(originalTraces, [](const Json& trace) { return trace.at("id") == "t1"; });
  const auto originalGround =
    *std::ranges::find_if(originalTraces, [](const Json& trace) { return trace.at("id") == "t3"; });
  assert(original.at("points").front() == Json({3.73, 15}));
  assert(original.at("points").back() == Json({12, 15}));

  Json request{{"action", "preview"},
               {"project", initial.at("project")},
               {"expectedRevision", 0},
               {"id", "t2"},
               {"net", "mid"},
               {"width", 0.6},
               {"mode", "direct"},
               {"maxPush", 10},
               {"locked", Json::array({"t3"})},
               {"points", {{22, 15}, {22, 12}, {8, 12}, {8, 8}, {27, 8}, {27, 15}}}};

  const auto preview = shove(request);
  assert(preview.at("valid") == true);
  assert(preview.at("revision") == 0);
  assert(preview.at("pushed") == Json::array({"t1"}));
  assert(preview.at("changes").size() == 2);
  const auto& shovedTrace = preview.at("changes").at(1).at("after");
  assert(shovedTrace.at("id") == "t1");
  assert(shovedTrace.at("points").front() == original.at("points").front());
  assert(shovedTrace.at("points").back() == original.at("points").back());
  assert(shovedTrace.at("points") != original.at("points"));

  request["action"] = "apply";
  const auto applied = shove(request);
  assert(applied.at("valid") == true);
  assert(applied.at("revision") == 1);
  assert(applied.at("report").at("drc").at("valid") == true);

  const auto& finalTraces = applied.at("design").at("board").at("traces");
  const auto finalTrace =
    std::ranges::find_if(finalTraces, [](const Json& trace) { return trace.at("id") == "t1"; });
  assert(finalTrace != finalTraces.end());
  assert(finalTrace->at("points").front() == original.at("points").front());
  assert(finalTrace->at("points").back() == original.at("points").back());
  const auto finalGround =
    std::ranges::find_if(finalTraces, [](const Json& trace) { return trace.at("id") == "t3"; });
  assert(finalGround != finalTraces.end());
  assert(*finalGround == originalGround);
  assert(finalGround->at("points").front() == originalGround.at("points").front());
  assert(finalGround->at("points").back() == originalGround.at("points").back());

  const auto expanded = scadagent::pcb(applied.at("report").at("assembly")).at("expanded");
  const auto& pads = expanded.at("pads");
  const auto sourcePad =
    std::ranges::find_if(pads, [](const Json& pad) { return pad.at("name") == "V1.1"; });
  const auto resistorPad =
    std::ranges::find_if(pads, [](const Json& pad) { return pad.at("name") == "R1.1"; });
  assert(sourcePad != pads.end() && resistorPad != pads.end());
  assert((*finalTrace).at("points").front() == Json({sourcePad->at("x"), sourcePad->at("y")}));
  assert((*finalTrace).at("points").back() == Json({resistorPad->at("x"), resistorPad->at("y")}));
}
