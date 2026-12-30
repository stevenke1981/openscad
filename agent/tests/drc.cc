#include "agent.h"
#include "rules/rules.h"
#include <cassert>
#include <stdexcept>

int main()
{
  using scadagent::designRules;
  using scadagent::Json;
  auto board = Json::parse(R"({"width":10,"height":10,"rules":{"minAnnular":0.125},
    "traces":[{"net":"in","width":0.15,"points":[[1,1],[9,9]]}],
    "vias":[{"x":4,"y":4,"net":"out","drill":0.2,"diameter":0.45}]})");
  assert(designRules(board).at("valid") == true);
  board["rules"]["minAnnular"] = 0.13;
  assert(designRules(board).at("violations")[0].at("type") == "minAnnular");
  board["vias"][0]["diameter"] = 0.44;
  board["vias"][0]["drill"] = 0.19;
  board["traces"][0]["width"] = 0.1;
  board["traces"][0]["points"][0][0] = 0.1;
  assert(designRules(board).at("violations").size() == 5);
  board["pads"] = board["vias"];
  const auto found = designRules(board);
  assert(found.at("violations").dump().contains("minHoleGap"));
  board["rules"]["typo"] = 0;
  try {
    designRules(board);
    return 1;
  } catch (const std::invalid_argument&) {
    return 0;
  }
}
