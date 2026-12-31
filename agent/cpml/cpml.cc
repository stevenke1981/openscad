#include "cpml.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace scadagent::eda::cpml {
namespace {
constexpr double c0 = 299792458.0;
constexpr double eps0 = 8.8541878128e-12;
double number(const Json& object, const char *key, double fallback)
{
  if (!object.contains(key)) return fallback;
  if (!object.at(key).is_number()) throw std::invalid_argument(std::string(key) + " must be numeric");
  const double value = object.at(key).get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument(std::string(key) + " must be finite");
  return value;
}
std::size_t integer(const Json& object, const char *key, std::size_t fallback)
{
  if (!object.contains(key)) return fallback;
  const Json& value = object.at(key);
  if ((!value.is_number_integer() && !value.is_number_unsigned()) || value.get<long long>() < 0)
    throw std::invalid_argument(std::string(key) + " must be a nonnegative integer");
  return value.get<std::size_t>();
}
}  // namespace

State configure(const Json& args, Grid grid, double dx, double dy, double dz, double dt, double sourceHz,
                double backgroundEr)
{
  State result;
  if (grid.nx == 0 || grid.ny == 0 || grid.nz == 0 ||
      grid.nx > std::numeric_limits<std::size_t>::max() / grid.ny ||
      grid.nx * grid.ny > std::numeric_limits<std::size_t>::max() / grid.nz)
    throw std::invalid_argument("CPML grid dimensions overflow");
  result.cells = grid.nx * grid.ny * grid.nz;
  const Json input = args.value("boundary", Json{{"type", "pec"}});
  if (!input.is_object()) throw std::invalid_argument("boundary must be an object");
  const std::string type = input.value("type", std::string("pec"));
  if (type == "pec" || type == "gradedLoss") {
    result.description = Json{{"type", type}};
    return result;
  }
  if (type != "cpml") throw std::invalid_argument("boundary.type must be pec, gradedLoss, or cpml");
  result.enabled = true;
  const std::size_t thickness = integer(input, "thicknessCells", 6);
  const std::size_t order = integer(input, "order", 3);
  const double reflection = number(input, "targetReflection", 1e-5);
  const double kappaMax = number(input, "kappaMax", 5.0);
  if (thickness < 3 || thickness >= (std::min({grid.nx, grid.ny, grid.nz}) + 2) / 3)
    throw std::invalid_argument(
      "CPML thicknessCells must be >=3 and less than one third of the smallest dimension");
  if (order < 2 || order > 6) throw std::invalid_argument("CPML order must be in [2,6]");
  if (!(reflection >= 1e-8 && reflection <= 0.1))
    throw std::invalid_argument("CPML targetReflection must be in [1e-8,0.1]");
  if (!(kappaMax >= 1.0 && kappaMax <= 20.0))
    throw std::invalid_argument("CPML kappaMax must be in [1,20]");
  if (!(dx > 0 && dy > 0 && dz > 0 && dt > 0 && sourceHz > 0 && backgroundEr >= 1) ||
      !std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) || !std::isfinite(dt) ||
      !std::isfinite(sourceHz) || !std::isfinite(backgroundEr))
    throw std::invalid_argument(
      "CPML requires finite positive grid, timestep, frequency and permittivity");
  const double depth = static_cast<double>(thickness) * std::min({dx, dy, dz});
  const double sigmaMax = -(static_cast<double>(order) + 1.0) * std::log(reflection) * eps0 * c0 /
                          (2.0 * depth * std::sqrt(backgroundEr));
  const double alphaMax = 0.05 * 2.0 * std::numbers::pi * sourceHz * eps0;
  const std::array<double, 3> spacing{dx, dy, dz};
  const std::array<std::size_t, 3> dims{grid.nx, grid.ny, grid.nz};
  for (std::size_t axis = 0; axis < 3; ++axis) {
    result.b[axis].assign(result.cells, 1.0);
    result.c[axis].assign(result.cells, 0.0);
    result.kappa[axis].assign(result.cells, 1.0);
  }
  for (auto& psi : result.psi) psi.assign(result.cells, 0.0);
  for (std::size_t k = 0; k < grid.nz; ++k)
    for (std::size_t j = 0; j < grid.ny; ++j)
      for (std::size_t i = 0; i < grid.nx; ++i) {
        const std::array<std::size_t, 3> pos{i, j, k};
        const std::size_t q = (k * grid.ny + j) * grid.nx + i;
        for (std::size_t axis = 0; axis < 3; ++axis) {
          const double dist =
            static_cast<double>(std::min(pos[axis], dims[axis] - 1 - pos[axis])) * spacing[axis];
          if (dist >= depth) continue;
          const double u = std::clamp(1.0 - dist / depth, 0.0, 1.0);
          const double graded = std::pow(u, static_cast<double>(order));
          const double sigma = sigmaMax * graded;
          const double alpha = alphaMax * (1.0 - u);
          const double kappa = 1.0 + (kappaMax - 1.0) * graded;
          const double b = std::exp(-(sigma / kappa + alpha) * dt / eps0);
          const double denominator = sigma * kappa + kappa * kappa * alpha;
          result.b[axis][q] = b;
          result.c[axis][q] = denominator > 0.0 ? sigma * (b - 1.0) / denominator : 0.0;
          result.kappa[axis][q] = kappa;
        }
      }
  result.description = Json{{"type", "cpml"},         {"thicknessCells", thickness},
                            {"order", order},         {"targetReflection", reflection},
                            {"kappaMax", kappaMax},   {"sigmaMaxSm", sigmaMax},
                            {"alphaMaxSm", alphaMax}, {"model", "convolutional recursive-integral PML"}};
  return result;
}

double correct(State& state, std::size_t term, std::size_t axis, std::size_t cell, double derivative)
{
  if (!state.enabled) return derivative;
  if (term >= state.psi.size() || axis >= 3 || cell >= state.cells)
    throw std::out_of_range("CPML curl term index is invalid");
  auto& memory = state.psi[term][cell];
  memory = state.b[axis][cell] * memory + state.c[axis][cell] * derivative;
  return derivative / state.kappa[axis][cell] + memory;
}

Json describe(const State& state)
{
  return state.description;
}
}  // namespace scadagent::eda::cpml
