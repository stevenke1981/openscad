#pragma once
#include "agent.h"

namespace scadagent {
Json evaluateBatch(Session& session, const Json& requests);
}  // namespace scadagent
