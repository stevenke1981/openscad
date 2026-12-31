#include "nonlinear.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::eda {
namespace {

constexpr double kTemperatureK = 300.15;
constexpr double kBoltzmannOverCharge = 8.617333262145e-5;
constexpr double kThermalVoltage = kTemperatureK * kBoltzmannOverCharge;
constexpr std::size_t kMaxNodes = 512;
constexpr std::size_t kMaxComponents = 2048;
constexpr std::size_t kMaxBranches = 128;
constexpr std::size_t kMaxSamples = 100000;
constexpr std::uint64_t kMaxWork = 500000000;
constexpr std::uint64_t kMaxStoredValues = 250000;
constexpr std::size_t kMaxNewtonIterations = 100;
constexpr std::size_t kGround = std::numeric_limits<std::size_t>::max();

std::string lower(std::string text)
{
  for (char& c : text)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return text;
}

double number(const Json& object, const char *key, const std::string& context, bool optional = false,
              double fallback = 0)
{
  if (!object.contains(key)) {
    if (optional) return fallback;
    throw std::invalid_argument(context + " requires '" + key + "'");
  }
  if (!object[key].is_number()) throw std::invalid_argument(context + "." + key + " must be numeric");
  const double value = object[key].get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument(context + "." + key + " must be finite");
  return value;
}

std::string text(const Json& object, const char *key, const std::string& context)
{
  if (!object.contains(key) || !object[key].is_string())
    throw std::invalid_argument(context + " requires string '" + key + "'");
  auto value = object[key].get<std::string>();
  if (value.empty() || value.size() > 128 || value.find_first_of("\r\n") != std::string::npos ||
      value.find('\0') != std::string::npos)
    throw std::invalid_argument(context + "." + key + " must be a 1-128 byte name");
  return value;
}

struct Element {
  std::string name, type, a, b;
  double value = 0, saturation = 1e-14, emission = 1;
  std::size_t ia = kGround, ib = kGround, branch = kGround;
};

struct Residual {
  double kcl = 0, kvl = 0;
  std::vector<double> kcl_rows, kvl_rows;
};

std::pair<double, double> diode_iv(const Element& diode, double voltage)
{
  const double vt = diode.emission * kThermalVoltage;
  const double exponent = voltage / vt;
  const double exponential = std::exp(exponent);
  const double current = diode.saturation * std::expm1(exponent);
  const double conductance = diode.saturation / vt * exponential;
  if (!std::isfinite(current) || !std::isfinite(conductance))
    throw std::invalid_argument("Shockley model overflow for diode " + diode.name);
  return {current, conductance};
}

struct LinearSolution {
  std::vector<double> x;
};

LinearSolution solve_linear(std::vector<std::vector<double>> matrix, std::vector<double> rhs,
                            const std::vector<std::string>& nodes,
                            const std::vector<std::string>& branches)
{
  const std::size_t n = rhs.size();
  std::vector<double> scale(n, 0.0);
  for (std::size_t r = 0; r < n; ++r)
    for (double const value : matrix[r]) scale[r] = std::max(scale[r], std::abs(value));
  for (std::size_t col = 0; col < n; ++col) {
    std::size_t pivot = col;
    double best = -1;
    for (std::size_t row = col; row < n; ++row) {
      const double ratio = scale[row] == 0 ? 0 : std::abs(matrix[row][col]) / scale[row];
      if (ratio > best) {
        best = ratio;
        pivot = row;
      }
    }
    if (best < 1e-14) {
      throw std::invalid_argument(col < nodes.size()
                                    ? "nonlinear MNA singular KCL at node " + nodes[col]
                                    : "nonlinear MNA singular KVL at " + branches[col - nodes.size()]);
    }
    if (pivot != col) {
      std::swap(matrix[pivot], matrix[col]);
      std::swap(rhs[pivot], rhs[col]);
      std::swap(scale[pivot], scale[col]);
    }
    const double diagonal = matrix[col][col];
    for (std::size_t row = col + 1; row < n; ++row) {
      const double factor = matrix[row][col] / diagonal;
      if (factor == 0) continue;
      matrix[row][col] = 0;
      for (std::size_t j = col + 1; j < n; ++j) matrix[row][j] -= factor * matrix[col][j];
      rhs[row] -= factor * rhs[col];
    }
  }
  std::vector<double> x(n);
  for (std::size_t rev = n; rev > 0; --rev) {
    const auto row = rev - 1;
    double value = rhs[row];
    for (std::size_t col = row + 1; col < n; ++col) value -= matrix[row][col] * x[col];
    x[row] = value / matrix[row][row];
    if (!std::isfinite(x[row])) throw std::invalid_argument("nonlinear MNA solution is non-finite");
  }
  return {std::move(x)};
}

}  // namespace

