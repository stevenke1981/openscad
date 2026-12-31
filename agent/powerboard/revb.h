#pragma once
#include "agent.h"

namespace scadagent::eda::power::revb {
Json populate(double ohms);
void analyze(Json& design, double ambient);
Json assembly(const Json& design, double lid, double tolerance, bool step);
void plate(Json& files, const Json& board);
Json audit(const Json& design, const Json& manufacturing, const Json& files);
}  // namespace scadagent::eda::power::revb
