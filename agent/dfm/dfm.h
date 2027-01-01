#pragma once
#include "agent.h"
namespace scadagent::eda {
Json fabricationBoard(const Json& args);
// The checks of drills, rings, mask, silk and edges alone: "issues", "checks", "holeCount", "rules".
// dfm adds the shared copper DRC and the Gerber check of the board.
Json dfmGeometry(const Json& board, const Json& args);
Json dfm(const Json& args);
}  // namespace scadagent::eda