Json nonlinear(const Json& args)
{
  if (!args.is_object() || !args.contains("components") || !args["components"].is_array() ||
      args["components"].empty())
    throw std::invalid_argument("nonlinear MNA requires a non-empty components array");
  const Json& input = args["components"];
  if (input.size() > kMaxComponents)
    throw std::invalid_argument("nonlinear MNA supports at most 2048 components");
  if (args.contains("step") || args.contains("steps"))
    throw std::invalid_argument("nonlinear diode solver supports OP and DC sweep only");

  std::vector<Element> elements;
  std::unordered_map<std::string, std::size_t> node_ids;
  std::unordered_map<std::string, bool> component_ids;
  std::vector<std::string> nodes;
  auto const intern = [&](const std::string& name) {
    if (name == "0") return kGround;
    const auto key = lower(name);
    if (const auto found = node_ids.find(key); found != node_ids.end()) return found->second;
    if (nodes.size() >= kMaxNodes)
      throw std::invalid_argument("nonlinear MNA supports at most 512 non-ground nodes");
    const auto id = nodes.size();
    nodes.push_back(key);
    node_ids.emplace(key, id);
    return id;
  };
  std::size_t branch_count = 0;
  for (std::size_t index = 0; index < input.size(); ++index) {
    const Json& item = input[index];
    const std::string context = "components[" + std::to_string(index) + "]";
    if (!item.is_object()) throw std::invalid_argument(context + " must be an object");
    Element e;
    e.name = lower(text(item, "name", context));
    e.type = text(item, "type", context);
    e.a = text(item, "a", context);
    e.b = text(item, "b", context);
    if (item.contains("waveform"))
      throw std::invalid_argument(context + " waveform requires the transient solver");
    if (e.type != "R" && e.type != "L" && e.type != "C" && e.type != "V" && e.type != "I" &&
        e.type != "D")
      throw std::invalid_argument(context + ".type must be R, L, C, V, I, or D");
    if (!component_ids.emplace(e.name, true).second)
      throw std::invalid_argument("duplicate component " + e.name);
    if (lower(e.a) == lower(e.b)) throw std::invalid_argument(context + " terminals must differ");
    e.ia = intern(e.a);
    e.ib = intern(e.b);
    if (e.type == "D") {
      const std::string model = item.contains("model") ? lower(text(item, "model", context)) : "diode";
      const bool custom = item.contains("is") && item.contains("n");
      if (model != "diode" && !custom)
        throw std::invalid_argument("unknown diode model requires explicit is and n parameters");
      e.saturation = number(item, "is", context, true, 1e-14);
      e.emission = number(item, "n", context, true, 1.0);
      if (e.saturation <= 0 || e.emission <= 0)
        throw std::invalid_argument(context + " Shockley is and n must be positive");
    } else {
      e.value = number(item, "value", context);
      if ((e.type == "R" || e.type == "L" || e.type == "C") && e.value <= 0)
        throw std::invalid_argument(context + " passive value must be positive");
    }
    if (e.type == "V" || e.type == "L") {
      if (++branch_count > kMaxBranches)
        throw std::invalid_argument("nonlinear MNA supports at most 128 V/L branches");
    }
    elements.push_back(std::move(e));
  }
  branch_count = 0;
  for (auto& e : elements) {
    if (e.type == "V" || e.type == "L") e.branch = nodes.size() + branch_count++;
  }

  std::size_t iteration_limit = kMaxNewtonIterations;
  if (args.contains("iterations")) {
    const double value = number(args, "iterations", "args");
    if (std::floor(value) != value || value < 1 || value > kMaxNewtonIterations)
      throw std::invalid_argument("iterations must be an integer from 1 to 100");
    iteration_limit = static_cast<std::size_t>(value);
  }
  double requested_damping = 1.0;
  if (args.contains("damping")) {
    requested_damping = number(args, "damping", "args");
    if (requested_damping <= 0 || requested_damping > 1)
      throw std::invalid_argument("damping must be greater than zero and at most one");
  }

  std::string sweep_source;
  double start = 0, stop = 0, step = 0;
  std::size_t sample_count = 1;
  if (args.contains("sweep")) {
    const auto& sweep = args["sweep"];
    if (!sweep.is_object() || !sweep.contains("type") || sweep["type"] != "dc")
      throw std::invalid_argument("nonlinear sweep supports type 'dc' only");
    sweep_source = lower(text(sweep, "source", "sweep"));
    start = number(sweep, "start", "sweep");
    stop = number(sweep, "stop", "sweep");
    step = number(sweep, "step", "sweep");
    if (step == 0 || (stop - start) * step < 0)
      throw std::invalid_argument("DC sweep step direction is invalid");
    const auto source =
      std::ranges::find_if(elements, [&](const Element& e) { return e.name == sweep_source; });
    if (source == elements.end() || (source->type != "V" && source->type != "I"))
      throw std::invalid_argument("DC sweep source must name a V or I source");
    const double count = std::floor(std::abs((stop - start) / step) + 1e-10) + 1;
    if (!std::isfinite(count) || count > kMaxSamples ||
        std::abs(start + (count - 1) * step - stop) > 1e-8 * std::max(1.0, std::abs(stop)))
      throw std::invalid_argument("DC sweep stop must land on a bounded step grid");
    sample_count = static_cast<std::size_t>(count);
  }
  const std::uint64_t dimension = nodes.size() + branch_count;
  if (dimension == 0 || dimension * dimension * dimension * sample_count > kMaxWork ||
      sample_count * (nodes.size() + branch_count + elements.size()) > kMaxStoredValues)
    throw std::invalid_argument("nonlinear MNA request exceeds bounded solve work or result storage");

  std::vector<double> solution(dimension, 0.0);
  for (const auto& e : elements) {
    if (e.type == "V" && e.ib == kGround) solution[e.ia] = e.value;
    if (e.type == "V" && e.ia == kGround) solution[e.ib] = -e.value;
    if (e.type == "D") {
      if (e.ia != kGround && e.ib == kGround) solution[e.ia] = 0.65;
      else if (e.ia == kGround && e.ib != kGround) solution[e.ib] = -0.65;
      else if (e.ia != kGround && e.ib != kGround && solution[e.ia] == solution[e.ib])
        solution[e.ia] += 0.65;
    }
  }
  std::uint64_t work = 0;
  Json samples = Json::array();
  double max_kcl = 0, max_kvl = 0;

  const auto analyze = [&](double sweep_value) -> std::pair<std::vector<double>, Residual> {
    auto const residual_of = [&](const std::vector<double>& x) {
      Residual r;
      r.kcl_rows.assign(nodes.size(), 0.0);
      r.kvl_rows.assign(branch_count, 0.0);
      auto const voltage = [&](std::size_t n) { return n == kGround ? 0.0 : x[n]; };
      for (const auto& e : elements) {
        const double vd = voltage(e.ia) - voltage(e.ib);
        double current = 0;
        if (e.type == "R") current = vd / e.value;
        else if (e.type == "D") current = diode_iv(e, vd).first;
        else if (e.type == "I") current = e.name == sweep_source ? sweep_value : e.value;
        else if (e.type == "V" || e.type == "L") current = x[e.branch];
        if (e.ia != kGround) r.kcl_rows[e.ia] += current;
        if (e.ib != kGround) r.kcl_rows[e.ib] -= current;
        if (e.type == "V") {
          const double source = e.name == sweep_source ? sweep_value : e.value;
          r.kvl_rows[e.branch - nodes.size()] = vd - source;
        } else if (e.type == "L") r.kvl_rows[e.branch - nodes.size()] = vd;
      }
      for (double const value : r.kcl_rows) r.kcl = std::max(r.kcl, std::abs(value));
      for (double const value : r.kvl_rows) r.kvl = std::max(r.kvl, std::abs(value));
      return r;
    };

    for (std::size_t iteration = 0; iteration < iteration_limit; ++iteration) {
      const auto old_residual = residual_of(solution);
      // Even a zero residual can describe a floating circuit. Always factor
      // the Jacobian and test the update before declaring convergence.
      work += dimension * dimension * dimension;
      if (work > kMaxWork) throw std::invalid_argument("nonlinear MNA iteration work limit exceeded");
      std::vector<std::vector<double>> matrix(dimension, std::vector<double>(dimension, 0.0));
      std::vector<double> rhs(dimension, 0.0);
      auto const stamp_y = [&](std::size_t a, std::size_t b, double g) {
        if (a != kGround) matrix[a][a] += g;
        if (b != kGround) matrix[b][b] += g;
        if (a != kGround && b != kGround) {
          matrix[a][b] -= g;
          matrix[b][a] -= g;
        }
      };
      auto const stamp_branch = [&](std::size_t a, std::size_t b, std::size_t branch, double source) {
        if (a != kGround) {
          matrix[a][branch] += 1;
          matrix[branch][a] += 1;
        }
        if (b != kGround) {
          matrix[b][branch] -= 1;
          matrix[branch][b] -= 1;
        }
        rhs[branch] += source;
      };
      for (const auto& e : elements) {
        const double vd =
          (e.ia == kGround ? 0 : solution[e.ia]) - (e.ib == kGround ? 0 : solution[e.ib]);
        if (e.type == "R") stamp_y(e.ia, e.ib, 1.0 / e.value);
        else if (e.type == "D") {
          const auto [current, conductance] = diode_iv(e, vd);
          const double equivalent = current - conductance * vd;
          stamp_y(e.ia, e.ib, conductance);
          if (e.ia != kGround) rhs[e.ia] -= equivalent;
          if (e.ib != kGround) rhs[e.ib] += equivalent;
        } else if (e.type == "I") {
          const double current = e.name == sweep_source ? sweep_value : e.value;
          if (e.ia != kGround) rhs[e.ia] -= current;
          if (e.ib != kGround) rhs[e.ib] += current;
        } else if (e.type == "V") {
          const double source = e.name == sweep_source ? sweep_value : e.value;
          stamp_branch(e.ia, e.ib, e.branch, source);
        } else if (e.type == "L") stamp_branch(e.ia, e.ib, e.branch, 0);
      }
      for (std::size_t r = 0; r < dimension; ++r) {
        if (!std::isfinite(rhs[r])) throw std::invalid_argument("nonlinear MNA produced non-finite RHS");
        for (double const value : matrix[r])
          if (!std::isfinite(value))
            throw std::invalid_argument("nonlinear MNA produced non-finite matrix");
      }
      const auto linear = solve_linear(std::move(matrix), std::move(rhs), nodes, [&] {
        std::vector<std::string> names;
        for (const auto& e : elements)
          if (e.type == "V" || e.type == "L") names.push_back(e.name);
        return names;
      }());
      double max_diode_delta = 0;
      for (const auto& e : elements)
        if (e.type == "D") {
          const double before =
            (e.ia == kGround ? 0 : solution[e.ia]) - (e.ib == kGround ? 0 : solution[e.ib]);
          const double after =
            (e.ia == kGround ? 0 : linear.x[e.ia]) - (e.ib == kGround ? 0 : linear.x[e.ib]);
          max_diode_delta = std::max(max_diode_delta, std::abs(after - before));
        }
      double alpha = std::min(requested_damping, max_diode_delta > 0.25 ? 0.25 / max_diode_delta : 1.0);
      const double old_norm = std::max(old_residual.kcl / 1e-10, old_residual.kvl / 1e-8);
      bool accepted = false;
      std::vector<double> candidate(dimension);
      Residual candidate_residual;
      for (int trial = 0; trial < 16; ++trial) {
        for (std::size_t j = 0; j < dimension; ++j)
          candidate[j] = solution[j] + alpha * (linear.x[j] - solution[j]);
        candidate_residual = residual_of(candidate);
        const double norm = std::max(candidate_residual.kcl / 1e-10, candidate_residual.kvl / 1e-8);
        if (norm < old_norm || (candidate_residual.kcl <= 1e-10 && candidate_residual.kvl <= 1e-8)) {
          accepted = true;
          break;
        }
        alpha *= 0.5;
      }
      if (!accepted)
        throw std::invalid_argument("Shockley Newton damping failed to reduce KCL/KVL residual");
      double delta = 0;
      for (std::size_t j = 0; j < dimension; ++j)
        delta = std::max(delta, std::abs(candidate[j] - solution[j]));
      solution = std::move(candidate);
      if (candidate_residual.kcl <= 1e-10 && candidate_residual.kvl <= 1e-8 && delta <= 1e-9)
        return {solution, candidate_residual};
    }
    const auto residual = residual_of(solution);
    throw std::invalid_argument("Shockley Newton failed to converge after " +
                                std::to_string(iteration_limit) +
                                " iterations (KCL=" + std::to_string(residual.kcl) +
                                ", KVL=" + std::to_string(residual.kvl) + ")");
  };

  for (std::size_t sample_index = 0; sample_index < sample_count; ++sample_index) {
    const double sweep_value = args.contains("sweep") ? start + sample_index * step : 0.0;
    auto [x, residual] = analyze(sweep_value);
    max_kcl = std::max(max_kcl, residual.kcl);
    max_kvl = std::max(max_kvl, residual.kvl);
    Json voltages = Json::object();
    voltages["0"] = 0.0;
    for (std::size_t i = 0; i < nodes.size(); ++i) voltages[nodes[i]] = x[i];
    Json currents = Json::object();
    for (const auto& e : elements) {
      const double va = e.ia == kGround ? 0 : x[e.ia];
      const double vb = e.ib == kGround ? 0 : x[e.ib];
      double current = 0;
      if (e.type == "R") current = (va - vb) / e.value;
      else if (e.type == "D") current = diode_iv(e, va - vb).first;
      else if (e.type == "I") current = e.name == sweep_source ? sweep_value : e.value;
      else if (e.type == "V" || e.type == "L") current = x[e.branch];
      if (!std::isfinite(current))
        throw std::invalid_argument("nonlinear current is non-finite for " + e.name);
      currents[e.name] = current;
    }
    samples.push_back({{"sweep", args.contains("sweep") ? sweep_value : 0.0},
                       {"voltages", std::move(voltages)},
                       {"currents", std::move(currents)}});
  }
  Json sweep_result = Json::object();
  if (args.contains("sweep"))
    sweep_result = {
      {"type", "dc"}, {"source", sweep_source}, {"start", start}, {"stop", stop}, {"step", step}};
  return Json{{"analysis", "dc"},
              {"backend", "nonlinear"},
              {"sweep", std::move(sweep_result)},
              {"samples", std::move(samples)},
              {"residuals", {{"maxKcl", max_kcl}, {"maxKvl", max_kvl}}}};
}

}  // namespace scadagent::eda
