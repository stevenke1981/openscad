#pragma once
#include "agent.h"

namespace scadagent {
bool repeatableAnalysis(const Json& item);
Json evaluateBatch(Session& session, const Json& requests);
}  // namespace scadagent
