#include "agent.h"
#include <cstddef>
#include <stdexcept>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace scadagent {
namespace {

constexpr std::size_t kMaxNodes = 512;
constexpr std::size_t kMaxVoltageSources = 128;
constexpr std::size_t kMaxComponents = 2048;
constexpr std::size_t kMaxSteps = 100000;
constexpr std::uint64_t kMaxSolveWork = 500000000;
constexpr std::uint64_t kMaxSampleNodeValues = 250000;
constexpr std::size_t kMaxNameLength = 128;
constexpr double kPivotTolerance = 1e-12;

struct Element {
  std::string name;
  std::string type;
  std::string a;
  std::string b;
  double value;
  std::size_t ia;
  std::size_t ib;
};

double finite_number(const Json& value, const std::string& where)
{
  if (!value.is_number()) {
    throw std::invalid_argument(where + " must be a number");
  }
  const double number = value.get<double>();
  if (!std::isfinite(number)) {
    throw std::invalid_argument(where + " must be finite");
  }
  return number;
}

std::vector<double> solve_linear(std::vector<std::vector<double>> matrix, std::vector<double> rhs,
                                 const std::vector<std::string>& node_names)
{
  const std::size_t n = rhs.size();
  std::vector<double> row_scale(n, 0.0);
  for (std::size_t i = 0; i < n; ++i) {
    for (const double value : matrix[i]) row_scale[i] = std::max(row_scale[i], std::abs(value));
  }

  for (std::size_t col = 0; col < n; ++col) {
    std::size_t pivot = col;
    double score = -1.0;
    for (std::size_t row = col; row < n; ++row) {
      const double candidate = row_scale[row] == 0.0 ? 0.0 : std::abs(matrix[row][col]) / row_scale[row];
      if (candidate > score) {
        score = candidate;
        pivot = row;
      }
    }
    if (score <= kPivotTolerance || !std::isfinite(matrix[pivot][col])) {
      std::ostringstream message;
      message << "singular circuit matrix near ";
      if (col < node_names.size()) message << "node '" << node_names[col] << "'";
      else message << "voltage-source constraint " << (col - node_names.size() + 1);
      throw std::invalid_argument(message.str());
    }
    if (pivot != col) {
      std::swap(matrix[pivot], matrix[col]);
      std::swap(rhs[pivot], rhs[col]);
      std::swap(row_scale[pivot], row_scale[col]);
    }
    const double diagonal = matrix[col][col];
    for (std::size_t row = col + 1; row < n; ++row) {
      const double factor = matrix[row][col] / diagonal;
      if (factor == 0.0) continue;
      matrix[row][col] = 0.0;
      for (std::size_t j = col + 1; j < n; ++j) matrix[row][j] -= factor * matrix[col][j];
      rhs[row] -= factor * rhs[col];
    }
  }

  std::vector<double> result(n, 0.0);
  for (std::size_t reverse = n; reverse > 0; --reverse) {
    const std::size_t row = reverse - 1;
    double value = rhs[row];
    for (std::size_t col = row + 1; col < n; ++col) value -= matrix[row][col] * result[col];
    result[row] = value / matrix[row][row];
    if (!std::isfinite(result[row])) throw std::invalid_argument("circuit solution is not finite");
  }
  return result;
}

}  // namespace

