#include "agent.h"
#include <exception>
#include "transient.h"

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

namespace scadagent::eda {
namespace {

constexpr double kTemperature = 300.15;
constexpr double kVt = 8.617333262145e-5 * kTemperature;
constexpr std::size_t kGround = std::numeric_limits<std::size_t>::max();
constexpr std::size_t kMaxNodes = 512, kMaxElements = 2048, kMaxBranches = 128, kMaxSamples = 100000;
constexpr std::size_t kDefaultMaxSubsteps = 200000, kAbsoluteMaxSubsteps = 1000000;
constexpr std::uint64_t kMaxStoredValues = 250000, kMaxLinearWork = 1000000000;
constexpr std::size_t kMaxNewtonIterations = 100;

std::string lower(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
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

std::string name_field(const Json& object, const char *key, const std::string& context)
{
  if (!object.contains(key) || !object[key].is_string())
    throw std::invalid_argument(context + " requires string '" + key + "'");
  std::string result = object[key].get<std::string>();
  if (result.empty() || result.size() > 128 || result.find_first_of("\r\n") != std::string::npos ||
      result.find('\0') != std::string::npos)
    throw std::invalid_argument(context + "." + key + " must be a 1-128 byte name");
  return result;
}

struct Wave {
  std::string kind;
  double low = 0, high = 0, delay = 0, rise = 0, fall = 0, width = 0, period = 0;
  double offset = 0, amplitude = 0, frequency = 0, damping = 0, phase = 0;
};

struct Element {
  std::string name, type, model;
  std::vector<std::string> pin_names;
  std::vector<std::size_t> pins;
  std::vector<double> params;
  double value = 0;
  Wave wave;
  std::size_t branch = kGround;
};

Wave parse_wave(const Json& item, const std::string& context)
{
  Wave w;
  if (!item.contains("waveform")) return w;
  const Json& json = item["waveform"];
  if (!json.is_object() || !json.contains("type") || !json["type"].is_string())
    throw std::invalid_argument(context + ".waveform requires a type");
  w.kind = json["type"].get<std::string>();
  if (w.kind == "pulse") {
    w.low = number(json, "low", context);
    w.high = number(json, "high", context);
    w.delay = number(json, "delay", context);
    w.rise = number(json, "rise", context);
    w.fall = number(json, "fall", context);
    w.width = number(json, "width", context);
    w.period = number(json, "period", context);
    if (w.delay < 0 || w.rise < 0 || w.fall < 0 || w.width < 0 || w.period <= 0 ||
        w.rise + w.width + w.fall > w.period)
      throw std::invalid_argument(context + " has invalid PULSE timing");
  } else if (w.kind == "sin") {
    w.offset = number(json, "offset", context);
    w.amplitude = number(json, "amplitude", context);
    w.frequency = number(json, "frequency", context);
    w.delay = number(json, "delay", context);
    w.damping = number(json, "damping", context);
    w.phase = number(json, "phase", context);
    if (w.frequency < 0 || w.delay < 0 || w.damping < 0)
      throw std::invalid_argument(context + " has invalid SIN timing");
  } else throw std::invalid_argument(context + " waveform type must be pulse or sin");
  return w;
}

double source_value(const Element& e, double time)
{
  const Wave& w = e.wave;
  if (w.kind.empty()) return e.value;
  if (w.kind == "pulse") {
    if (time < w.delay) return w.low;
    const double phase = std::fmod(time - w.delay, w.period);
    if (w.rise > 0 && phase < w.rise) return w.low + (w.high - w.low) * phase / w.rise;
    if (phase < w.rise + w.width) return w.high;
    if (w.fall > 0 && phase < w.rise + w.width + w.fall)
      return w.high + (w.low - w.high) * (phase - w.rise - w.width) / w.fall;
    return w.low;
  }
  const double phase = w.phase * std::acos(-1.0) / 180.0;
  if (time < w.delay) return w.offset + w.amplitude * std::sin(phase);
  const double t = time - w.delay;
  return w.offset + w.amplitude * std::exp(-w.damping * t) *
                      std::sin(2 * std::acos(-1.0) * w.frequency * t + phase);
}

struct DeviceEval {
  std::vector<double> current;
  std::vector<std::vector<double>> jacobian;
};

DeviceEval evaluate_device(const Element& e, const std::vector<double>& x)
{
  const auto voltage = [&](std::size_t p) { return p == kGround ? 0.0 : x[p]; };
  const std::size_t n = e.pins.size();
  DeviceEval out{.current = std::vector<double>(n, 0),
                 .jacobian = std::vector<std::vector<double>>(n, std::vector<double>(n, 0))};
  if (e.type == "D") {
    const double vd = voltage(e.pins[0]) - voltage(e.pins[1]);
    const double is = e.params[0], vt = e.params[1] * kVt;
    const double exponential = std::exp(std::clamp(vd / vt, -100.0, 80.0));
    const double current = is * (exponential - 1), g = is / vt * exponential;
    out.current[0] = current;
    out.current[1] = -current;
    out.jacobian[0][0] = g;
    out.jacobian[0][1] = -g;
    out.jacobian[1][0] = -g;
    out.jacobian[1][1] = g;
  } else if (e.type == "Q") {
    const double polarity = e.model == "pnp" ? -1.0 : 1.0;
    const double vc = polarity * voltage(e.pins[0]), vb = polarity * voltage(e.pins[1]),
                 ve = polarity * voltage(e.pins[2]);
    const double is = e.params[0], bf = e.params[1], br = e.params[2],
                 vaf = e.params.size() > 3 ? e.params[3] : 0.0, vt = kVt;
    const double ef = std::exp(std::clamp((vb - ve) / vt, -100.0, 80.0));
    const double er = std::exp(std::clamp((vb - vc) / vt, -100.0, 80.0));
    const double iff = is * (ef - 1), irr = is * (er - 1), gf = is / vt * ef, gr = is / vt * er;
    const double early = vaf > 0 ? std::max(0.1, 1.0 + (vc - ve) / vaf) : 1.0;
    const double forward = iff * early, forward_b = gf * early;
    const double forward_c = vaf > 0 && early > 0.1 ? iff / vaf : 0.0;
    const double forward_e = -forward_b - forward_c;
    const double af = bf / (bf + 1), ar = br / (br + 1);
    const double ic = af * forward - irr, ie = -forward + ar * irr,
                 ib = (1 - af) * forward + (1 - ar) * irr;
    out.current = {polarity * ic, polarity * ib, polarity * ie};
    // Current derivatives are invariant under simultaneous voltage/current polarity reversal.
    out.jacobian[0][0] = af * forward_c + gr;
    out.jacobian[0][1] = af * forward_b - gr;
    out.jacobian[0][2] = af * forward_e;
    out.jacobian[1][0] = (1 - af) * forward_c - (1 - ar) * gr;
    out.jacobian[1][1] = (1 - af) * forward_b + (1 - ar) * gr;
    out.jacobian[1][2] = (1 - af) * forward_e;
    out.jacobian[2][0] = -forward_c - ar * gr;
    out.jacobian[2][1] = -forward_b + ar * gr;
    out.jacobian[2][2] = -forward_e;
  } else if (e.type == "M") {
    const double polarity = e.model == "pmos" ? -1.0 : 1.0;
    const double vd = voltage(e.pins[0]), vg = voltage(e.pins[1]), vs = voltage(e.pins[2]);
    const double vgs = polarity * (vg - vs), vds = polarity * (vd - vs),
                 overdrive = vgs - polarity * e.params[1];
    double id = 0, dgs = 0, dds = 0;
    const double kp = e.params[0], ratio = e.params[2] / e.params[3],
                 lambda = e.params.size() > 4 ? e.params[4] : 0.0;
    if (overdrive > 0 && vds > 0) {
      if (vds < overdrive) {
        id = kp * ratio * (overdrive * vds - 0.5 * vds * vds);
        dgs = kp * ratio * vds;
        dds = kp * ratio * (overdrive - vds);
      } else {
        id = 0.5 * kp * ratio * overdrive * overdrive;
        dgs = kp * ratio * overdrive;
      }
    }
    const double raw_id = id, raw_dds = dds;
    const double channel_factor = 1.0 + lambda * std::max(0.0, vds);
    id *= channel_factor;
    dgs *= channel_factor;
    dds = raw_dds * channel_factor + (vds > 0 ? lambda * raw_id : 0.0);
    out.current = {polarity * id, 0, -polarity * id};
    out.jacobian[0][0] = dds;
    out.jacobian[0][1] = dgs;
    out.jacobian[0][2] = -(dgs + dds);
    for (std::size_t j = 0; j < 3; ++j) out.jacobian[2][j] = -out.jacobian[0][j];
  }
  for (double const i : out.current)
    if (!std::isfinite(i))
      throw std::invalid_argument("transient device current is non-finite for " + e.name);
  return out;
}

struct Residual {
  double kcl = 0, kvl = 0, current_scale = 0, voltage_scale = 0;
};
struct StepResult {
  std::vector<double> x;
  Residual residual;
  double h = 0;
  std::vector<double> prior;
};

struct LinearResult {
  std::vector<double> x;
};

LinearResult solve_linear(std::vector<std::vector<double>> matrix, std::vector<double> rhs,
                          const std::vector<std::string>& nodes,
                          const std::vector<std::string>& branches)
{
  const std::size_t n = rhs.size();
  if (matrix.size() != n) throw std::invalid_argument("transient matrix dimension mismatch");
  for (std::size_t k = 0; k < n; ++k) {
    std::size_t pivot = k;
    for (std::size_t r = k + 1; r < n; ++r)
      if (std::abs(matrix[r][k]) > std::abs(matrix[pivot][k])) pivot = r;
    double scale = 0;
    for (std::size_t c = k; c < n; ++c) scale = std::max(scale, std::abs(matrix[pivot][c]));
    if (scale == 0 ||
        std::abs(matrix[pivot][k]) <= std::numeric_limits<double>::epsilon() * scale * 32) {
      const std::string label = k < nodes.size() ? nodes[k] : branches[k - nodes.size()];
      throw std::invalid_argument("transient MNA matrix is singular near '" + label + "'");
    }
    if (pivot != k) {
      std::swap(matrix[pivot], matrix[k]);
      std::swap(rhs[pivot], rhs[k]);
    }
    for (std::size_t r = k + 1; r < n; ++r) {
      const double factor = matrix[r][k] / matrix[k][k];
      matrix[r][k] = 0;
      for (std::size_t c = k + 1; c < n; ++c) matrix[r][c] -= factor * matrix[k][c];
      rhs[r] -= factor * rhs[k];
    }
  }
  std::vector<double> x(n);
  for (std::size_t reverse = 0; reverse < n; ++reverse) {
    const std::size_t r = n - 1 - reverse;
    double value = rhs[r];
    for (std::size_t c = r + 1; c < n; ++c) value -= matrix[r][c] * x[c];
    x[r] = value / matrix[r][r];
    if (!std::isfinite(x[r])) throw std::invalid_argument("transient linear solution is non-finite");
  }
  return {std::move(x)};
}

}  // namespace

Json transient(const Json& args)
{
  if (!args.is_object() || !args.contains("components") || !args["components"].is_array() ||
      args["components"].empty())
    throw std::invalid_argument("transient requires a non-empty components array");
  if (!args.contains("step") || !args.contains("steps"))
    throw std::invalid_argument("transient requires step and steps");
  const double output_step = number(args, "step", "args");
  const double raw_steps = number(args, "steps", "args");
  if (output_step <= 0 || std::floor(raw_steps) != raw_steps || raw_steps < 1 ||
      raw_steps > kMaxSamples || !std::isfinite(output_step * raw_steps))
    throw std::invalid_argument("invalid transient output grid");
  const auto output_steps = static_cast<std::size_t>(raw_steps);
  const bool uic = args.value("uic", true);
  if (args.contains("uic") && !args["uic"].is_boolean())
    throw std::invalid_argument("uic must be boolean");
  const double reltol = number(args, "reltol", "args", true, 1e-3);
  const double vntol = number(args, "vntol", "args", true, 1e-6);
  const double abstol = number(args, "abstol", "args", true, 1e-12);
  const double raw_max_substeps =
    number(args, "maxSubsteps", "args", true, static_cast<double>(kDefaultMaxSubsteps));
  if (reltol < 1e-7 || reltol > 0.1 || vntol <= 0 || abstol <= 0 ||
      std::floor(raw_max_substeps) != raw_max_substeps || raw_max_substeps < 1 ||
      raw_max_substeps > kAbsoluteMaxSubsteps)
    throw std::invalid_argument("invalid transient tolerance or maxSubsteps control");
  const auto max_substeps = static_cast<std::size_t>(raw_max_substeps);
  const Json& input = args["components"];
  if (input.size() > kMaxElements)
    throw std::invalid_argument("transient supports at most 2048 components");
  std::vector<Element> elements;
  std::unordered_map<std::string, std::size_t> node_ids;
  std::unordered_map<std::string, bool> component_ids;
  std::vector<std::string> nodes;
  const auto intern = [&](const std::string& pin) -> std::size_t {
    if (pin == "0") return kGround;
    const auto key = lower(pin);
    if (const auto it = node_ids.find(key); it != node_ids.end()) return it->second;
    if (nodes.size() >= kMaxNodes)
      throw std::invalid_argument("transient supports at most 512 non-ground nodes");
    const auto id = nodes.size();
    nodes.push_back(key);
    node_ids.emplace(key, id);
    return id;
  };
  std::size_t branch_count = 0;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const Json& item = input[i];
    const std::string context = "components[" + std::to_string(i) + "]";
    if (!item.is_object()) throw std::invalid_argument(context + " must be an object");
    Element e;
    e.name = lower(name_field(item, "name", context));
    e.type = name_field(item, "type", context);
    if (e.type != "R" && e.type != "C" && e.type != "V" && e.type != "I" && e.type != "D" &&
        e.type != "Q" && e.type != "M")
      throw std::invalid_argument(context + " type must be R,C,V,I,D,Q,or M");
    if (!component_ids.emplace(e.name, true).second)
      throw std::invalid_argument("duplicate transient component " + e.name);
    if (e.type == "Q")
      e.pin_names = {name_field(item, "c", context), name_field(item, "b", context),
                     name_field(item, "e", context)};
    else if (e.type == "M") {
      e.pin_names = {name_field(item, "d", context), name_field(item, "g", context),
                     name_field(item, "s", context)};
      if (item.contains("bulk") && lower(name_field(item, "bulk", context)) != lower(e.pin_names[2]))
        throw std::invalid_argument(context +
                                    " requires bulk to equal source for the three-terminal MOS model");
    } else e.pin_names = {name_field(item, "a", context), name_field(item, "b", context)};
    for (const auto& pin : e.pin_names) e.pins.push_back(intern(pin));
    for (std::size_t p = 0; p < e.pins.size(); ++p)
      for (std::size_t q = p + 1; q < e.pins.size(); ++q)
        if (e.pins[p] == e.pins[q])
          throw std::invalid_argument(context + " has terminals on the same node");
    if (e.type == "D") {
      e.model = item.contains("model") ? lower(name_field(item, "model", context)) : "diode";
      if (e.model != "diode") throw std::invalid_argument(context + " supports only DIODE model");
      e.params = {number(item, "is", context, true, 1e-14), number(item, "n", context, true, 1)};
      if (e.params[0] <= 0 || e.params[1] <= 0)
        throw std::invalid_argument(context + " requires positive is and n");
    } else if (e.type == "Q") {
      e.model = lower(name_field(item, "model", context));
      if (e.model != "npn" && e.model != "pnp")
        throw std::invalid_argument(context + " model must be NPN or PNP");
      e.params = {number(item, "is", context, true, 1e-14), number(item, "bf", context, true, 100),
                  number(item, "br", context, true, 1), number(item, "vaf", context, true, 0)};
      if (e.params[0] <= 0 || e.params[1] <= 0 || e.params[2] <= 0)
        throw std::invalid_argument(context + " BJT is/bf/br must be positive");
      if (e.params[3] < 0) throw std::invalid_argument(context + " BJT vaf must be non-negative");
    } else if (e.type == "M") {
      e.model = lower(name_field(item, "model", context));
      if (e.model != "nmos" && e.model != "pmos")
        throw std::invalid_argument(context + " model must be NMOS or PMOS");
      const double default_vto = e.model == "nmos" ? 1.0 : -1.0;
      const double width = number(item, "w", context, true, 10e-6),
                   length = number(item, "l", context, true, 10e-6);
      if (width <= 0 || length <= 0)
        throw std::invalid_argument(context + " MOS dimensions must be positive");
      e.params = {number(item, "kp", context, true, 1e-3),
                  number(item, "vto", context, true, default_vto), width, length,
                  number(item, "lambda", context, true, 0)};
      if (e.params[0] <= 0) throw std::invalid_argument(context + " MOS kp must be positive");
      if (e.params[4] < 0) throw std::invalid_argument(context + " MOS lambda must be non-negative");
    } else {
      e.value = number(item, "value", context);
      if ((e.type == "R" || e.type == "C") && e.value <= 0)
        throw std::invalid_argument(context + " R/C value must be positive");
      if (e.type == "V" || e.type == "I") e.wave = parse_wave(item, context);
    }
    if (e.type == "V") ++branch_count;
    if (branch_count > kMaxBranches)
      throw std::invalid_argument("transient supports at most 128 voltage sources");
    elements.push_back(std::move(e));
  }
  branch_count = 0;
  for (auto& e : elements)
    if (e.type == "V") e.branch = nodes.size() + branch_count++;
  const std::size_t dimension = nodes.size() + branch_count;
  if (dimension == 0 ||
      output_steps * (nodes.size() + elements.size() + branch_count) > kMaxStoredValues)
    throw std::invalid_argument("transient output exceeds storage limits");

