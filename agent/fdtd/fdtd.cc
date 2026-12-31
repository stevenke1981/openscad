#include "fdtd.h"
#include "../absorber/absorber.h"
#include "../cpml/cpml.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <numbers>
#include <initializer_list>
#include <string_view>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::eda {
namespace {
constexpr double c0 = 299792458.0;
constexpr double mu0 = 1.25663706212e-6;
constexpr double eps0 = 1.0 / (mu0 * c0 * c0);
constexpr double pi = std::numbers::pi;
constexpr std::size_t max_cells = 1000000, max_steps = 50000, max_work = 50000000;
using C = std::complex<double>;
void fields(const Json& object, std::initializer_list<std::string_view> keys)
{
  if (!object.is_object()) throw std::invalid_argument("expected FDTD object");
  for (const auto& item : object.items())
    if (std::ranges::find(keys, item.key()) == keys.end())
      throw std::invalid_argument("Unknown FDTD field: " + item.key());
}
struct Grid {
  std::size_t x, y, z;
};
std::size_t at(Grid g, std::size_t i, std::size_t j, std::size_t k)
{
  return (k * g.y + j) * g.x + i;
}

std::size_t uint_field(const Json& o, const char *key, std::size_t def = 0)
{
  if (!o.contains(key)) {
    if (def) return def;
    throw std::invalid_argument(std::string("missing ") + key);
  }
  const Json& v = o.at(key);
  if ((!v.is_number_integer() && !v.is_number_unsigned()) || v.get<long long>() <= 0)
    throw std::invalid_argument(std::string(key) + " must be a positive integer");
  return v.get<std::size_t>();
}
double num(const Json& o, const char *key, double def, bool zero = false)
{
  if (!o.contains(key)) return def;
  if (!o.at(key).is_number()) throw std::invalid_argument(std::string(key) + " must be numeric");
  const double v = o.at(key).get<double>();
  if (!std::isfinite(v) || (zero ? v < 0.0 : v <= 0.0))
    throw std::invalid_argument(std::string(key) + " has an invalid numeric value");
  return v;
}
std::array<std::size_t, 3> idx3(const Json& a, Grid g, const std::string& where, bool allow_end = false)
{
  if (!a.is_array() || a.size() != 3) throw std::invalid_argument(where + " must be [i,j,k]");
  std::array<std::size_t, 3> r{};
  const std::array<std::size_t, 3> lim{g.x, g.y, g.z};
  for (std::size_t d = 0; d < 3; ++d) {
    if ((!a[d].is_number_integer() && !a[d].is_number_unsigned()) || a[d].get<long long>() < 0 ||
        a[d].get<std::size_t>() >= lim[d] + static_cast<std::size_t>(allow_end))
      throw std::invalid_argument(where + " is outside the grid");
    r[d] = a[d].get<std::size_t>();
  }
  return r;
}
std::size_t comp(const Json& o)
{
  if (!o.contains("component") || !o.at("component").is_string())
    throw std::invalid_argument("component is required");
  const auto s = o.at("component").get<std::string>();
  if (s == "ex") return 0;
  if (s == "ey") return 1;
  if (s == "ez") return 2;
  throw std::invalid_argument("component must be ex, ey, or ez");
}
}  // namespace

