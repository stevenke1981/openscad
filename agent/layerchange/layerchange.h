#pragma once

#include "../agent.h"

namespace scadagent::eda {

// Preview or apply an atomic route split with a through via and a layer change.
Json layerchange(const Json& args);

}  // namespace scadagent::eda