Json simulate(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("simulation arguments must be an object");
  if (!args.contains("components") || !args["components"].is_array()) {
    throw std::invalid_argument("components must be an array");
  }

  const bool has_step = args.contains("step");
  const bool has_steps = args.contains("steps");
  if (has_step != has_steps) throw std::invalid_argument("step and steps must be provided together");
  double step = 0.0;
  std::size_t steps = 0;
  if (has_step) {
    step = finite_number(args["step"], "step");
    if (step <= 0.0) throw std::invalid_argument("step must be greater than zero");
    if (!args["steps"].is_number_unsigned() && !args["steps"].is_number_integer()) {
      throw std::invalid_argument("steps must be a positive integer");
    }
    std::uint64_t raw_steps = 0;
    if (args["steps"].is_number_unsigned()) {
      raw_steps = args["steps"].get<std::uint64_t>();
    } else {
      const auto signed_steps = args["steps"].get<std::int64_t>();
      if (signed_steps <= 0) throw std::invalid_argument("steps must be between 1 and 100000");
      raw_steps = static_cast<std::uint64_t>(signed_steps);
    }
    if (raw_steps == 0 || raw_steps > kMaxSteps) {
      throw std::invalid_argument("steps must be between 1 and 100000");
    }
    steps = static_cast<std::size_t>(raw_steps);
    if (!std::isfinite(step * static_cast<double>(steps))) {
      throw std::invalid_argument("step multiplied by steps must be finite");
    }
  }
  if (args["components"].size() > kMaxComponents) {
    throw std::invalid_argument("components must not exceed 2048 elements");
  }

  std::vector<Element> elements;
  std::unordered_map<std::string, std::size_t> node_index;
  std::vector<std::string> node_names;
  std::unordered_map<std::string, bool> component_names;
  const auto intern_node = [&](const std::string& name) -> std::size_t {
    if (name == "0") return std::numeric_limits<std::size_t>::max();
    const auto found = node_index.find(name);
    if (found != node_index.end()) return found->second;
    if (node_names.size() >= kMaxNodes)
      throw std::invalid_argument("circuit exceeds 512 non-ground nodes");
    const std::size_t index = node_names.size();
    node_names.push_back(name);
    node_index.emplace(name, index);
    return index;
  };

  std::size_t voltage_sources = 0;
  for (std::size_t position = 0; position < args["components"].size(); ++position) {
    const Json& item = args["components"][position];
    const std::string prefix = "components[" + std::to_string(position) + "]";
    if (!item.is_object()) throw std::invalid_argument(prefix + " must be an object");
    for (const char *key : {"name", "type", "a", "b", "value"}) {
      if (!item.contains(key)) throw std::invalid_argument(prefix + " is missing '" + key + "'");
    }
    if (!item["name"].is_string() || !item["type"].is_string() || !item["a"].is_string() ||
        !item["b"].is_string()) {
      throw std::invalid_argument(prefix + " name, type, a, and b must be strings");
    }
    Element element{.name = item["name"].get<std::string>(),
                    .type = item["type"].get<std::string>(),
                    .a = item["a"].get<std::string>(),
                    .b = item["b"].get<std::string>(),
                    .value = finite_number(item["value"], prefix + ".value"),
                    .ia = 0,
                    .ib = 0};
    if (element.name.empty()) throw std::invalid_argument(prefix + ".name must not be empty");
    if (element.name.size() > kMaxNameLength || element.a.size() > kMaxNameLength ||
        element.b.size() > kMaxNameLength) {
      throw std::invalid_argument(prefix + " names must not exceed 128 bytes");
    }
    if (component_names.count(element.name))
      throw std::invalid_argument("duplicate component name '" + element.name + "'");
    component_names.emplace(element.name, true);
    if (element.a.empty() || element.b.empty())
      throw std::invalid_argument(prefix + " node names must not be empty");
    if (element.a == element.b)
      throw std::invalid_argument(prefix + " terminals must be different nodes");
    if (element.type != "R" && element.type != "C" && element.type != "I" && element.type != "V") {
      throw std::invalid_argument(prefix + ".type must be R, C, I, or V");
    }
    if ((element.type == "R" || element.type == "C") && element.value <= 0.0) {
      throw std::invalid_argument(element.name + " value must be greater than zero");
    }
    if (element.type == "V" && ++voltage_sources > kMaxVoltageSources) {
      throw std::invalid_argument("circuit exceeds 128 voltage sources");
    }
    element.ia = intern_node(element.a);
    element.ib = intern_node(element.b);
    elements.push_back(std::move(element));
  }

  if (elements.empty()) throw std::invalid_argument("components must not be empty");
  const std::size_t node_count = node_names.size();
  const std::size_t dimension = node_count + voltage_sources;
  const std::uint64_t run_count = has_step ? steps : 1;
  if (static_cast<std::uint64_t>(dimension) * dimension * dimension * run_count > kMaxSolveWork) {
    throw std::invalid_argument("requested simulation exceeds the solver work limit");
  }
  if (has_step && static_cast<std::uint64_t>(node_count) * run_count > kMaxSampleNodeValues) {
    throw std::invalid_argument("requested transient exceeds the sample memory limit");
  }
  std::vector<double> previous_cap_voltage(elements.size(), 0.0);
  std::vector<double> final_solution;
  Json samples = Json::array();

  const auto node_voltage = [&](const std::vector<double>& solution, std::size_t index) {
    return index == std::numeric_limits<std::size_t>::max() ? 0.0 : solution[index];
  };
  for (std::size_t sample = 0; sample < run_count; ++sample) {
    std::vector<std::vector<double>> matrix(dimension, std::vector<double>(dimension, 0.0));
    std::vector<double> rhs(dimension, 0.0);
    std::size_t voltage_index = 0;
    for (std::size_t ei = 0; ei < elements.size(); ++ei) {
      const Element& element = elements[ei];
      const bool a_ground = element.ia == std::numeric_limits<std::size_t>::max();
      const bool b_ground = element.ib == std::numeric_limits<std::size_t>::max();
      if (element.type == "R" || (element.type == "C" && has_step)) {
        const double conductance = element.type == "R" ? 1.0 / element.value : element.value / step;
        if (!a_ground) matrix[element.ia][element.ia] += conductance;
        if (!b_ground) matrix[element.ib][element.ib] += conductance;
        if (!a_ground && !b_ground) {
          matrix[element.ia][element.ib] -= conductance;
          matrix[element.ib][element.ia] -= conductance;
        }
        if (element.type == "C") {
          const double history = conductance * previous_cap_voltage[ei];
          if (!a_ground) rhs[element.ia] += history;
          if (!b_ground) rhs[element.ib] -= history;
        }
      } else if (element.type == "I") {
        if (!a_ground) rhs[element.ia] -= element.value;
        if (!b_ground) rhs[element.ib] += element.value;
      } else if (element.type == "V") {
        const std::size_t branch = node_count + voltage_index++;
        if (!a_ground) {
          matrix[element.ia][branch] += 1.0;
          matrix[branch][element.ia] += 1.0;
        }
        if (!b_ground) {
          matrix[element.ib][branch] -= 1.0;
          matrix[branch][element.ib] -= 1.0;
        }
        rhs[branch] = element.value;
      }
    }
    for (std::size_t row = 0; row < dimension; ++row) {
      if (!std::isfinite(rhs[row]))
        throw std::invalid_argument("circuit matrix contains a non-finite value");
      for (const double value : matrix[row]) {
        if (!std::isfinite(value))
          throw std::invalid_argument("circuit matrix contains a non-finite value");
      }
    }
    final_solution = solve_linear(std::move(matrix), std::move(rhs), node_names);
    if (has_step) {
      Json voltages = Json::object();
      voltages["0"] = 0.0;
      for (std::size_t ni = 0; ni < node_count; ++ni) voltages[node_names[ni]] = final_solution[ni];
      samples.push_back(
        Json{{"time", step * static_cast<double>(sample + 1)}, {"voltages", std::move(voltages)}});
      for (std::size_t ei = 0; ei < elements.size(); ++ei) {
        if (elements[ei].type == "C") {
          previous_cap_voltage[ei] = node_voltage(final_solution, elements[ei].ia) -
                                     node_voltage(final_solution, elements[ei].ib);
        }
      }
    }
  }

  Json voltages = Json::object();
  voltages["0"] = 0.0;
  for (std::size_t ni = 0; ni < node_count; ++ni) voltages[node_names[ni]] = final_solution[ni];
  Json currents = Json::object();
  std::size_t voltage_index = 0;
  for (const auto& element : elements) {
    const double va = node_voltage(final_solution, element.ia);
    const double vb = node_voltage(final_solution, element.ib);
    double current = 0.0;
    if (element.type == "R") current = (va - vb) / element.value;
    else if (element.type == "C" && has_step)
      current = 0.0;  // Filled from consecutive transient samples below.
    else if (element.type == "I") current = element.value;
    else if (element.type == "V") current = final_solution[node_count + voltage_index++];
    currents[element.name] = current;
  }
  if (has_step) {
    // Recover the final capacitor current from the last two stored node voltages.
    for (std::size_t ei = 0; ei < elements.size(); ++ei) {
      if (elements[ei].type != "C") continue;
      const double final_v = previous_cap_voltage[ei];
      double prior_v = 0.0;
      if (steps > 1) {
        const Json& prior = samples[samples.size() - 2]["voltages"];
        prior_v = prior.value(elements[ei].a, 0.0) - prior.value(elements[ei].b, 0.0);
      }
      currents[elements[ei].name] = elements[ei].value / step * (final_v - prior_v);
    }
  }

  for (auto it = voltages.begin(); it != voltages.end(); ++it) {
    if (!it.value().is_number() || !std::isfinite(it.value().get<double>())) {
      throw std::invalid_argument("circuit solution contains a non-finite voltage");
    }
  }
  for (auto it = currents.begin(); it != currents.end(); ++it) {
    if (!std::isfinite(it.value().get<double>())) {
      throw std::invalid_argument("circuit solution contains a non-finite current");
    }
  }

  Json result{{"voltages", std::move(voltages)}, {"currents", std::move(currents)}};
  if (has_step) result["samples"] = std::move(samples);
  return result;
}

}  // namespace scadagent
