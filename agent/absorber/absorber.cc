#include "absorber.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include "agent.h"
#include <vector>

namespace scadagent::eda::absorber {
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

Boundary configure(const Json& args, Grid grid, double dxM, double dyM, double dzM, double backgroundEr)
{
  Boundary result;
  if (!args.contains("boundary")) return result;
  const Json& input = args.at("boundary");
  if (!input.is_object()) throw std::invalid_argument("boundary must be an object");
  const std::string type = input.value("type", std::string("pec"));
  if (type == "pec" || type == "cpml") return result;
  if (type != "gradedLoss") throw std::invalid_argument("boundary.type must be pec or gradedLoss");
  result.absorbing = true;
  result.backgroundEr = backgroundEr;
  result.thicknessCells = integer(input, "thicknessCells", 4);
  result.order = integer(input, "order", 3);
  result.targetReflection = number(input, "targetReflection", 0.01);
  const std::size_t minDim = std::min({grid.nx, grid.ny, grid.nz});
  if (result.thicknessCells < 2 || result.thicknessCells >= (minDim + 2) / 3)
    throw std::invalid_argument(
      "gradedLoss thickness must be at least 2 and less than one third of the smallest dimension");
  if (result.order < 2 || result.order > 6)
    throw std::invalid_argument("gradedLoss order must be in [2,6]");
  if (!(result.targetReflection >= 1e-8 && result.targetReflection <= 0.5))
    throw std::invalid_argument("gradedLoss targetReflection must be in [1e-8,0.5]");
  if (!(dxM > 0.0 && dyM > 0.0 && dzM > 0.0 && std::isfinite(dxM) && std::isfinite(dyM) &&
        std::isfinite(dzM) && backgroundEr >= 1.0 && std::isfinite(backgroundEr)))
    throw std::invalid_argument("gradedLoss requires positive cell sizes and backgroundEr >= 1");
  const double depth = static_cast<double>(result.thicknessCells) * std::min({dxM, dyM, dzM});
  result.sigmaMaxSm = -(static_cast<double>(result.order) + 1.0) * std::log(result.targetReflection) *
                      eps0 * c0 / (2.0 * depth * std::sqrt(backgroundEr));
  if (!std::isfinite(result.sigmaMaxSm) || result.sigmaMaxSm <= 0.0)
    throw std::invalid_argument("gradedLoss conductivity is not finite");
  return result;
}

void apply(const Boundary& boundary, Grid grid, double dxM, double dyM, double dzM,
           const std::vector<double>& er, std::vector<double>& sigmaSm)
{
  if (grid.nx == 0 || grid.ny == 0 || grid.nz == 0 ||
      grid.nx > std::numeric_limits<std::size_t>::max() / grid.ny ||
      grid.nx * grid.ny > std::numeric_limits<std::size_t>::max() / grid.nz)
    throw std::invalid_argument("boundary grid dimensions overflow");
  const std::size_t cells = grid.nx * grid.ny * grid.nz;
  if (er.size() != cells || sigmaSm.size() != cells)
    throw std::invalid_argument("boundary material arrays do not match grid dimensions");
  if (!boundary.absorbing) return;
  const double depth = static_cast<double>(boundary.thicknessCells) * std::min({dxM, dyM, dzM});
  for (std::size_t k = 0; k < grid.nz; ++k)
    for (std::size_t j = 0; j < grid.ny; ++j)
      for (std::size_t i = 0; i < grid.nx; ++i) {
        const double distance =
          std::min({static_cast<double>(i) * dxM, static_cast<double>(grid.nx - 1 - i) * dxM,
                    static_cast<double>(j) * dyM, static_cast<double>(grid.ny - 1 - j) * dyM,
                    static_cast<double>(k) * dzM, static_cast<double>(grid.nz - 1 - k) * dzM});
        if (distance >= depth) continue;
        const double u = std::clamp(1.0 - distance / depth, 0.0, 1.0);
        const std::size_t q = (k * grid.ny + j) * grid.nx + i;
        const double localMax =
          boundary.sigmaMaxSm * std::sqrt(boundary.backgroundEr / std::max(er[q], 1.0));
        sigmaSm[q] += localMax * std::pow(u, static_cast<double>(boundary.order));
      }
}

Json describe(const Boundary& boundary)
{
  if (!boundary.absorbing) return Json{{"type", "pec"}};
  return Json{{"type", "gradedLoss"},
              {"thicknessCells", boundary.thicknessCells},
              {"order", boundary.order},
              {"targetReflection", boundary.targetReflection},
              {"sigmaMaxSm", boundary.sigmaMaxSm},
              {"model", "graded conductive sponge before PEC outer wall"}};
}
}  // namespace scadagent::eda::absorber