  std::size_t trial_count = 0, accepted = 0, rejected = 0, linear_solves = 0;
  double min_dt = std::numeric_limits<double>::infinity(), max_dt = 0, max_kcl = 0, max_kvl = 0;
  auto voltage = [](const std::vector<double>& x, std::size_t n) { return n == kGround ? 0.0 : x[n]; };
  const auto source_at = [&](const Element& e, double t) { return source_value(e, t); };

  struct PointSolve {
    std::vector<double> x;
    Residual residual;
    double h;
    std::vector<double> prior;
  };
  std::vector<double> state(dimension, 0.0);

  const auto solve_step = [&](double at_time, double h, const std::vector<double>& prior) -> PointSolve {
    std::vector<double> x = prior;
    std::vector<std::string> branch_names;
    for (const auto& e : elements)
      if (e.type == "V") branch_names.push_back(e.name);
    const auto residual_of = [&](const std::vector<double>& candidate) {
      Residual r;
      std::vector<double> kcl(nodes.size(), 0), kvl(branch_count, 0);
      for (const auto& e : elements) {
        const double va = voltage(candidate, e.pins[0]);
        const double vb = voltage(candidate, e.pins[1]);
        double current = 0;
        if (e.type == "R") current = (va - vb) / e.value;
        else if (e.type == "C" && h > 0)
          current = e.value / h * ((va - vb) - (voltage(prior, e.pins[0]) - voltage(prior, e.pins[1])));
        else if (e.type == "V") current = candidate[e.branch];
        else if (e.type == "I") current = source_at(e, at_time);
        else {
          const auto device = evaluate_device(e, candidate);
          for (std::size_t j = 0; j < e.pins.size(); ++j) {
            const double i = device.current[j];
            if (e.pins[j] != kGround) kcl[e.pins[j]] += i;
            r.current_scale = std::max(r.current_scale, std::abs(i));
          }
          continue;
        }
        if (e.pins[0] != kGround) kcl[e.pins[0]] += current;
        if (e.pins[1] != kGround) kcl[e.pins[1]] -= current;
        r.current_scale = std::max(r.current_scale, std::abs(current));
        if (e.type == "V") kvl[e.branch - nodes.size()] = va - vb - source_at(e, at_time);
      }
      for (double const value : kcl) r.kcl = std::max(r.kcl, std::abs(value));
      for (double const value : kvl) r.kvl = std::max(r.kvl, std::abs(value));
      for (std::size_t i = 0; i < nodes.size(); ++i)
        r.voltage_scale = std::max(r.voltage_scale, std::abs(candidate[i]));
      return r;
    };
    const auto kcl_tolerance = [&](const Residual& r) { return abstol + reltol * r.current_scale; };
    const auto kvl_tolerance = [&](const Residual& r) { return vntol + reltol * r.voltage_scale; };
    const auto norm = [&](const Residual& r) {
      return std::max(r.kcl / kcl_tolerance(r), r.kvl / kvl_tolerance(r));
    };
    for (std::size_t iteration = 0; iteration < 100; ++iteration) {
      const Residual old_r = residual_of(x);
      std::vector<std::vector<double>> matrix(dimension, std::vector<double>(dimension, 0));
      std::vector<double> rhs(dimension, 0);
      const auto stamp_y = [&](std::size_t a, std::size_t b, double g) {
        if (a != kGround) matrix[a][a] += g;
        if (b != kGround) matrix[b][b] += g;
        if (a != kGround && b != kGround) matrix[a][b] -= g, matrix[b][a] -= g;
      };
      for (const auto& e : elements) {
        if (e.type == "R") stamp_y(e.pins[0], e.pins[1], 1.0 / e.value);
        else if (e.type == "C" && h > 0) {
          const double g = e.value / h;
          stamp_y(e.pins[0], e.pins[1], g);
          const double history = g * (voltage(prior, e.pins[0]) - voltage(prior, e.pins[1]));
          if (e.pins[0] != kGround) rhs[e.pins[0]] += history;
          if (e.pins[1] != kGround) rhs[e.pins[1]] -= history;
        } else if (e.type == "I") {
          const double current = source_at(e, at_time);
          if (e.pins[0] != kGround) rhs[e.pins[0]] -= current;
          if (e.pins[1] != kGround) rhs[e.pins[1]] += current;
        } else if (e.type == "V") {
          const auto a = e.pins[0], b = e.pins[1], k = e.branch;
          if (a != kGround) matrix[a][k] += 1, matrix[k][a] += 1;
          if (b != kGround) matrix[b][k] -= 1, matrix[k][b] -= 1;
          rhs[k] = source_at(e, at_time);
        } else {
          const DeviceEval device = evaluate_device(e, x);
          for (std::size_t r = 0; r < e.pins.size(); ++r) {
            const auto row = e.pins[r];
            if (row == kGround) continue;
            double correction = -device.current[r];
            for (std::size_t c = 0; c < e.pins.size(); ++c) {
              const auto col = e.pins[c];
              if (col != kGround) {
                matrix[row][col] += device.jacobian[r][c];
                correction += device.jacobian[r][c] * x[col];
              }
            }
            rhs[row] += correction;
          }
        }
      }
      for (std::size_t r = 0; r < dimension; ++r) {
        if (!std::isfinite(rhs[r])) throw std::invalid_argument("transient Newton RHS is non-finite");
        for (double const value : matrix[r])
          if (!std::isfinite(value))
            throw std::invalid_argument("transient Newton matrix is non-finite");
      }
      const std::uint64_t cubic = static_cast<std::uint64_t>(dimension) * dimension * dimension;
      if (cubic > 0 && linear_solves + 1 > kMaxLinearWork / cubic)
        throw std::invalid_argument("transient linear work limit exceeded");
      ++linear_solves;
      const auto linear = solve_linear(std::move(matrix), std::move(rhs), nodes, branch_names);
      double max_device_delta = 0;
      for (const auto& e : elements)
        if (e.type == "D" || e.type == "Q" || e.type == "M")
          for (auto const pin : e.pins)
            max_device_delta =
              std::max(max_device_delta, std::abs(voltage(linear.x, pin) - voltage(x, pin)));
      double alpha = std::min(1.0, max_device_delta > 0.2 ? 0.2 / max_device_delta : 1.0);
      const double old_norm = norm(old_r);
      bool accepted_step = false;
      std::vector<double> candidate(dimension);
      Residual new_r;
      for (int trial = 0; trial < 16; ++trial) {
        for (std::size_t j = 0; j < dimension; ++j) candidate[j] = x[j] + alpha * (linear.x[j] - x[j]);
        new_r = residual_of(candidate);
        if (norm(new_r) < old_norm ||
            (new_r.kcl <= kcl_tolerance(new_r) && new_r.kvl <= kvl_tolerance(new_r))) {
          accepted_step = true;
          break;
        }
        alpha *= 0.5;
      }
      if (!accepted_step)
        throw std::invalid_argument("transient Newton damping failed to reduce KCL/KVL residual");
      double delta = 0;
      for (std::size_t j = 0; j < dimension; ++j) delta = std::max(delta, std::abs(candidate[j] - x[j]));
      x = std::move(candidate);
      if (new_r.kcl <= kcl_tolerance(new_r) && new_r.kvl <= kvl_tolerance(new_r) &&
          delta <= vntol + reltol * new_r.voltage_scale)
        return {.x = std::move(x), .residual = new_r, .h = h, .prior = prior};
    }
    const Residual fail = residual_of(x);
    throw std::invalid_argument("transient Newton failed to converge (KCL=" + std::to_string(fail.kcl) +
                                ", KVL=" + std::to_string(fail.kvl) + ")");
  };

