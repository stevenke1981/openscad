#include "sparsefem.h"
#include "../gpufem/gpufem.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <format>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::eda {
namespace {
using Vec = std::array<double, 3>;
using Edge = std::pair<std::size_t, std::size_t>;
using Complex = std::complex<double>;
using Sparse = std::vector<std::map<std::size_t, Complex>>;
constexpr double eps0 = 8.8541878128e-12;
constexpr double mu0 = 1.25663706212e-6;
constexpr double c0 = 299792458.0;

void need(bool ok, const std::string& message)
{
  if (!ok) throw std::invalid_argument(message);
}
double number(const Json& obj, const char *key, double fallback, double low, double high)
{
  if (!obj.contains(key)) return fallback;
  need(obj.at(key).is_number(), std::string(key) + " must be numeric");
  const double x = obj.at(key).get<double>();
  need(std::isfinite(x) && x >= low && x <= high, std::string(key) + " is outside its finite range");
  return x;
}
Vec add(Vec a, Vec b)
{
  return {a[0] + b[0], a[1] + b[1], a[2] + b[2]};
}
Vec sub(Vec a, Vec b)
{
  return {a[0] - b[0], a[1] - b[1], a[2] - b[2]};
}
Vec mul(Vec a, double s)
{
  return {a[0] * s, a[1] * s, a[2] * s};
}
double dot(Vec a, Vec b)
{
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
Vec cross(Vec a, Vec b)
{
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
double det(Vec a, Vec b, Vec c)
{
  return dot(a, cross(b, c));
}

struct Box {
  std::array<int, 3> lo, hi;
  double er, sigma;
  bool pec;
};
struct Tetra {
  std::array<std::size_t, 4> v;
  std::array<std::size_t, 6> e;
  std::array<int, 6> sign;
  std::array<Vec, 4> grad;
  double volume, er, sigma;
  bool pec;
};

std::array<Vec, 4> gradients(const std::array<Vec, 4>& p, double& volume)
{
  const Vec a = sub(p[1], p[0]), b = sub(p[2], p[0]), c = sub(p[3], p[0]);
  const double d = det(a, b, c);
  need(std::abs(d) > 1e-30, "degenerate tetrahedron in FEM mesh");
  volume = std::abs(d) / 6.0;
  const Vec g1 = mul(cross(b, c), 1.0 / d), g2 = mul(cross(c, a), 1.0 / d),
            g3 = mul(cross(a, b), 1.0 / d);
  return {mul(add(add(g1, g2), g3), -1), g1, g2, g3};
}

Complex dotc(const std::vector<Complex>& a, const std::vector<Complex>& b)
{
  Complex sum{};
  for (std::size_t i = 0; i < a.size(); ++i) sum += std::conj(a[i]) * b[i];
  return sum;
}
double norm(const std::vector<Complex>& a)
{
  return std::sqrt(std::max(0.0, dotc(a, a).real()));
}
std::vector<Complex> multiplyCpu(const Sparse& a, const std::vector<Complex>& x)
{
  std::vector<Complex> y(a.size());
  for (std::size_t i = 0; i < a.size(); ++i)
    for (const auto& [j, value] : a[i]) y[i] += value * x[j];
  return y;
}
struct IterativeResult {
  std::vector<Complex> x;
  std::size_t iterations = 0;
  double residual = 1;
};
IterativeResult bicgstab(
  const Sparse& a, const std::vector<Complex>& b, double tolerance, std::size_t maxIterations,
  const std::function<std::vector<Complex>(const std::vector<Complex>&)>& multiply)
{
  const auto n = b.size();
  IterativeResult result{.x = std::vector<Complex>(n), .iterations = 0, .residual = 1};
  const double bnorm = norm(b);
  if (bnorm == 0) {
    result.residual = 0;
    return result;
  }
  std::vector<Complex> r = b, shadow = r, p(n), v(n), phat(n), shat(n), s(n), t(n), diagonal(n, 1.0);
  for (std::size_t i = 0; i < n; ++i) {
    const auto found = a[i].find(i);
    if (found != a[i].end() && std::abs(found->second) > 1e-30) diagonal[i] = found->second;
  }
  Complex rhoOld = 1, alpha = 1, omega = 1;
  result.residual = norm(r) / bnorm;
  for (std::size_t iteration = 1; iteration <= maxIterations; ++iteration) {
    const Complex rho = dotc(shadow, r);
    if (std::abs(rho) <= 1e-30) break;
    const Complex beta = (rho / rhoOld) * (alpha / omega);
    for (std::size_t i = 0; i < n; ++i) p[i] = r[i] + beta * (p[i] - omega * v[i]);
    for (std::size_t i = 0; i < n; ++i) phat[i] = p[i] / diagonal[i];
    v = multiply(phat);
    const Complex denominator = dotc(shadow, v);
    if (std::abs(denominator) <= 1e-30) break;
    alpha = rho / denominator;
    for (std::size_t i = 0; i < n; ++i) s[i] = r[i] - alpha * v[i];
    if (norm(s) / bnorm <= tolerance) {
      for (std::size_t i = 0; i < n; ++i) result.x[i] += alpha * phat[i];
      result.iterations = iteration;
      result.residual = norm(s) / bnorm;
      return result;
    }
    for (std::size_t i = 0; i < n; ++i) shat[i] = s[i] / diagonal[i];
    t = multiply(shat);
    const Complex tt = dotc(t, t);
    if (std::abs(tt) <= 1e-30) break;
    omega = dotc(t, s) / tt;
    if (std::abs(omega) <= 1e-30) break;
    for (std::size_t i = 0; i < n; ++i) {
      result.x[i] += alpha * phat[i] + omega * shat[i];
      r[i] = s[i] - omega * t[i];
    }
    result.iterations = iteration;
    result.residual = norm(r) / bnorm;
    if (result.residual <= tolerance) return result;
    rhoOld = rho;
  }
  throw std::invalid_argument(
    std::format("sparse FEM failed to converge after {} iterations, residual={:.6e}", result.iterations,
                result.residual));
}

Json runSparse(const Json& args, bool useOpenCl, std::size_t deviceIndex)
{
  need(args.is_object(), "fem request must be an object");
  const std::set<std::string> allowed{"width", "height",       "thickness",     "mesh",
                                      "epsr",  "conductivity", "frequenciesHz", "source",
                                      "slice", "materials",    "tolerance",     "maxIterations"};
  for (const auto& [key, unused] : args.items()) {
    (void)unused;
    need(allowed.contains(key), "fem request has unsupported field: " + key);
  }
  const double w = number(args, "width", 20, 0.5, 200) * 1e-3,
               h = number(args, "height", 16, 0.5, 200) * 1e-3,
               d = number(args, "thickness", 1.6, 0.1, 20) * 1e-3,
               er0 = number(args, "epsr", 4.2, 1, 100),
               sigma0 = number(args, "conductivity", 0.01, 0, 1e7);
  need(args.contains("mesh") && args.at("mesh").is_array() && args.at("mesh").size() == 3,
       "mesh must be [nx,ny,nz] cell counts");
  std::array<int, 3> n{};
  for (std::size_t i = 0; i < 3; ++i) {
    need(args.at("mesh")[i].is_number_integer(), "mesh entries must be integers");
    need(args.at("mesh")[i] >= 2 && args.at("mesh")[i] <= 32, "mesh cell counts must be 2-32 per axis");
    n[i] = args.at("mesh")[i].get<int>();
  }
  const std::size_t nodeCount = static_cast<std::size_t>(n[0] + 1) * (n[1] + 1) * (n[2] + 1);
  need(nodeCount <= 5500 && static_cast<std::size_t>(n[0]) * n[1] * n[2] * 6 <= 13824,
       "mesh exceeds bounded tetrahedron count");

  std::vector<Box> boxes;
  if (args.contains("materials")) {
    const auto& materials = args.at("materials");
    need(materials.is_object() && materials.contains("boxes") && materials.at("boxes").is_array() &&
           materials.at("boxes").size() <= 128,
         "materials.boxes must be an array with at most 128 cell boxes");
    for (const auto& item : materials.at("boxes")) {
      need(item.is_object(), "material box must be an object");
      for (const auto& [key, unused] : item.items()) {
        (void)unused;
        need(key == "min" || key == "max" || key == "er" || key == "sigmaSm" || key == "pec",
             "material box has unsupported field: " + key);
      }
      need(item.is_object() && item.contains("min") && item.contains("max") &&
             item.at("min").is_array() && item.at("min").size() == 3 && item.at("max").is_array() &&
             item.at("max").size() == 3,
           "material box requires three-index min and max");
      Box box{};
      for (int axis = 0; axis < 3; ++axis) {
        need(item.at("min")[axis].is_number_integer() && item.at("max")[axis].is_number_integer(),
             "material box bounds must be integers");
        box.lo[axis] = item.at("min")[axis].get<int>();
        box.hi[axis] = item.at("max")[axis].get<int>();
        need(box.lo[axis] >= 0 && box.hi[axis] > box.lo[axis] && box.hi[axis] <= n[axis],
             "material box must be a non-empty half-open range within the mesh");
      }
      box.er = number(item, "er", er0, 1, 100);
      box.sigma = number(item, "sigmaSm", sigma0, 0, 1e7);
      box.pec = item.value("pec", false);
      for (const auto& prior : boxes) {
        const bool overlap = box.lo[0] < prior.hi[0] && prior.lo[0] < box.hi[0] &&
                             box.lo[1] < prior.hi[1] && prior.lo[1] < box.hi[1] &&
                             box.lo[2] < prior.hi[2] && prior.lo[2] < box.hi[2];
        need(!overlap, "material boxes may not overlap");
      }
      boxes.push_back(box);
    }
  }

  auto const nodeId = [&](int i, int j, int k) {
    return (static_cast<std::size_t>(k) * (n[1] + 1) + j) * (n[0] + 1) + i;
  };
  std::vector<Vec> points(nodeCount);
  for (int k = 0; k <= n[2]; ++k)
    for (int j = 0; j <= n[1]; ++j)
      for (int i = 0; i <= n[0]; ++i)
        points[nodeId(i, j, k)] = {w * i / n[0], h * j / n[1], d * k / n[2]};
  std::map<Edge, std::size_t> edgeIds;
  std::vector<Tetra> tets;
  const int localTet[6][4]{{0, 1, 2, 6}, {0, 2, 3, 6}, {0, 3, 7, 6},
                           {0, 7, 4, 6}, {0, 4, 5, 6}, {0, 5, 1, 6}};
  const int corners[8][3]{{0, 0, 0}, {1, 0, 0}, {1, 1, 0}, {0, 1, 0},
                          {0, 0, 1}, {1, 0, 1}, {1, 1, 1}, {0, 1, 1}};
  for (int k = 0; k < n[2]; ++k)
    for (int j = 0; j < n[1]; ++j)
      for (int i = 0; i < n[0]; ++i) {
        std::array<std::size_t, 8> cube{};
        for (int c = 0; c < 8; ++c)
          cube[c] = nodeId(i + corners[c][0], j + corners[c][1], k + corners[c][2]);
        double er = er0, sigma = sigma0;
        bool pec = false;
        for (const auto& box : boxes)
          if (i >= box.lo[0] && i < box.hi[0] && j >= box.lo[1] && j < box.hi[1] && k >= box.lo[2] &&
              k < box.hi[2]) {
            er = box.er;
            sigma = box.sigma;
            pec = box.pec;
          }
        for (const auto& def : localTet) {
          Tetra tet{};
          std::array<Vec, 4> p{};
          for (int a = 0; a < 4; ++a) {
            tet.v[a] = cube[def[a]];
            p[a] = points[tet.v[a]];
          }
          tet.grad = gradients(p, tet.volume);
          tet.er = er;
          tet.sigma = sigma;
          tet.pec = pec;
          int e = 0;
          for (int a = 0; a < 4; ++a)
            for (int b = a + 1; b < 4; ++b) {
              const auto key = std::minmax(tet.v[a], tet.v[b]);
              auto [it, inserted] = edgeIds.emplace(key, edgeIds.size());
              tet.e[e] = it->second;
              tet.sign[e] = tet.v[a] < tet.v[b] ? 1 : -1;
              (void)inserted;
              ++e;
            }
          tets.push_back(tet);
        }
      }
  const std::size_t edgeCount = edgeIds.size();
  need(edgeCount <= 20'000, "sparse Nedelec system exceeds 20000 edge unknowns");
  std::vector<bool> constrained(edgeCount, false);
  for (const auto& [edge, id] : edgeIds) {
    const Vec a = points[edge.first], b = points[edge.second];
    constrained[id] = (std::abs(a[0]) < 1e-15 && std::abs(b[0]) < 1e-15) ||
                      (std::abs(a[0] - w) < 1e-15 && std::abs(b[0] - w) < 1e-15) ||
                      (std::abs(a[1]) < 1e-15 && std::abs(b[1]) < 1e-15) ||
                      (std::abs(a[1] - h) < 1e-15 && std::abs(b[1] - h) < 1e-15) ||
                      (std::abs(a[2]) < 1e-15 && std::abs(b[2]) < 1e-15) ||
                      (std::abs(a[2] - d) < 1e-15 && std::abs(b[2] - d) < 1e-15);
  }
  for (const auto& tet : tets)
    if (tet.pec)
      for (const auto id : tet.e) constrained[id] = true;

  Sparse stiffness(edgeCount), mass(edgeCount), conduction(edgeCount);
  for (const auto& tet : tets) {
    std::array<std::array<double, 6>, 6> localK{}, localM{}, localC{};
    std::array<std::pair<int, int>, 6> pair{};
    int e = 0;
    for (int a = 0; a < 4; ++a)
      for (int b = a + 1; b < 4; ++b) pair[e++] = {a, b};
    for (int a = 0; a < 6; ++a) {
      const auto [i, j] = pair[a];
      const Vec ca = mul(cross(tet.grad[i], tet.grad[j]), 2);
      for (int b = 0; b < 6; ++b) {
        const auto [k, l] = pair[b];
        const Vec cb = mul(cross(tet.grad[k], tet.grad[l]), 2);
        localK[a][b] = tet.volume * dot(ca, cb) / mu0;
        const double ii = (i == k) ? tet.volume / 10.0 : tet.volume / 20.0;
        const double ij = (i == l) ? tet.volume / 10.0 : tet.volume / 20.0;
        const double ji = (j == k) ? tet.volume / 10.0 : tet.volume / 20.0;
        const double jj = (j == l) ? tet.volume / 10.0 : tet.volume / 20.0;
        const double integral = dot(tet.grad[j], tet.grad[l]) * ii - dot(tet.grad[j], tet.grad[k]) * ij -
                                dot(tet.grad[i], tet.grad[l]) * ji + dot(tet.grad[i], tet.grad[k]) * jj;
        localM[a][b] = eps0 * tet.er * integral;
        localC[a][b] = tet.sigma * integral;
      }
    }
    for (int a = 0; a < 6; ++a)
      for (int b = 0; b < 6; ++b) {
        const auto gi = tet.e[a], gj = tet.e[b];
        const double sign = tet.sign[a] * tet.sign[b];
        stiffness[gi][gj] += sign * localK[a][b];
        mass[gi][gj] += sign * localM[a][b];
        conduction[gi][gj] += sign * localC[a][b];
      }
  }

  Vec sourcePoint{w * 0.5, h * 0.5, d * 0.5};
  int sourceAxis = 0;
  double amplitude = 1;
  if (args.contains("source")) {
    const auto& source = args.at("source");
    need(source.is_object(), "source must be an object");
    for (int axis = 0; axis < 3; ++axis) {
      const char *key = axis == 0 ? "x" : axis == 1 ? "y" : "z";
      sourcePoint[axis] =
        number(source, key, sourcePoint[axis] * 1000, 0, Vec{w, h, d}[axis] * 1000) * 1e-3;
    }
    const auto axis = source.value("axis", "x");
    need(axis == "x" || axis == "y" || axis == "z", "source.axis must be x, y, or z");
    sourceAxis = axis == "x" ? 0 : axis == "y" ? 1 : 2;
    amplitude = number(source, "amplitude", 1, -1e6, 1e6);
  }
  for (const auto& box : boxes) {
    if (!box.pec) continue;
    bool inside = true;
    for (std::size_t axis = 0; axis < 3; ++axis) {
      const double normalized = sourcePoint[axis] * n[axis] / Vec{w, h, d}[axis];
      inside = inside && normalized >= box.lo[axis] && normalized < box.hi[axis];
    }
    need(!inside, "FEM excitation cannot lie inside a PEC cell");
  }
  std::size_t sourceEdge = edgeCount;
  double sourceDistance = INFINITY;
  for (const auto& [edge, id] : edgeIds) {
    if (constrained[id]) continue;
    const Vec midpoint = mul(add(points[edge.first], points[edge.second]), 0.5);
    const Vec direction = sub(points[edge.second], points[edge.first]);
    if (std::abs(direction[sourceAxis]) < 1e-15) continue;
    const double distance = dot(sub(midpoint, sourcePoint), sub(midpoint, sourcePoint));
    if (distance < sourceDistance) {
      sourceDistance = distance;
      sourceEdge = id;
    }
  }
  need(sourceEdge < edgeCount, "source has no unconstrained edge aligned with its axis");
  const double analyticHz = c0 / (2 * std::sqrt(er0)) *
                            std::sqrt(std::min({1 / (w * w) + 1 / (h * h), 1 / (w * w) + 1 / (d * d),
                                                1 / (h * h) + 1 / (d * d)}));
  const double tolerance = number(args, "tolerance", 1e-8, 1e-12, 1e-2);
  std::size_t maxIterations = 2000;
  if (args.contains("maxIterations")) {
    need(args.at("maxIterations").is_number_integer(), "maxIterations must be an integer");
    const auto raw = args.at("maxIterations").get<std::int64_t>();
    need(raw >= 1 && raw <= 10000, "maxIterations must be from 1 to 10000");
    maxIterations = static_cast<std::size_t>(raw);
  }
  need(args.contains("frequenciesHz") && args.at("frequenciesHz").is_array() &&
         !args.at("frequenciesHz").empty() && args.at("frequenciesHz").size() <= 32,
       "frequenciesHz must contain 1-32 points");
  if (args.contains("slice")) need(args.at("slice").is_object(), "slice must be an object");
  const double sliceZ =
    args.contains("slice") ? number(args.at("slice"), "z", d * 500, 0, d * 1000) * 1e-3 : d * 0.5;
  const int sx = args.contains("slice") ? static_cast<int>(args.at("slice").value("nx", 16)) : 16;
  const int sy = args.contains("slice") ? static_cast<int>(args.at("slice").value("ny", 12)) : 12;
  need(sx >= 2 && sx <= 40 && sy >= 2 && sy <= 40, "slice nx/ny must be 2-40");

  Json samples = Json::array();
  std::vector<Complex> bestField;
  double peak = -1, peakHz = 0;
  for (const auto& fJson : args.at("frequenciesHz")) {
    need(fJson.is_number(), "frequency sweep values must be numeric");
    const double freq = fJson.get<double>();
    need(std::isfinite(freq) && freq > 0 && freq <= 1e11, "frequency must be positive and bounded");
    const double omega = 2 * std::numbers::pi * freq;
    Sparse system(edgeCount);
    std::vector<Complex> rhs(edgeCount);
    for (std::size_t i = 0; i < edgeCount; ++i) {
      for (const auto& [j, value] : stiffness[i]) system[i][j] += value;
      for (const auto& [j, value] : mass[i]) system[i][j] -= omega * omega * value;
      for (const auto& [j, value] : conduction[i]) system[i][j] += Complex(0, omega) * value;
    }
    rhs[sourceEdge] = amplitude;
    std::vector<std::size_t> fixed;
    for (std::size_t i = 0; i < edgeCount; ++i)
      if (constrained[i]) fixed.push_back(i);
    for (auto& row : system)
      for (const auto col : fixed) row.erase(col);
    for (std::size_t i = 0; i < edgeCount; ++i)
      if (constrained[i]) {
        system[i].clear();
        system[i][i] = 1;
        rhs[i] = 0;
      }
    const auto nnz =
      std::accumulate(system.begin(), system.end(), std::size_t{0},
                      [](std::size_t total, const auto& row) { return total + row.size(); });
    need(nnz * maxIterations * args.at("frequenciesHz").size() <= 250'000'000,
         "sparse FEM iteration budget exceeded; reduce mesh/sweep or maxIterations");
    std::unique_ptr<gpu::OpenClCsr> gpuMatrix;
    if (useOpenCl) {
      std::vector<unsigned> rowOffsets{0}, columns;
      std::vector<double> real, imag;
      columns.reserve(nnz);
      real.reserve(nnz);
      imag.reserve(nnz);
      for (const auto& row : system) {
        for (const auto& [column, value] : row) {
          need(column <= std::numeric_limits<unsigned>::max(), "CSR column index exceeds OpenCL range");
          columns.push_back(static_cast<unsigned>(column));
          real.push_back(value.real());
          imag.push_back(value.imag());
        }
        need(columns.size() <= std::numeric_limits<unsigned>::max(), "CSR offsets exceed OpenCL range");
        rowOffsets.push_back(static_cast<unsigned>(columns.size()));
      }
      gpuMatrix = std::make_unique<gpu::OpenClCsr>(rowOffsets, columns, real, imag, deviceIndex);
    }
    IterativeResult solution;
    if (gpuMatrix) {
      std::vector<Complex> diagonal(edgeCount, 1.0);
      for (std::size_t i = 0; i < edgeCount; ++i) {
        const auto found = system[i].find(i);
        if (found != system[i].end() && std::abs(found->second) > 1e-30) diagonal[i] = found->second;
      }
      const auto gpuSolution = gpuMatrix->solve(rhs, diagonal, tolerance, maxIterations);
      solution = {
        .x = gpuSolution.x, .iterations = gpuSolution.iterations, .residual = gpuSolution.residual};
    } else {
      solution =
        bicgstab(system, rhs, tolerance, maxIterations,
                 [&](const std::vector<Complex>& vector) { return multiplyCpu(system, vector); });
    }
    auto field = solution.x;
    const auto ax = multiplyCpu(system, field);
    double normResidual = 0, rhsNorm = 0, maxField = 0;
    for (std::size_t i = 0; i < edgeCount; ++i) {
      normResidual += std::norm(ax[i] - rhs[i]);
      rhsNorm += std::norm(rhs[i]);
      maxField = std::max(maxField, std::abs(field[i]));
    }
    const double residual = std::sqrt(normResidual / std::max(rhsNorm, 1e-30));
    need(std::isfinite(residual) && residual <= tolerance * 1.01, "FEM explicit residual check failed");
    if (gpuMatrix)
      need(std::abs(residual - solution.residual) <= std::max(1e-10, tolerance * 0.25),
           "OpenCL residual disagrees with CPU validation");
    samples.push_back({{"frequencyHz", freq},
                       {"peakField", maxField},
                       {"residual", residual},
                       {"iterations", solution.iterations}});
    if (maxField > peak) {
      peak = maxField;
      peakHz = freq;
      bestField = std::move(field);
    }
  }

  Json values = Json::array();
  for (int j = 0; j < sy; ++j) {
    Json row = Json::array();
    for (int i = 0; i < sx; ++i) {
      const Vec p{w * i / (sx - 1), h * j / (sy - 1), sliceZ};
      double magnitude = 0;
      for (const auto& tet : tets) {
        const Vec origin = points[tet.v[0]];
        std::array<double, 4> lambda{};
        lambda[1] = dot(tet.grad[1], sub(p, origin));
        lambda[2] = dot(tet.grad[2], sub(p, origin));
        lambda[3] = dot(tet.grad[3], sub(p, origin));
        lambda[0] = 1 - lambda[1] - lambda[2] - lambda[3];
        if (std::ranges::any_of(lambda, [](double x) { return x < -1e-8 || x > 1 + 1e-8; })) continue;
        std::array<Complex, 3> efield{};
        int edge = 0;
        for (int a = 0; a < 4; ++a)
          for (int b = a + 1; b < 4; ++b) {
            const auto basis = sub(mul(tet.grad[b], lambda[a]), mul(tet.grad[a], lambda[b]));
            for (int axis = 0; axis < 3; ++axis)
              efield[axis] += static_cast<double>(tet.sign[edge]) * bestField[tet.e[edge]] * basis[axis];
            ++edge;
          }
        magnitude = std::sqrt(std::norm(efield[0]) + std::norm(efield[1]) + std::norm(efield[2]));
        break;
      }
      row.push_back(magnitude);
    }
    values.push_back(row);
  }
  const double relative = std::abs(peakHz - analyticHz) / analyticHz;
  const bool analyticApplicable = sigma0 == 0 && std::ranges::all_of(boxes, [&](const Box& box) {
                                    return !box.pec && box.sigma == 0 && std::abs(box.er - er0) <= 1e-12;
                                  });
  return {{"samples", samples},
          {"fieldSlice", values},
          {"slice",
           {{"axis", "z"},
            {"index", static_cast<int>(std::lround(sliceZ / d * n[2]))},
            {"z", sliceZ * 1000},
            {"nx", sx},
            {"ny", sy},
            {"component", "magnitude"}}},
          {"validation",
           {{"reference", "homogeneous rectangular PEC cavity"},
            {"applicable", analyticApplicable},
            {"analyticModeHz", analyticHz},
            {"peakFrequencyHz", peakHz},
            {"relativeError", analyticApplicable ? Json(relative) : Json(nullptr)}}},
          {"mesh",
           {{"nodes", nodeCount},
            {"tetrahedra", tets.size()},
            {"edges", edgeCount},
            {"element", "first-order-nedelec-tetra"}}},
          {"solver",
           {{"method", "jacobi-bicgstab-complex"},
            {"tolerance", tolerance},
            {"maxIterations", maxIterations}}}};
}

}  // namespace

Json sparsefem(const Json& args)
{
  need(args.is_object(), "sparsefem request must be an object");
  const std::string backend = args.value("backend", std::string("cpu"));
  need(backend == "cpu" || backend == "auto" || backend == "opencl",
       "backend must be cpu, auto, or opencl");
  std::size_t deviceIndex = 0;
  if (args.contains("deviceIndex")) {
    need(args.at("deviceIndex").is_number_integer(), "deviceIndex must be a nonnegative integer");
    if (args.at("deviceIndex").is_number_unsigned()) {
      const auto index = args.at("deviceIndex").get<std::uint64_t>();
      need(index <= 1024, "deviceIndex is out of range");
      deviceIndex = static_cast<std::size_t>(index);
    } else {
      const auto index = args.at("deviceIndex").get<std::int64_t>();
      need(index >= 0 && index <= 1024, "deviceIndex is out of range");
      deviceIndex = static_cast<std::size_t>(index);
    }
  }
  Json request = args;
  request.erase("backend");
  request.erase("deviceIndex");
  const auto runCpu = [&](const std::string& fallback) {
    auto result = runSparse(request, false, 0);
    result["backend"] = "cpu";
    result["device"] = "CPU";
    if (!fallback.empty()) result["fallbackReason"] = fallback;
    return result;
  };
  if (backend == "cpu") return runCpu("");
  try {
    const auto devices = gpu::openclDevices();
    if (devices.empty()) {
      if (backend == "opencl") throw std::runtime_error("No double-precision OpenCL GPU is available");
      return runCpu("No double-precision OpenCL GPU is available");
    }
    if (deviceIndex >= devices.size()) {
      if (backend == "opencl") throw std::invalid_argument("OpenCL deviceIndex is out of range");
      return runCpu("OpenCL deviceIndex is out of range");
    }
    auto result = runSparse(request, true, deviceIndex);
    result["backend"] = "opencl";
    result["device"] = devices[deviceIndex];
    return result;
  } catch (const std::exception& error) {
    if (backend == "opencl") throw;
    return runCpu(error.what());
  }
}

}  // namespace scadagent::eda