Json fdtd(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("fdtd arguments must be an object");
  fields(args, {"nx", "ny", "nz", "dxMm", "dyMm", "dzMm", "steps", "sampleStride", "cflSafety",
                "materials", "source", "probe", "frequenciesHz", "slice", "boundary"});
  const Grid g{.x = uint_field(args, "nx"), .y = uint_field(args, "ny"), .z = uint_field(args, "nz")};
  const std::size_t n = g.x * g.y * g.z;
  if (g.x < 3 || g.y < 3 || g.z < 3 || g.x > 256 || g.y > 256 || g.z > 256 || n > max_cells)
    throw std::invalid_argument("grid dimensions must be 3..256 with at most 1000000 cells");
  const double dx = num(args, "dxMm", 1.0) * 1e-3, dy = num(args, "dyMm", 1.0) * 1e-3,
               dz = num(args, "dzMm", 1.0) * 1e-3;
  if (dx > 1.0 || dy > 1.0 || dz > 1.0) throw std::invalid_argument("cell dimensions may not exceed 1m");
  const std::size_t steps = uint_field(args, "steps"), stride = uint_field(args, "sampleStride", 1);
  if (steps > max_steps || stride > steps || n > max_work / steps)
    throw std::invalid_argument("grid and steps exceed update budget");
  const double cfl = 1.0 / (c0 * std::sqrt(1 / (dx * dx) + 1 / (dy * dy) + 1 / (dz * dz)));
  const double safety = num(args, "cflSafety", 0.95);
  if (safety > 1.0) throw std::invalid_argument("cflSafety must be in (0,1]");
  const double dt = safety * cfl;
  if (!args.contains("materials") || !args.at("materials").is_object())
    throw std::invalid_argument("materials object is required");
  const Json& ma = args.at("materials");
  fields(ma, {"backgroundEr", "backgroundSigmaSm", "boxes"});
  const double ber = num(ma, "backgroundEr", 1.0), bsig = num(ma, "backgroundSigmaSm", 0.0, true);
  if (ber < 1.0 || ber > 100.0) throw std::invalid_argument("backgroundEr must be in [1,100]");
  std::vector<double> er(n, ber), sigma(n, bsig);
  std::vector<unsigned char> pec(n, 0);
  if (ma.contains("boxes")) {
    const Json& boxes = ma.at("boxes");
    if (!boxes.is_array() || boxes.size() > 64)
      throw std::invalid_argument("at most 64 material boxes are allowed");
    for (const Json& b : boxes) {
      if (!b.is_object() || !b.contains("min") || !b.contains("max"))
        throw std::invalid_argument("material box needs min/max");
      fields(b, {"min", "max", "pec", "er", "sigmaSm"});
      auto lo = idx3(b.at("min"), g, "box.min"), hi = idx3(b.at("max"), g, "box.max", true);
      if (hi[0] <= lo[0] || hi[1] <= lo[1] || hi[2] <= lo[2])
        throw std::invalid_argument("box max must exceed min");
      const double e = num(b, "er", ber), sig = num(b, "sigmaSm", bsig, true);
      const bool ispec = b.value("pec", false);
      if (e < 1 || e > 100) throw std::invalid_argument("box er must be in [1,100]");
      for (std::size_t k = lo[2]; k < hi[2]; ++k)
        for (std::size_t j = lo[1]; j < hi[1]; ++j)
          for (std::size_t i = lo[0]; i < hi[0]; ++i) {
            auto const q = at(g, i, j, k);
            er[q] = e;
            sigma[q] = sig;
            pec[q] = static_cast<unsigned char>(ispec);
          }
    }
  }
  const absorber::Grid absorberGrid{.nx = g.x, .ny = g.y, .nz = g.z};
  const auto boundary = absorber::configure(args, absorberGrid, dx, dy, dz, ber);
  absorber::apply(boundary, absorberGrid, dx, dy, dz, er, sigma);
  if (!args.contains("source") || !args.at("source").is_object() || !args.contains("probe") ||
      !args.at("probe").is_object())
    throw std::invalid_argument("source and probe objects are required");
  const Json& so = args.at("source");
  const Json& po = args.at("probe");
  fields(so, {"index", "component", "frequencyHz", "amplitudeVPerM", "pulseWidthCycles"});
  fields(po, {"component", "index"});
  const auto si = idx3(so.at("index"), g, "source.index"), qi = idx3(po.at("index"), g, "probe.index");
  const auto sc = comp(so), pc = comp(po);
  const double sf = num(so, "frequencyHz", 0.0), amp = num(so, "amplitudeVPerM", 1.0, true),
               cycles = num(so, "pulseWidthCycles", 2.0);
  if (!so.contains("frequencyHz") || sf >= 0.5 / dt)
    throw std::invalid_argument("source frequency must be below Nyquist");
  if (cycles > 20) throw std::invalid_argument("pulseWidthCycles must be <=20");
  auto cpmlState =
    cpml::configure(args, cpml::Grid{.nx = g.x, .ny = g.y, .nz = g.z}, dx, dy, dz, dt, sf, ber);
  if (si[0] == 0 || si[1] == 0 || si[2] == 0 || si[0] + 1 == g.x || si[1] + 1 == g.y ||
      si[2] + 1 == g.z || pec[at(g, si[0], si[1], si[2])])
    throw std::invalid_argument("source must be inside non-PEC cells");
  if (!args.contains("frequenciesHz") || !args.at("frequenciesHz").is_array() ||
      args.at("frequenciesHz").empty() || args.at("frequenciesHz").size() > 512)
    throw std::invalid_argument("frequenciesHz must contain 1 to 512 entries");
  std::vector<double> freqs;
  for (const auto& f : args.at("frequenciesHz")) {
    if (!f.is_number() || !(f.get<double>() > 0) || !std::isfinite(f.get<double>()) ||
        f.get<double>() >= 0.5 / dt)
      throw std::invalid_argument("frequency must be positive and below Nyquist");
    freqs.push_back(f.get<double>());
  }
  std::string axis = "z";
  std::size_t sidx = g.z / 2, scomp = 0;
  if (args.contains("slice")) {
    const Json& sl = args.at("slice");
    if (!sl.is_object() || !sl.contains("axis") || !sl.at("axis").is_string())
      throw std::invalid_argument("slice needs axis");
    fields(sl, {"component", "index", "axis"});
    axis = sl.at("axis").get<std::string>();
    if (axis != "x" && axis != "y" && axis != "z") throw std::invalid_argument("slice axis invalid");
    scomp = comp(sl);
    const std::size_t lim = axis == "x" ? g.x : axis == "y" ? g.y : g.z;
    if (!sl.contains("index") || !sl.at("index").is_number_integer() ||
        sl.at("index").get<long long>() < 0 || sl.at("index").get<std::size_t>() >= lim)
      throw std::invalid_argument("slice index invalid");
    sidx = sl.at("index").get<std::size_t>();
  }
  std::array<std::vector<double>, 6> f;
  for (auto& v : f) v.assign(n, 0.0);
  auto& ex = f[0];
  auto& ey = f[1];
  auto& ez = f[2];
  auto& hx = f[3];
  auto& hy = f[4];
  auto& hz = f[5];
  const auto source = at(g, si[0], si[1], si[2]), probe = at(g, qi[0], qi[1], qi[2]);
  const std::array<std::size_t, 3> dims{g.x, g.y, g.z};
  (void)dims;
  std::vector<double> times, readings;
  std::vector<C> dft(freqs.size());
  double maxfield = 0;
  for (std::size_t step = 0; step < steps; ++step) {
    for (std::size_t k = 0; k + 1 < g.z; ++k)
      for (std::size_t j = 0; j + 1 < g.y; ++j)
        for (std::size_t i = 0; i < g.x; ++i) {
          auto const q = at(g, i, j, k);
          const double dzTerm = cpml::correct(cpmlState, 0, 2, q, (ey[at(g, i, j, k + 1)] - ey[q]) / dz);
          const double dyTerm = cpml::correct(cpmlState, 1, 1, q, (ez[at(g, i, j + 1, k)] - ez[q]) / dy);
          hx[q] += dt / mu0 * (dzTerm - dyTerm);
        }
    for (std::size_t k = 0; k + 1 < g.z; ++k)
      for (std::size_t j = 0; j < g.y; ++j)
        for (std::size_t i = 0; i + 1 < g.x; ++i) {
          auto const q = at(g, i, j, k);
          const double dxTerm = cpml::correct(cpmlState, 2, 0, q, (ez[at(g, i + 1, j, k)] - ez[q]) / dx);
          const double dzTerm = cpml::correct(cpmlState, 3, 2, q, (ex[at(g, i, j, k + 1)] - ex[q]) / dz);
          hy[q] += dt / mu0 * (dxTerm - dzTerm);
        }
    for (std::size_t k = 0; k < g.z; ++k)
      for (std::size_t j = 0; j + 1 < g.y; ++j)
        for (std::size_t i = 0; i + 1 < g.x; ++i) {
          auto const q = at(g, i, j, k);
          const double dyTerm = cpml::correct(cpmlState, 4, 1, q, (ex[at(g, i, j + 1, k)] - ex[q]) / dy);
          const double dxTerm = cpml::correct(cpmlState, 5, 0, q, (ey[at(g, i + 1, j, k)] - ey[q]) / dx);
          hz[q] += dt / mu0 * (dyTerm - dxTerm);
        }
    auto const update_e = [&](std::size_t q, std::size_t which, double curl) {
      auto& field = f[which];
      if (pec[q]) {
        field[q] = 0;
        return;
      }
      const double s = sigma[q] * dt / (2 * eps0 * er[q]);
      field[q] = (1 - s) / (1 + s) * field[q] + (dt / (eps0 * er[q])) / (1 + s) * curl;
    };
    for (std::size_t k = 1; k + 1 < g.z; ++k)
      for (std::size_t j = 1; j + 1 < g.y; ++j)
        for (std::size_t i = 0; i < g.x; ++i) {
          auto const q = at(g, i, j, k);
          const double dyTerm = cpml::correct(cpmlState, 6, 1, q, (hz[q] - hz[at(g, i, j - 1, k)]) / dy);
          const double dzTerm = cpml::correct(cpmlState, 7, 2, q, (hy[q] - hy[at(g, i, j, k - 1)]) / dz);
          update_e(q, 0, dyTerm - dzTerm);
        }
    for (std::size_t k = 1; k + 1 < g.z; ++k)
      for (std::size_t j = 0; j < g.y; ++j)
        for (std::size_t i = 1; i + 1 < g.x; ++i) {
          auto const q = at(g, i, j, k);
          const double dzTerm = cpml::correct(cpmlState, 8, 2, q, (hx[q] - hx[at(g, i, j, k - 1)]) / dz);
          const double dxTerm = cpml::correct(cpmlState, 9, 0, q, (hz[q] - hz[at(g, i - 1, j, k)]) / dx);
          update_e(q, 1, dzTerm - dxTerm);
        }
    for (std::size_t k = 0; k < g.z; ++k)
      for (std::size_t j = 1; j + 1 < g.y; ++j)
        for (std::size_t i = 1; i + 1 < g.x; ++i) {
          auto const q = at(g, i, j, k);
          const double dxTerm =
            cpml::correct(cpmlState, 10, 0, q, (hy[q] - hy[at(g, i - 1, j, k)]) / dx);
          const double dyTerm =
            cpml::correct(cpmlState, 11, 1, q, (hx[q] - hx[at(g, i, j - 1, k)]) / dy);
          update_e(q, 2, dxTerm - dyTerm);
        }
    const double t = (step + 1) * dt, center = 3 * cycles / sf, width = cycles / sf,
                 u = (t - center) / width;
    const double wave = amp * std::sin(2 * pi * sf * (t - center)) * std::exp(-0.5 * u * u);
    (sc == 0 ? ex : sc == 1 ? ey : ez)[source] += wave;
    const double measured = (pc == 0 ? ex : pc == 1 ? ey : ez)[probe];
    maxfield = std::max(maxfield, std::abs(measured));
    if (step % stride == 0 || step + 1 == steps) {
      times.push_back(t);
      readings.push_back(measured);
    }
    for (std::size_t m = 0; m < freqs.size(); ++m)
      dft[m] += measured * std::exp(C(0, -2 * pi * freqs[m] * t)) * dt;
  }
  Json samples = Json::array();
  for (std::size_t i = 0; i < times.size(); ++i)
    samples.push_back(Json{{"timeS", times[i]}, {"fieldVPerM", readings[i]}});
  Json response = Json::array();
  for (std::size_t i = 0; i < freqs.size(); ++i) {
    double m = std::abs(dft[i]);
    response.push_back(Json{{"frequencyHz", freqs[i]},
                            {"real", dft[i].real()},
                            {"imag", dft[i].imag()},
                            {"magnitude", m},
                            {"db", 20 * std::log10(std::max(m, 1e-300))},
                            {"phaseDeg", std::arg(dft[i]) * 180 / pi}});
  }
  const auto& selected = f[scomp];
  Json slice = Json::array();
  const std::size_t rows = axis == "z" ? g.y : g.z, cols = axis == "y" ? g.x : axis == "z" ? g.x : g.y;
  for (std::size_t r = 0; r < rows; ++r) {
    Json row = Json::array();
    for (std::size_t c = 0; c < cols; ++c) {
      std::size_t i = 0, j = 0, k = 0;
      if (axis == "z") {
        i = c;
        j = r;
        k = sidx;
      } else if (axis == "y") {
        i = c;
        j = sidx;
        k = r;
      } else {
        i = sidx;
        j = c;
        k = r;
      }
      row.push_back(std::abs(selected[at(g, i, j, k)]));
    }
    slice.push_back(std::move(row));
  }
  double energy = 0;
  for (std::size_t q = 0; q < n; ++q)
    energy += 0.5 * eps0 * er[q] * (ex[q] * ex[q] + ey[q] * ey[q] + ez[q] * ez[q]) * dx * dy * dz +
              0.5 * mu0 * (hx[q] * hx[q] + hy[q] * hy[q] + hz[q] * hz[q]) * dx * dy * dz;
  Json boundaryDescription =
    cpmlState.enabled ? cpml::describe(cpmlState) : absorber::describe(boundary);
  if (!std::isfinite(energy))
    throw std::runtime_error("Non-finite FDTD energy, reduce excitation or adjust grid");
  return Json{{"valid", true},
              {"dtS", dt},
              {"cflLimitS", cfl},
              {"steps", steps},
              {"grid", Json{{"nx", g.x},
                            {"ny", g.y},
                            {"nz", g.z},
                            {"dxMm", dx * 1e3},
                            {"dyMm", dy * 1e3},
                            {"dzMm", dz * 1e3}}},
              {"samples", samples},
              {"frequencyResponse", response},
              {"fieldSlice", slice},
              {"slice", Json{{"axis", axis},
                             {"index", sidx},
                             {"component", scomp == 0   ? "ex"
                                           : scomp == 1 ? "ey"
                                                        : "ez"},
                             {"units", "V/m"}}},
              {"maxAbsFieldVPerM", maxfield},
              {"energyJ", energy},
              {"boundary", std::move(boundaryDescription)},
              {"summary", Json{{"sourceFrequencyHz", sf},
                               {"sampleCount", times.size()},
                               {"materialBoxCount", ma.value("boxes", Json::array()).size()},
                               {"cflSafety", safety}}}};
}
}  // namespace scadagent::eda
