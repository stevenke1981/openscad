#pragma once

#include "agent.h"
#include <filesystem>
#include <string>
#include <vector>

namespace scadagent {
Json importSpice(const std::string& text);
// Element and .MODEL lines of parts that the caller flattened from subcircuits. They are written from
// parsed names and numbers only, never from request text, because the deck goes to ngspice.
struct SpiceLines {
  std::vector<std::string> models{}, elements{};
  std::vector<std::string> nodes{};  // nets of the design that the elements use
  bool ground = false;               // an element uses node 0
};
Json netlist(const Json& args, const SpiceLines& extra = {});
Json spice(const Json& circuit, const fs::path& executable, const fs::path& directory);
}  // namespace scadagent