  if (!uic) {
    try {
      state = solve_step(0, 0, state).x;
    } catch (const std::exception& e) {
      throw std::invalid_argument(std::string("initial operating point failed: ") + e.what());
    }
  }

  const auto next_event = [&](double time) {
    double next = std::numeric_limits<double>::infinity();
    for (const auto& e : elements)
      if (e.type == "V" || e.type == "I") {
        const auto& w = e.wave;
        if (w.kind == "sin") {
          if (w.delay > time + 1e-15) next = std::min(next, w.delay);
        } else if (w.kind == "pulse") {
          const double cycle = time < w.delay ? 0 : std::floor((time - w.delay) / w.period);
          for (int shift = 0; shift <= 1; ++shift) {
            const double base = w.delay + (cycle + shift) * w.period;
            for (double const edge : {0.0, w.rise, w.rise + w.width, w.rise + w.width + w.fall}) {
              const double event = base + edge;
              if (event > time + std::max(1e-15, std::abs(time) * 1e-14)) next = std::min(next, event);
            }
          }
        }
      }
    return next;
  };

  const double stop = output_step * static_cast<double>(output_steps);
  const double minimum_step = std::max(1e-15, output_step / 1e6);
  double time = 0, suggested_h = output_step;
  Json samples = Json::array();
  for (std::size_t output_index = 0; output_index < output_steps; ++output_index) {
    const double target = output_step * static_cast<double>(output_index + 1);
    PointSolve last;
    bool have_last = false;
    while (time < target - std::max(1e-15, std::abs(target) * 1e-14)) {
      if (trial_count >= max_substeps)
        throw std::invalid_argument(
          "adaptive transient exceeded maxSubsteps without completing output grid");
      const double remaining = target - time;
      double h = std::min(suggested_h, remaining);
      const double event = next_event(time);
      if (event > time && event < time + h) h = event - time;
      if (h < minimum_step && remaining > minimum_step)
        throw std::invalid_argument("adaptive transient reached minimum internal step");
      ++trial_count;
      try {
        const auto coarse = solve_step(time + h, h, state);
        const double half = h * 0.5;
        const auto mid = solve_step(time + half, half, state);
        const auto fine = solve_step(time + h, half, mid.x);
        double error = 0;
        for (std::size_t node = 0; node < nodes.size(); ++node) {
          const double difference = std::abs(fine.x[node] - coarse.x[node]);
          const double scale =
            vntol + reltol * std::max(std::abs(fine.x[node]), std::abs(coarse.x[node]));
          error = std::max(error, difference / scale);
        }
        if (error <= 1.0) {
          ++accepted;
          state = fine.x;
          time += h;
          if (std::abs(time - target) <= std::max(1e-15, std::abs(target) * 1e-14)) time = target;
          last = fine;
          have_last = true;
          min_dt = std::min(min_dt, h);
          max_dt = std::max(max_dt, h);
          max_kcl = std::max(max_kcl, fine.residual.kcl);
          max_kvl = std::max(max_kvl, fine.residual.kvl);
          const double factor = error < 1e-12 ? 2.0 : std::clamp(0.9 / std::sqrt(error), 0.5, 2.0);
          suggested_h = std::min(output_step, h * factor);
        } else {
          ++rejected;
          suggested_h = h * std::clamp(0.8 / std::sqrt(error), 0.2, 0.8);
          if (suggested_h < minimum_step)
            throw std::invalid_argument("adaptive transient tolerance cannot be met above minimum step");
        }
      } catch (const std::invalid_argument&) {
        ++rejected;
        suggested_h = h * 0.5;
        if (suggested_h < minimum_step) throw;
      }
    }
    if (!have_last)
      throw std::invalid_argument("adaptive transient produced no converged state at requested sample");
    Json voltages = Json::object();
    voltages["0"] = 0.0;
    for (std::size_t i = 0; i < nodes.size(); ++i) voltages[nodes[i]] = state[i];
    Json currents = Json::object();
    for (const auto& e : elements) {
      double current = 0;
      if (e.type == "R") current = (voltage(state, e.pins[0]) - voltage(state, e.pins[1])) / e.value;
      else if (e.type == "C") {
        const double prior_v = voltage(last.prior, e.pins[0]) - voltage(last.prior, e.pins[1]);
        current = e.value / last.h * ((voltage(state, e.pins[0]) - voltage(state, e.pins[1])) - prior_v);
      } else if (e.type == "V") current = state[e.branch];
      else if (e.type == "I") current = source_at(e, target);
      else {
        const auto eval = evaluate_device(e, state);
        current = eval.current[0];
      }
      if (!std::isfinite(current))
        throw std::invalid_argument("adaptive transient current is non-finite for " + e.name);
      currents[e.name] = current;
    }
    samples.push_back(
      {{"time", target}, {"voltages", std::move(voltages)}, {"currents", std::move(currents)}});
  }
  if (samples.size() != output_steps || time != stop)
    throw std::invalid_argument("adaptive transient did not reach every requested output time");
  return Json{{"analysis", "tran"},
              {"backend", "transient"},
              {"sweep", {{"step", output_step}, {"steps", output_steps}, {"uic", uic}}},
              {"samples", std::move(samples)},
              {"residuals", {{"maxKcl", max_kcl}, {"maxKvl", max_kvl}}},
              {"adaptive",
               {{"trials", trial_count},
                {"accepted", accepted},
                {"rejected", rejected},
                {"minDt", std::isfinite(min_dt) ? min_dt : 0.0},
                {"maxDt", max_dt}}}};
}

}  // namespace scadagent::eda
