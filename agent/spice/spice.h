#pragma once

#include "agent.h"
#include <filesystem>
#include <string>

namespace scadagent {
Json importSpice(const std::string& text);
Json netlist(const Json& args);
Json spice(const Json& circuit, const fs::path& executable, const fs::path& directory);
}  // namespace scadagent
