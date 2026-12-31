#pragma once
#include "agent.h"
#include <string>
namespace scadagent {
const Json& commandSchema(const Session& session, const std::string& name);
const Json& catalogSchemas(const Session& session);
}  // namespace scadagent
