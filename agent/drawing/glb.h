#pragma once
#include <filesystem>
#include <string>
namespace scadagent::draft {
// Single flat-shaded display mesh centred at its bounding box. Units are metres.
std::string glb(const std::filesystem::path& stl, double substrateTop = 0);
}  // namespace scadagent::draft
