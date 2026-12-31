#pragma once
#include "agent.h"
namespace scadagent::eda {
// One entry per retained trapezoid for multi-layer connectivity.
Json zoneTiles(const Json& args, const Json& reservations);
Json zones(const Json& args);
}  // namespace scadagent::eda
