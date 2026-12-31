#pragma once
#include "agent.h"

namespace scadagent {
Json drawingSchema();
Json drawing(const fs::path& mesh, const Json& options);
}  // namespace scadagent
