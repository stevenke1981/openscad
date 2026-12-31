#include "filterboard/filterboard.h"
#include "agent.h"
#include "cam/cam.h"
#include "multilayer/multilayer.h"
#include <cassert>
#include <cmath>
#include <stdexcept>

int main()
{
  using scadagent::Json;
  using scadagent::eda::filterboard;
  const auto result = filterboard(Json::object());
  const auto& board = result.at("board");
  assert(result.at("valid") == true && scadagent::multilayer(board).at("valid") == true);
  assert(board.at("pads").size() == 8 && board.at("traces").size() == 3);
  assert(result.at("files").size() == 10);
  assert(std::abs(result.at("cutoffHz").get<double>() - 1591.54943092) < 1e-6);
  assert(std::abs(result.at("voltageAtCutoff").at("phase").get<double>() + 45) < 1e-6);
  const auto slow = filterboard({{"resistanceOhm", 2000}});
  assert(std::abs(2 * slow.at("cutoffHz").get<double>() - result.at("cutoffHz").get<double>()) < 1e-8);
  for (const auto& [key, data] : result.at("files").items()) {
    if (!key.ends_with(".gbr")) continue;
    const auto read = scadagent::eda::cam({{"gerber", data}});
    assert(read.at("valid") == true);
    if (key.ends_with("_Cu.gbr")) assert(read.at("artwork").at("flashes").size() == 8);
  }
  for (const auto& pad : board.at("pads")) {
    bool seen = false;
    for (const auto& track : board.at("traces")) {
      for (const auto& xy : track.at("points"))
        if (xy.at(0) == pad.at("x") && xy.at(1) == pad.at("y")) {
          assert(pad.at("net") == track.at("net"));
          seen = true;
        }
    }
    assert(seen);
  }
  bool rejected = false;
  try {
    (void)filterboard({{"capacitanceNf", 0}});
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  assert(rejected);
}
