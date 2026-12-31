#pragma once
#include "agent.h"

namespace scadagent::eda {
Json powerboard(const Json& args);
namespace power {
Json populate(double ledOhm);
Json simulate(const Json& design, double input, double loadMa);
Json enclosure(const Json& design, double lidHeight);
Json fabricate(const Json& design, bool includeFiles);
}  // namespace power
}  // namespace scadagent::eda
