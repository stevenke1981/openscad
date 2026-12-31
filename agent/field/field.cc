#include "field.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::eda {
namespace {

constexpr double kEpsilon0 = 8.8541878128e-12;
constexpr double kLightSpeed = 299792458.0;
constexpr double kPi = std::numbers::pi;
constexpr std::size_t kMaxNodes = 40000;
constexpr std::size_t kMaxWork = 120000000;
constexpr std::size_t kMaxGrids = 4;

double number(const Json& obj, const char *key, double fallback)
{
  if (!obj.contains(key)) return fallback;
  if (!obj.at(key).is_number()) throw std::invalid_argument(std::string(key) + " must be numeric");
  const double value = obj.at(key).get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument(std::string(key) + " must be finite");
  return value;
}

std::size_t integer(const Json& obj, const char *key, std::size_t fallback)
{
  if (!obj.contains(key)) return fallback;
  const Json& value = obj.at(key);
  if (!value.is_number_integer() && !value.is_number_unsigned()) {
    throw std::invalid_argument(std::string(key) + " must be an integer");
  }
  const auto signed_value = value.get<long long>();
  if (signed_value < 0) throw std::invalid_argument(std::string(key) + " must be nonnegative");
  return static_cast<std::size_t>(signed_value);
}

void finite_positive(double value, const char *key)
{
  if (!(value > 0.0) || !std::isfinite(value)) {
    throw std::invalid_argument(std::string(key) + " must be positive and finite");
  }
}

struct Grid {
  std::size_t nx = 0;
  std::size_t ny = 0;
};

Grid parse_grid(const Json& value)
{
  if (!value.is_object()) throw std::invalid_argument("grid must be an object");
  const Grid grid{.nx = integer(value, "nx", 0), .ny = integer(value, "ny", 0)};
  if (grid.nx < 9 || grid.ny < 9 || grid.nx > 257 || grid.ny > 257 || grid.nx * grid.ny > kMaxNodes) {
    throw std::invalid_argument("grid dimensions must be 9..257 and contain at most 40000 nodes");
  }
  return grid;
}

struct Config {
  std::string geometry;
  std::string mode;
  double width = 0.0;
  double gap = 0.0;
  double substrate_height = 0.0;
  double air_height = 0.0;
  double er = 1.0;
  double tolerance = 1e-7;
  std::size_t max_iterations = 12000;
  std::vector<Grid> grids;
};

Config parse(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("field arguments must be an object");
  Config c;
  c.geometry = args.value("geometry", std::string("parallel_plate"));
  c.mode = args.value("mode", std::string("singleEnded"));
  if (c.geometry != "parallel_plate" && c.geometry != "microstrip") {
    throw std::invalid_argument("geometry must be parallel_plate or microstrip");
  }
  if (c.mode != "singleEnded" && c.mode != "oddDifferential") {
    throw std::invalid_argument("mode must be singleEnded or oddDifferential");
  }
  if (c.geometry == "parallel_plate" && c.mode != "singleEnded") {
    throw std::invalid_argument("parallel_plate supports only singleEnded mode");
  }
  c.width = number(args, "widthMm", 10.0);
  c.gap = number(args, "gapMm", 1.0);
  c.substrate_height = number(args, "substrateHeightMm", 1.6);
  c.air_height = number(args, "airHeightMm", 3.0);
  c.er = number(args, "substrateEr", 4.2);
  c.tolerance = number(args, "tolerance", 1e-7);
  c.max_iterations = integer(args, "maxIterations", 6000);
  finite_positive(c.width, "widthMm");
  finite_positive(c.gap, "gapMm");
  finite_positive(c.substrate_height, "substrateHeightMm");
  finite_positive(c.air_height, "airHeightMm");
  if (c.er < 1.0 || c.er > 100.0) throw std::invalid_argument("substrateEr must be in [1, 100]");
  if (!(c.tolerance >= 1e-11 && c.tolerance <= 1e-3)) {
    throw std::invalid_argument("tolerance must be in [1e-11, 1e-3]");
  }
  if (c.max_iterations < 1 || c.max_iterations > 100000) {
    throw std::invalid_argument("maxIterations must be in [1, 100000]");
  }
  if (!args.contains("grid")) throw std::invalid_argument("grid is required");
  c.grids.push_back(parse_grid(args.at("grid")));
  if (args.contains("refinements")) {
    const Json& ref = args.at("refinements");
    if (!ref.is_array() || ref.size() + 1 > kMaxGrids) {
      throw std::invalid_argument("refinements must be an array with at most 3 grids");
    }
    for (const Json& item : ref) c.grids.push_back(parse_grid(item));
  }
  std::size_t work = 0;
  for (const Grid g : c.grids) {
    if (g.nx * g.ny > kMaxWork / c.max_iterations) {
      throw std::invalid_argument("grid and maxIterations exceed the bounded work budget");
    }
    work += g.nx * g.ny * c.max_iterations;
    if (work > kMaxWork / 2) {
      throw std::invalid_argument("refinement sequence exceeds the bounded work budget");
    }
  }
  return c;
}

struct Solution {
  Grid grid;
  std::vector<double> x;
  std::vector<double> y;
  std::vector<double> v;
  std::size_t iterations = 0;
  double residual = 0.0;
  double energy = 0.0;
  double delta_v = 1.0;
  std::vector<double> drive;
  std::vector<Json> conductor_shapes;
};

std::size_t at(Grid g, std::size_t x, std::size_t y)
{
  return y * g.nx + x;
}

Solution solve(const Config& c, Grid g, double substrate_er)
{
  Solution s;
  s.grid = g;
  s.x.resize(g.nx);
  s.y.resize(g.ny);
  s.v.assign(g.nx * g.ny, 0.0);
  std::vector<unsigned char> fixed(g.nx * g.ny, 0);
  std::vector<double> fixed_value(g.nx * g.ny, 0.0);
  std::vector<double> eps(g.ny, 1.0);
  std::size_t interface_row = 0;

  if (c.geometry == "parallel_plate") {
    for (std::size_t ix = 0; ix < g.nx; ++ix) s.x[ix] = c.width * static_cast<double>(ix) / (g.nx - 1);
    for (std::size_t iy = 0; iy < g.ny; ++iy) s.y[iy] = c.gap * static_cast<double>(iy) / (g.ny - 1);
    std::ranges::fill(eps, substrate_er);
    for (std::size_t ix = 0; ix < g.nx; ++ix) {
      const auto bottom = at(g, ix, 0);
      const auto top = at(g, ix, g.ny - 1);
      fixed[bottom] = fixed[top] = 1;
      fixed_value[bottom] = 0.0;
      fixed_value[top] = 1.0;
    }
    s.delta_v = 1.0;
    s.drive = {0.0, 1.0};
    s.conductor_shapes = {
      Json{{"id", "ground"},
           {"shape", Json{{"xMm", 0.0}, {"yMm", 0.0}, {"widthMm", c.width}, {"heightMm", 0.0}}},
           {"voltageV", 0.0}},
      Json{{"id", "plate"},
           {"shape", Json{{"xMm", 0.0}, {"yMm", c.gap}, {"widthMm", c.width}, {"heightMm", 0.0}}},
           {"voltageV", 1.0}}};
  } else {
    const double total_x_mm = c.width + (c.mode == "oddDifferential" ? c.width + c.gap : 0.0) +
                              2.0 * std::max({4.0 * c.substrate_height, 4.0 * c.width, c.air_height});
    const double desired = c.substrate_height / (c.substrate_height + c.air_height) * (g.ny - 1);
    interface_row = std::clamp(static_cast<std::size_t>(std::lround(desired)), std::size_t{2}, g.ny - 3);
    const std::size_t nsub = interface_row;
    const std::size_t nair = g.ny - 1 - interface_row;
    const double sub_dy = c.substrate_height * 1e-3 / static_cast<double>(nsub);
    const double air_dy = c.air_height * 1e-3 / static_cast<double>(nair);
    for (std::size_t iy = 0; iy <= interface_row; ++iy)
      s.y[iy] = -c.substrate_height + sub_dy * 1e3 * iy;
    for (std::size_t iy = interface_row + 1; iy < g.ny; ++iy) {
      s.y[iy] = air_dy * 1e3 * static_cast<double>(iy - interface_row);
    }
    for (std::size_t iy = 0; iy < g.ny; ++iy) eps[iy] = iy <= interface_row ? substrate_er : 1.0;
    const double dx_mm = total_x_mm / static_cast<double>(g.nx - 1);
    if (c.width < 2.0 * dx_mm) {
      throw std::invalid_argument("grid must resolve each microstrip conductor with at least two cells");
    }
    if (c.mode == "oddDifferential" && c.gap < 2.0 * dx_mm) {
      throw std::invalid_argument(
        "grid must resolve the differential trace gap with at least two cells");
    }
    for (std::size_t ix = 0; ix < g.nx; ++ix) {
      const auto bottom = at(g, ix, 0);
      fixed[bottom] = 1;
      fixed_value[bottom] = 0.0;
    }
    // Fit the mesh to the physical edges. Snapping the conductor to a
    // uniform grid changes its electrical width at each refinement.
    const double half = total_x_mm / 2.0;
    const double inner = c.gap / 2.0;
    const std::vector<double> edges =
      c.mode == "oddDifferential"
        ? std::vector<double>{-inner - c.width, -inner, inner, inner + c.width, half}
        : std::vector<double>{-c.width / 2, c.width / 2, half};
    double leftEdge = -half;
    std::size_t start = 0;
    for (const double edge : edges) {
      const auto outside = static_cast<std::size_t>(std::lround((half - std::abs(edge)) / dx_mm));
      const auto end = edge < 0 ? outside : g.nx - 1 - outside;
      if (end <= start || end >= g.nx) throw std::invalid_argument("grid cannot fit conductor edges");
      for (std::size_t i = start; i < end; ++i)
        s.x[i] = leftEdge +
                 (edge - leftEdge) * static_cast<double>(i - start) / static_cast<double>(end - start);
      s.x[end] = edge;
      start = end;
      leftEdge = edge;
    }
    const auto paint_trace = [&](double center, double voltage, std::string id) {
      for (std::size_t ix = 0; ix < g.nx; ++ix) {
        if (std::abs(s.x[ix] - center) <= c.width / 2.0 + dx_mm * 1e-12) {
          const auto idx = at(g, ix, interface_row);
          fixed[idx] = 1;
          fixed_value[idx] = voltage;
        }
      }
      s.conductor_shapes.push_back(Json{
        {"id", std::move(id)},
        {"shape",
         Json{{"xMm", center - c.width / 2.0}, {"yMm", 0.0}, {"widthMm", c.width}, {"heightMm", 0.0}}},
        {"voltageV", voltage}});
    };
    if (c.mode == "oddDifferential") {
      const double center = (c.width + c.gap) / 2.0;
      paint_trace(-center, 1.0, "trace_p");
      paint_trace(center, -1.0, "trace_n");
      s.delta_v = 2.0;
      s.drive = {1.0, -1.0};
    } else {
      paint_trace(0.0, 1.0, "trace");
      s.delta_v = 1.0;
      s.drive = {0.0, 1.0};
    }
    s.conductor_shapes.insert(s.conductor_shapes.begin(),
                              Json{{"id", "ground"},
                                   {"shape", Json{{"xMm", -total_x_mm / 2.0},
                                                  {"yMm", -c.substrate_height},
                                                  {"widthMm", total_x_mm},
                                                  {"heightMm", 0.0}}},
                                   {"voltageV", 0.0}});
  }

  std::vector<double> horizontal(g.nx - 1);
  for (std::size_t i = 0; i + 1 < g.nx; ++i) horizontal[i] = (s.x[i + 1] - s.x[i]) * 1e-3;
  const auto dualWidth = [&](std::size_t i) {
    return ((i > 0 ? horizontal[i - 1] : 0) + (i + 1 < g.nx ? horizontal[i] : 0)) / 2;
  };
  std::vector<double> vertical(g.ny - 1);
  for (std::size_t iy = 0; iy + 1 < g.ny; ++iy) vertical[iy] = (s.y[iy + 1] - s.y[iy]) * 1e-3;
  const auto g_x = [&](std::size_t ix, std::size_t iy) {
    const double dx_m = horizontal[ix];
    const double local_dy = iy == 0          ? vertical[0] / 2.0
                            : iy + 1 == g.ny ? vertical.back() / 2.0
                                             : (vertical[iy - 1] + vertical[iy]) / 2.0;
    // The dielectric interface is a node row. Each half of its dual cell
    // contributes in proportion to its own height and permittivity.
    if (c.geometry == "microstrip" && iy == interface_row)
      return (vertical[iy - 1] * substrate_er + vertical[iy]) / (2.0 * dx_m);
    return local_dy / dx_m * eps[iy];
  };
  // The normal edge starts at the interface and lies entirely in air.
  const auto g_y = [&](std::size_t ix, std::size_t iy) {
    return dualWidth(ix) / vertical[iy] * eps[iy + 1];
  };
  const auto equilibrium = [&](std::size_t ix, std::size_t iy) {
    const double l = g_x(ix - 1, iy), r = g_x(ix, iy), b = g_y(ix, iy - 1), t = g_y(ix, iy);
    return (l * s.v[at(g, ix - 1, iy)] + r * s.v[at(g, ix + 1, iy)] + b * s.v[at(g, ix, iy - 1)] +
            t * s.v[at(g, ix, iy + 1)]) /
           (l + r + b + t);
  };

  for (std::size_t idx = 0; idx < fixed.size(); ++idx) {
    if (fixed[idx]) s.v[idx] = fixed_value[idx];
  }

  constexpr double omega = 1.72;
  for (std::size_t iteration = 1; iteration <= c.max_iterations; ++iteration) {
    double max_change = 0.0;
    for (std::size_t iy = 1; iy + 1 < g.ny; ++iy) {
      for (std::size_t ix = 1; ix + 1 < g.nx; ++ix) {
        const auto idx = at(g, ix, iy);
        if (fixed[idx]) {
          s.v[idx] = fixed_value[idx];
          continue;
        }
        const double next = equilibrium(ix, iy);
        const double updated = s.v[idx] + omega * (next - s.v[idx]);
        max_change = std::max(max_change, std::abs(updated - s.v[idx]));
        s.v[idx] = updated;
      }
    }
    // Neumann side/top boundaries are zero-normal-gradient.
    for (std::size_t iy = 1; iy + 1 < g.ny; ++iy) {
      s.v[at(g, 0, iy)] = s.v[at(g, 1, iy)];
      s.v[at(g, g.nx - 1, iy)] = s.v[at(g, g.nx - 2, iy)];
    }
    if (c.geometry == "microstrip") {
      for (std::size_t ix = 0; ix < g.nx; ++ix) s.v[at(g, ix, g.ny - 1)] = s.v[at(g, ix, g.ny - 2)];
    }
    s.iterations = iteration;
    s.residual = max_change;
    if (max_change <= c.tolerance) break;
  }
  if (!(s.residual <= c.tolerance))
    throw std::runtime_error("field solver did not converge within maxIterations");
  double equation_residual = 0.0;
  for (std::size_t iy = 1; iy + 1 < g.ny; ++iy) {
    for (std::size_t ix = 1; ix + 1 < g.nx; ++ix) {
      const auto idx = at(g, ix, iy);
      if (fixed[idx]) continue;
      equation_residual = std::max(equation_residual, std::abs(equilibrium(ix, iy) - s.v[idx]));
    }
  }
  if (!std::isfinite(equation_residual) || equation_residual > c.tolerance)
    throw std::runtime_error("field equation residual exceeds tolerance");
  s.residual = equation_residual;

  double energy = 0.0;
  for (std::size_t iy = 0; iy < g.ny; ++iy) {
    for (std::size_t ix = 0; ix + 1 < g.nx; ++ix) {
      const double dv = s.v[at(g, ix + 1, iy)] - s.v[at(g, ix, iy)];
      energy += 0.5 * kEpsilon0 * g_x(ix, iy) * dv * dv;
    }
  }
  for (std::size_t iy = 0; iy + 1 < g.ny; ++iy) {
    for (std::size_t ix = 0; ix < g.nx; ++ix) {
      const double dv = s.v[at(g, ix, iy + 1)] - s.v[at(g, ix, iy)];
      energy += 0.5 * kEpsilon0 * g_y(ix, iy) * dv * dv;
    }
  }
  s.energy = energy;
  return s;
}

Json potential_json(const Solution& s)
{
  Json xs = Json::array(), ys = Json::array(), rows = Json::array();
  for (double const x : s.x) xs.push_back(x);
  for (double const y : s.y) ys.push_back(y);
  for (std::size_t iy = 0; iy < s.grid.ny; ++iy) {
    Json row = Json::array();
    for (std::size_t ix = 0; ix < s.grid.nx; ++ix) row.push_back(s.v[at(s.grid, ix, iy)]);
    rows.push_back(std::move(row));
  }
  return Json{{"xMm", std::move(xs)}, {"yMm", std::move(ys)}, {"values", std::move(rows)}};
}

}  // namespace

