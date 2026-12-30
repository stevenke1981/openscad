#pragma once

#include "agent.h"

namespace scadagent {

Json runOpenSCAD(const fs::path& executable, const fs::path& source, const fs::path& output);
Json runNgspice(const fs::path& executable, const fs::path& source, const fs::path& output);

}  // namespace scadagent
