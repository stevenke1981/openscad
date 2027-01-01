#pragma once
#include "agent.h"
namespace scadagent::eda {
// The fill without the Gerber layer.
Json zoneRegions(const Json& args, const Json& reservations);
// One entry per retained trapezoid for multi-layer connectivity.
Json zoneTiles(const Json& args, const Json& reservations);
Json zones(const Json& args);
}  // namespace scadagent::eda
