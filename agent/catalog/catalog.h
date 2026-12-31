#pragma once

#include "agent.h"

namespace scadagent::eda {

// Versioned, inline component library operations for listing, editing and
// previewing an instance in an EDA project.
Json catalog(const Json& args);

}  // namespace scadagent::eda
