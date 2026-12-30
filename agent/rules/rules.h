#pragma once
#include "agent.h"

namespace scadagent {
Json erc(const Json& circuit);
// Additional manufacturing checks on a structurally validated, expanded board.
Json designRules(const Json& board);
}  // namespace scadagent
