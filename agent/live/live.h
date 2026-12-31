#pragma once
#include "agent.h"

namespace scadagent::live {
// Single workspace document. The first read persists a demo unless init supplied a project.
Json execute(const fs::path& root, const Json& args);
Json scope(const fs::path& root, const Json& args);
Json snapshot(const fs::path& root);
}  // namespace scadagent::live
