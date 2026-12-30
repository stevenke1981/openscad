#pragma once

#include "../agent.h"

#include <string>

namespace scadagent {
Json vendorModels(const Json& args);
Json vendorModel(const std::string& id);
Json parseVendor(const std::string& card);
}  // namespace scadagent
