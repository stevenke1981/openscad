#pragma once
#include "../agent.h"
#include <vector>

namespace scadagent::eda::absorber {
struct Grid {
  std::size_t nx;
  std::size_t ny;
  std::size_t nz;
};
struct Boundary {
  bool absorbing = false;
  std::size_t thicknessCells = 0;
  std::size_t order = 3;
  double targetReflection = 0.01;
  double sigmaMaxSm = 0.0;
  double backgroundEr = 1.0;
};
Boundary configure(const Json& args, Grid grid, double dxM, double dyM, double dzM, double backgroundEr);
void apply(const Boundary& boundary, Grid grid, double dxM, double dyM, double dzM,
           const std::vector<double>& er, std::vector<double>& sigmaSm);
Json describe(const Boundary& boundary);
}  // namespace scadagent::eda::absorber