Json field(const Json& args)
{
  const Config c = parse(args);
  Json refinements = Json::array();
  Json final_potential;
  Json final_conductors;
  double final_c = 0.0, final_cair = 0.0, final_z = 0.0, final_er = 0.0, final_delay = 0.0;
  double final_energy = 0.0, final_residual = 0.0;
  std::size_t final_iterations = 0;
  double previous_z = 0.0;
  for (std::size_t i = 0; i < c.grids.size(); ++i) {
    const Grid g = c.grids[i];
    const Solution dielectric = solve(c, g, c.er);
    const Solution air = solve(c, g, 1.0);
    const double c_dielectric = 2.0 * dielectric.energy / (dielectric.delta_v * dielectric.delta_v);
    const double c_air = 2.0 * air.energy / (air.delta_v * air.delta_v);
    if (!(c_dielectric > 0.0) || !(c_air > 0.0) || !std::isfinite(c_dielectric) ||
        !std::isfinite(c_air)) {
      throw std::runtime_error("field energy produced invalid capacitance");
    }
    const double z = 1.0 / (kLightSpeed * std::sqrt(c_air * c_dielectric));
    const double effective_er = c_dielectric / c_air;
    const double delay = std::sqrt(effective_er) * 1e9 / kLightSpeed;
    const double relative = i == 0 ? 0.0 : std::abs(z - previous_z) / z;
    refinements.push_back(Json{{"nx", g.nx},
                               {"ny", g.ny},
                               {"impedanceOhm", z},
                               {"effectivePermittivity", effective_er},
                               {"delayPsPerMm", delay},
                               {"residual", dielectric.residual},
                               {"relativeChange", i == 0 ? Json(nullptr) : Json(relative)}});
    previous_z = z;
    if (i + 1 == c.grids.size()) {
      final_potential = potential_json(dielectric);
      final_conductors = dielectric.conductor_shapes;
      final_c = c_dielectric;
      final_cair = c_air;
      final_z = z;
      final_er = effective_er;
      final_delay = delay;
      final_energy = dielectric.energy;
      final_residual = dielectric.residual;
      final_iterations = dielectric.iterations;
    }
  }
  Json output{{"valid", true},
              {"geometry", c.geometry},
              {"mode", c.mode},
              {"potential", std::move(final_potential)},
              {"conductors", std::move(final_conductors)},
              {"conductorVoltagesV",
               c.mode == "oddDifferential" ? Json::array({1.0, -1.0}) : Json::array({0.0, 1.0})},
              {"impedanceOhm", final_z},
              {"effectivePermittivity", final_er},
              {"delayPsPerMm", final_delay},
              {"capacitancePerM", final_c},
              {"airCapacitancePerM", final_cair},
              {"energyJPerM", final_energy},
              {"convergence", Json{{"iterations", final_iterations},
                                   {"residual", final_residual},
                                   {"tolerance", c.tolerance},
                                   {"converged", true}}},
              {"refinement", std::move(refinements)}};
  if (c.geometry == "parallel_plate") {
    const double analytic_c = kEpsilon0 * c.er * c.width / c.gap;
    const double analytic_cair = kEpsilon0 * c.width / c.gap;
    const double analytic_z =
      c.gap * 1e-3 / (c.width * 1e-3) / (kLightSpeed * kEpsilon0 * std::sqrt(c.er));
    output["analytical"] =
      Json{{"capacitancePerM", analytic_c},
           {"airCapacitancePerM", analytic_cair},
           {"impedanceOhm", analytic_z},
           {"relativeError", std::abs(final_z - analytic_z) / analytic_z},
           {"capacitanceRelativeError", std::abs(final_c - analytic_c) / analytic_c}};
  }
  return output;
}

}  // namespace scadagent::eda
