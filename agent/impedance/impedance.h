#pragma once
#include "agent.h"

namespace scadagent::eda {
Json impedance(const Json& args);
// Require one estimate per routed layer, using the actual width and edge gap.
Json checkPairImpedance(const Json& args);
}  // namespace scadagent::eda
