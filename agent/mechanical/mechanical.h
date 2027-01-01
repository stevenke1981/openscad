#pragma once

#include "../agent.h"

namespace scadagent::eda {
Json mechanical(const Json& args);
// The check for a board whose placements are resolved (report.assembly of eda inspect). `options` takes
// the fields of the mechanical command except action and project.
Json mechanicalBoard(const Json& board, const Json& options);
}  // namespace scadagent::eda
