#pragma once

#include "../agent.h"

namespace scadagent::eda {

Json bsim(const Json& args, const std::filesystem::path& ngspice, const std::filesystem::path& scratch);

}  // namespace scadagent::eda
