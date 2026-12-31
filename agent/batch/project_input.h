#pragma once
#include "agent.h"
#include <string>
namespace scadagent {
std::string projectBytes(const Session& session, const Json& path);
Json parseProject(const std::string& bytes);
}  // namespace scadagent
