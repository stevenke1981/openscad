#pragma once

#include "agent.h"

#include <string>

namespace scadagent::custom_symbol {
struct Drawing {
  std::string svg;
  int width = 0, height = 0;
};
// One block per unit of a component editor symbol, with net names at the pins. `part` has name,
// value, pins [{number, net, noConnect}] and symbol. The drawing starts at (0, top).
Drawing draw(const Json& part, int top);

// The symbol for interactive views, in editor layout units (4 per mm) with Y down. Units stand side by
// side: {"strokes":[[[x,y],...],...], "pins":[{"number","name","x","y","bodyX","bodyY"}],
// "left","top","right","bottom"}.
Json lines(const Json& symbol);
}  // namespace scadagent::custom_symbol
