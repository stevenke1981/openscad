#pragma once
#include <map>
#include <string>
namespace scadagent::eda {
// Return the length unit used for L/W/P coefficients. Bin limits always use SI.
std::string applyBinning(std::map<std::string, double>& params, double width, double length);
}  // namespace scadagent::eda
