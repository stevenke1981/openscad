#pragma once

#include "../agent.h"

namespace scadagent {

Json solveSweep(const Json& deck, const fs::path& executable, const fs::path& directory);

}  // namespace scadagent
