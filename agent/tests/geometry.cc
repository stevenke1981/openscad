#include "agent.h"

#include <cassert>
#include <cmath>

using scadagent::Point;

int main()
{
  assert(scadagent::geometryBackend() == "native" || scadagent::geometryBackend() == "OCCT23Geometry");

  assert(scadagent::segmentDistance({0, 0}, {1, 0}, {0, 2}, {1, 2}) == 2.0);
  assert(scadagent::segmentDistance({0, 0}, {2, 0}, {1, 1}, {1, 3}) == 1.0);
  assert(scadagent::segmentDistance({0, 0}, {2, 2}, {0, 2}, {2, 0}) == 0.0);
  assert(scadagent::segmentDistance({0, 0}, {1, 0}, {1, 0}, {1, 1}) == 0.0);
  assert(scadagent::segmentDistance({0, 0}, {3, 0}, {1, 0}, {2, 0}) == 0.0);

  assert(scadagent::segmentDistance({2, 3}, {2, 3}, {0, 0}, {4, 0}) == 3.0);
  assert(scadagent::segmentDistance({2, 3}, {2, 3}, {2, 3}, {2, 3}) == 0.0);
  const double point_to_point = scadagent::segmentDistance({0, 0}, {0, 0}, {3, 4}, {3, 4});
  assert(std::abs(point_to_point - 5.0) < 1e-12);
  assert(scadagent::segmentDistance({-2, 1}, {-2, 1}, {0, 0}, {4, 0}) == std::sqrt(5.0));
}
