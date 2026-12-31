#pragma once
#include "../agent.h"
#include <array>
#include <vector>

namespace scadagent::eda::cpml {
struct Grid {
  std::size_t nx;
  std::size_t ny;
  std::size_t nz;
};
struct State {
  bool enabled = false;
  std::size_t cells = 0;
  std::array<std::vector<double>, 3> b;
  std::array<std::vector<double>, 3> c;
  std::array<std::vector<double>, 3> kappa;
  std::array<std::vector<double>, 12> psi;
  Json description;
};
State configure(const Json& args, Grid grid, double dxM, double dyM, double dzM, double dtS,
                double sourceHz, double backgroundEr);
double correct(State& state, std::size_t term, std::size_t axis, std::size_t cell, double derivative);
Json describe(const State& state);
}  // namespace scadagent::eda::cpml
