#include "mna.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent::eda {
namespace {

using Complex = std::complex<double>;
constexpr std::size_t kMaxNodes = 512;
constexpr std::size_t kMaxElements = 2048;
constexpr std::size_t kMaxBranches = 128;
constexpr std::size_t kMaxSamples = 100000;
constexpr std::uint64_t kMaxWork = 500000000;
constexpr std::uint64_t kMaxSampleValues = 250000;
constexpr std::size_t kGround = std::numeric_limits<std::size_t>::max();
constexpr double kPivotTolerance = 1e-13;
// kT/q at 27 degrees C with the constants of ngspice (CODATA 2014), so exported netlists agree.
constexpr double kThermalVoltage = 1.38064852e-23 * 300.15 / 1.6021766208e-19;
constexpr double kGmin = 1e-12;  // across every pn junction, as in SPICE
constexpr std::size_t kMaxNewtonIterations = 200;

std::string lower_name(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

struct Waveform {
  std::string kind;
  double low = 0, high = 0, delay = 0, rise = 0, fall = 0, width = 0, period = 0;
  double offset = 0, amplitude = 0, frequency = 0, damping = 0, phase = 0;
};

struct Element {
  std::string name, type, a, b;
  double value = 0, ac = 0, ac_phase = 0;
  Waveform wave;
  std::size_t ia = kGround, ib = kGround, branch = kGround;
  // E and G: control nodes. Q: ia is the collector, ib the base and ie the emitter. M: ia is the drain,
  // ib the gate, ie the source and ibulk the bulk.
  std::size_t icp = kGround, icn = kGround, ie = kGround, ibulk = kGround;
  // F and H: the voltage source whose current they follow.
  std::string control{};
  std::size_t source = kGround;
  // D, Q and M. polarity is -1 for PNP and PMOS.
  double is = 1e-14, polarity = 1;
  double n = 1, bv = 0, ibv = 1e-3, nbv = 1, xbv = 0, ikf = 0;  // D, ikf also of Q
  double bf = 100, br = 1, vaf = 0, var = 0, nf = 1, nr = 1, ikr = 0, ise = 0, ne = 1.5, isc = 0, nc = 2;
  double kp = 2e-5, vto = 0, lambda = 0, gamma = 0, phi = 0.6, w = 1e-4, l = 1e-4;  // M

  bool junction() const { return type == "D" || type == "Q" || type == "M"; }
};

// Current and slope of a pn junction as ngspice computes them: exponential down to -3 vt, below that a
// cubic that approaches -is. Continued with its tangent far beyond any real voltage.
std::pair<double, double> pn(double is, double vt, double v)
{
  if (v < -3 * vt) {
    const double a = 3 * vt / (v * std::numbers::e), cube = a * a * a;
    return {-is * (1 + cube), is * 3 * cube / v};
  }
  constexpr double limit = 200;
  const double x = v / vt, e = std::exp(std::min(x, limit));
  return {is * (x > limit ? e * (1 + x - limit) - 1 : e - 1), is * e / vt};
}

// Diode current without gmin, with reverse breakdown and the high injection knee of ngspice.
std::pair<double, double> diode(const Element& e, double v)
{
  // As in ngspice the forward region comes first: with a small bv and a large ibv the fitted xbv is
  // negative.
  if (e.bv > 0 && v < -e.xbv && v < -3 * e.n * kThermalVoltage) {
    const double vt = e.nbv * kThermalVoltage;
    constexpr double limit = 200;
    const double x = -(e.xbv + v) / vt, x0 = std::min(x, limit), value = e.is * std::exp(x0);
    return {-value * (1 + x - x0), value / vt};
  }
  auto [i, g] = pn(e.is, e.n * kThermalVoltage, v);
  if (e.ikf > 0 && i > 1e-18) {
    const double root = std::sqrt(i / e.ikf);
    g = ((1 + root) * g - i * g / (2 * root * e.ikf)) / (1 + 2 * root + i / e.ikf);
    i /= 1 + root;
  }
  return {i, g};
}

// The voltage where breakdown starts, fitted so that the current at bv is ibv.
double breakdownVoltage(const Element& e)
{
  const double vt = e.nbv * kThermalVoltage;
  // ngspice raises an ibv below what is implies, which leaves bv as the knee.
  if (e.ibv < e.is * e.bv / kThermalVoltage) return e.bv;
  double result = e.bv - vt * std::log(1 + e.ibv / e.is);
  for (int i = 0; i < 25; ++i) {
    result = e.bv - vt * std::log(e.ibv / e.is + 1 - result / kThermalVoltage);
    const double at = e.is * (std::exp((e.bv - result) / vt) - 1 + result / kThermalVoltage);
    if (std::abs(at - e.ibv) <= 1e-9 * e.ibv) break;
  }
  return result;
}

// Keeps Newton steps on the exponential of a junction short. SPICE calls this pnjlim.
double limitJunction(double v, double previous, double vt, double is)
{
  const double critical = vt * std::log(vt / (std::numbers::sqrt2 * is));
  if (v <= critical || std::abs(v - previous) <= 2 * vt) return v;
  if (previous <= 0) return vt * std::log(v / vt);
  const double arg = 1 + (v - previous) / vt;
  return arg > 0 ? previous + vt * std::log(arg) : critical;
}

// Voltages that decide the currents of a device, in its polarity. D: anode to cathode. Q: vbe, vbc.
// M: vgs, vds, vbs.
using Junctions = std::array<double, 3>;

// The voltages of the next linearisation: the solved ones, with the steps held short.
Junctions limited(const Element& e, Junctions next, const Junctions& last)
{
  const double vt = kThermalVoltage;
  if (e.type == "D") {
    const double breakdown = e.nbv * vt;
    if (e.bv > 0 && next[0] < std::min(0.0, -e.xbv + 10 * breakdown))
      next[0] = -e.xbv - limitJunction(-(next[0] + e.xbv), -(last[0] + e.xbv), breakdown, e.is);
    else next[0] = limitJunction(next[0], last[0], e.n * vt, e.is);
  } else if (e.type == "Q") {
    next[0] = limitJunction(next[0], last[0], e.nf * vt, e.is);
    next[1] = limitJunction(next[1], last[1], e.nr * vt, e.is);
  } else {
    // The square law needs no more than a bound that grows with the voltage reached.
    for (std::size_t i = 0; i < 2; ++i) {
      const double reach = 2 + std::abs(last[i]);
      next[i] = std::clamp(next[i], last[i] - reach, last[i] + reach);
    }
    // The bulk junction towards the terminal that acts as source.
    if (next[1] >= 0) next[2] = limitJunction(next[2], last[2], vt, e.is);
    else next[2] = limitJunction(next[2] - next[1], last[2] - last[1], vt, e.is) + next[1];
  }
  return next;
}

// A diode or transistor at given junction voltages: currents into its terminals there, their slopes
// and the constant part of the linear replacement.
struct Linearised {
  std::size_t count = 0;
  std::array<std::size_t, 4> node{};
  std::array<double, 4> current{}, constant{};
  std::array<std::array<double, 4>, 4> g{};
};

Linearised linearise(const Element& e, const Junctions& v, double gmin)
{
  Linearised result;
  if (e.type == "D") {
    const auto [i, slope] = diode(e, v[0]);
    const double current = i + gmin * v[0], g = slope + gmin;
    result.count = 2;
    result.node = {e.ia, e.ib, kGround, kGround};
    result.current = {current, -current};
    result.constant = {current - g * v[0], -(current - g * v[0])};
    result.g[0] = {g, -g};
    result.g[1] = {-g, g};
    return result;
  }
  const double p = e.polarity, vt = kThermalVoltage;
  // Node voltages in the polarity of the device that give these junction voltages. Only differences
  // matter, because every row of the slopes sums to zero.
  std::array<double, 4> at{};
  std::array<double, 4> current{};
  if (e.type == "Q") {
    result.count = 3;
    result.node = {e.ia, e.ib, e.ie, kGround};
    const double vbe = v[0], vbc = v[1];
    at = {vbe - vbc, vbe, 0, 0};
    const auto [cbe, gbe] = pn(e.is, e.nf * vt, vbe);
    const auto [cbc, gbc] = pn(e.is, e.nr * vt, vbc);
    auto [cben, gben] = e.ise > 0 ? pn(e.ise, e.ne * vt, vbe) : std::pair{0.0, 0.0};
    auto [cbcn, gbcn] = e.isc > 0 ? pn(e.isc, e.nc * vt, vbc) : std::pair{0.0, 0.0};
    cben += gmin * vbe, gben += gmin, cbcn += gmin * vbc, gbcn += gmin;
    // Gummel-Poon base charge: Early effect, then high injection.
    const double forwardEarly = e.vaf > 0 ? 1 / e.vaf : 0, reverseEarly = e.var > 0 ? 1 / e.var : 0;
    const double q1 = 1 / (1 - forwardEarly * vbc - reverseEarly * vbe);
    const double forwardKnee = e.ikf > 0 ? 1 / e.ikf : 0, reverseKnee = e.ikr > 0 ? 1 / e.ikr : 0;
    double qb = q1, dqbe = q1 * q1 * reverseEarly, dqbc = q1 * q1 * forwardEarly;
    if (e.ikf > 0 || e.ikr > 0) {
      const double arg = std::max(0.0, 1 + 4 * (forwardKnee * cbe + reverseKnee * cbc));
      const double root = arg > 0 ? std::sqrt(arg) : 1;
      qb = q1 * (1 + root) / 2;
      dqbe = q1 * (qb * reverseEarly + forwardKnee * gbe / root);
      dqbc = q1 * (qb * forwardEarly + reverseKnee * gbc / root);
    }
    const double transport = (cbe - cbc) / qb;
    const double ic = transport - cbc / e.br - cbcn, ib = cbe / e.bf + cben + cbc / e.br + cbcn;
    const double icbe = (gbe - transport * dqbe) / qb;
    const double icbc = (-gbc - transport * dqbc) / qb - gbc / e.br - gbcn;
    const double ibbe = gbe / e.bf + gben, ibbc = gbc / e.br + gbcn;
    current = {ic, ib, -(ic + ib), 0};
    // Columns are collector, base and emitter.
    result.g[0] = {-icbc, icbe + icbc, -icbe};
    result.g[1] = {-ibbc, ibbe + ibbc, -ibbe};
    for (std::size_t c = 0; c < 3; ++c) result.g[2][c] = -(result.g[0][c] + result.g[1][c]);
  } else {
    // Level 1 MOSFET of ngspice. Terminals are drain, gate, source and bulk.
    constexpr std::size_t d = 0, g = 1, s = 2, b = 3;
    result.count = 4;
    result.node = {e.ia, e.ib, e.ie, e.ibulk};
    const double vgs = v[0], vds = v[1], vbs = v[2];
    at = {vds, vgs, 0, vbs};
    // With a negative vds the drain acts as source.
    const bool normal = vds >= 0;
    const std::size_t drain = normal ? d : s, source = normal ? s : d;
    const double forward = std::abs(vds), control = normal ? vgs : vgs - vds,
                 body = normal ? vbs : vbs - vds;
    const double root = std::sqrt(e.phi);
    const double sarg = body <= 0 ? std::sqrt(e.phi - body) : std::max(0.0, root - body / (2 * root));
    const double over = control - (p * e.vto + e.gamma * (sarg - root));
    const double beta = e.kp * e.w / e.l, slope = 1 + e.lambda * forward;
    double ids = 0, gm = 0, gds = 0;
    if (over > 0 && over <= forward) {
      ids = beta * slope * over * over / 2;
      gm = beta * slope * over;
      gds = beta * e.lambda * over * over / 2;
    } else if (over > 0) {
      ids = beta * slope * forward * (over - forward / 2);
      gm = beta * slope * forward;
      gds = beta * slope * (over - forward) + beta * e.lambda * forward * (over - forward / 2);
    }
    const double gmb = sarg > 0 ? gm * e.gamma / (2 * sarg) : 0;
    current[drain] += ids, current[source] -= ids;
    result.g[drain][g] += gm, result.g[drain][drain] += gds, result.g[drain][b] += gmb;
    result.g[drain][source] -= gm + gds + gmb;
    for (std::size_t c = 0; c < 4; ++c) result.g[source][c] -= result.g[drain][c];
    // The two bulk junctions.
    for (const auto& [end, voltage] : {std::pair{s, vbs}, std::pair{d, vbs - vds}}) {
      auto [i, conductance] = pn(e.is, vt, voltage);
      i += gmin * voltage, conductance += gmin;
      current[b] += i, current[end] -= i;
      result.g[b][b] += conductance, result.g[b][end] -= conductance;
      result.g[end][b] -= conductance, result.g[end][end] += conductance;
    }
  }
  // Reversing the polarity twice leaves the slopes.
  for (std::size_t r = 0; r < result.count; ++r) {
    double constant = current[r];
    for (std::size_t c = 0; c < result.count; ++c) constant -= result.g[r][c] * at[c];
    result.current[r] = p * current[r];
    result.constant[r] = p * constant;
  }
  return result;
}

double number(const Json& object, const char *key, const std::string& where, bool optional = false,
              double fallback = 0)
{
  if (!object.contains(key)) {
    if (optional) return fallback;
    throw std::invalid_argument(where + " requires '" + key + "'");
  }
  if (!object[key].is_number()) throw std::invalid_argument(where + "." + key + " must be numeric");
  const double value = object[key].get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument(where + "." + key + " must be finite");
  return value;
}

std::string string_field(const Json& object, const char *key, const std::string& where)
{
  if (!object.contains(key) || !object[key].is_string())
    throw std::invalid_argument(where + " requires string '" + key + "'");
  const auto value = object[key].get<std::string>();
  if (value.empty() || value.size() > 128 || value.find_first_of("\r\n") != std::string::npos ||
      value.find('\0') != std::string::npos)
    throw std::invalid_argument(where + "." + key + " must be a 1-128 byte node or component name");
  return value;
}

Waveform read_waveform(const Json& component, const std::string& where)
{
  Waveform wave;
  if (!component.contains("waveform")) return wave;
  const Json& value = component["waveform"];
  if (!value.is_object() || !value.contains("type") || !value["type"].is_string())
    throw std::invalid_argument(where + ".waveform requires a type");
  wave.kind = value["type"].get<std::string>();
  if (wave.kind == "pulse") {
    if (value.size() != 8) throw std::invalid_argument("Unexpected PULSE parameters");
    wave.low = number(value, "low", where + ".waveform");
    wave.high = number(value, "high", where + ".waveform");
    wave.delay = number(value, "delay", where + ".waveform");
    wave.rise = number(value, "rise", where + ".waveform");
    wave.fall = number(value, "fall", where + ".waveform");
    wave.width = number(value, "width", where + ".waveform");
    wave.period = number(value, "period", where + ".waveform");
    if (wave.delay < 0 || wave.rise < 0 || wave.fall < 0 || wave.width < 0 || wave.period <= 0 ||
        wave.rise + wave.width + wave.fall > wave.period)
      throw std::invalid_argument(where + " has invalid PULSE timing");
  } else if (wave.kind == "sin") {
    if (value.size() != 7) throw std::invalid_argument("Unexpected SIN parameters");
    wave.offset = number(value, "offset", where + ".waveform");
    wave.amplitude = number(value, "amplitude", where + ".waveform");
    wave.frequency = number(value, "frequency", where + ".waveform");
    wave.delay = number(value, "delay", where + ".waveform");
    wave.damping = number(value, "damping", where + ".waveform");
    wave.phase = number(value, "phase", where + ".waveform");
    if (wave.frequency < 0 || wave.delay < 0 || wave.damping < 0)
      throw std::invalid_argument(where + " has invalid SIN parameters");
  } else throw std::invalid_argument(where + " waveform type must be pulse or sin");
  return wave;
}

double source_value(const Element& element, double time, bool transient)
{
  if (!transient || element.wave.kind.empty()) return element.value;
  const Waveform& w = element.wave;
  if (w.kind == "pulse") {
    if (time < w.delay) return w.low;
    const double phase = std::fmod(time - w.delay, w.period);
    if (w.rise > 0 && phase < w.rise) return w.low + (w.high - w.low) * phase / w.rise;
    if (phase < w.rise + w.width) return w.high;
    if (w.fall > 0 && phase < w.rise + w.width + w.fall)
      return w.high + (w.low - w.high) * (phase - w.rise - w.width) / w.fall;
    return w.low;
  }
  if (time < w.delay) return w.offset + w.amplitude * std::sin(w.phase * (std::acos(-1.0) / 180.0));
  const double local = time - w.delay;
  return w.offset +
         w.amplitude * std::exp(-w.damping * local) *
           std::sin(2.0 * std::acos(-1.0) * w.frequency * local + w.phase * (std::acos(-1.0) / 180.0));
}

struct SolveResult {
  std::vector<Complex> x;
  double max_kcl = 0, max_kvl = 0;
};

SolveResult solve(std::vector<std::vector<Complex>> a, std::vector<Complex> b,
                  const std::vector<std::string>& nodes, const std::vector<std::string>& branch_names)
{
  const std::size_t n = b.size();
  const auto original_a = a;
  const auto original_b = b;
  std::vector<double> scales(n, 0.0);
  for (std::size_t r = 0; r < n; ++r)
    for (const auto& value : a[r]) scales[r] = std::max(scales[r], std::abs(value));
  for (std::size_t c = 0; c < n; ++c) {
    std::size_t pivot = c;
    double score = -1;
    for (std::size_t r = c; r < n; ++r) {
      const double candidate = scales[r] == 0 ? 0 : std::abs(a[r][c]) / scales[r];
      if (candidate > score) score = candidate, pivot = r;
    }
    if (score <= kPivotTolerance) {
      throw std::invalid_argument(c < nodes.size()
                                    ? "MNA singular KCL at node " + nodes[c]
                                    : "MNA singular KVL at branch " + branch_names[c - nodes.size()]);
    }
    if (pivot != c)
      std::swap(a[pivot], a[c]), std::swap(b[pivot], b[c]), std::swap(scales[pivot], scales[c]);
    const Complex diagonal = a[c][c];
    for (std::size_t r = c + 1; r < n; ++r) {
      const Complex factor = a[r][c] / diagonal;
      if (factor == Complex{}) continue;
      a[r][c] = {};
      for (std::size_t j = c + 1; j < n; ++j) a[r][j] -= factor * a[c][j];
      b[r] -= factor * b[c];
    }
  }
  std::vector<Complex> x(n);
  for (std::size_t back = n; back > 0; --back) {
    const auto r = back - 1;
    Complex value = b[r];
    for (std::size_t c = r + 1; c < n; ++c) value -= a[r][c] * x[c];
    x[r] = value / a[r][r];
    if (!std::isfinite(x[r].real()) || !std::isfinite(x[r].imag()))
      throw std::invalid_argument("MNA solution contains non-finite values");
  }
  double max_kcl = 0, max_kvl = 0;
  for (std::size_t r = 0; r < n; ++r) {
    Complex residual = -original_b[r];
    double scale = std::abs(original_b[r]);
    for (std::size_t c = 0; c < n; ++c)
      residual += original_a[r][c] * x[c], scale += std::abs(original_a[r][c] * x[c]);
    if (!std::isfinite(residual.real()) || !std::isfinite(residual.imag()) || !std::isfinite(scale))
      throw std::invalid_argument(r < nodes.size() ? "MNA KCL residual is non-finite at node " + nodes[r]
                                                   : "MNA KVL residual is non-finite at branch " +
                                                       branch_names[r - nodes.size()]);
    if (r < nodes.size()) max_kcl = std::max(max_kcl, std::abs(residual));
    else max_kvl = std::max(max_kvl, std::abs(residual));
    if (std::abs(residual) > 1e-9 * std::max(scale, 1e-12) + 1e-12)
      throw std::invalid_argument(r < nodes.size() ? "MNA KCL residual failed at node " + nodes[r]
                                                   : "MNA KVL residual failed at branch " +
                                                       branch_names[r - nodes.size()]);
  }
  return {.x = std::move(x), .max_kcl = max_kcl, .max_kvl = max_kvl};
}

Json ac_json(Complex value)
{
  const double magnitude = std::abs(value);
  if (!std::isfinite(magnitude)) throw std::invalid_argument("MNA AC magnitude overflow");
  const double db = 20 * std::log10(std::max(magnitude, 1e-15));
  const double phase = std::arg(value) * (180.0 / std::acos(-1.0));
  return {{"real", value.real()},
          {"imag", value.imag()},
          {"magnitude", magnitude},
          {"db", db},
          {"phase", phase}};
}

}  // namespace

Json mna(const Json& args)
{
  if (!args.is_object() || !args.contains("components") || !args["components"].is_array())
    throw std::invalid_argument("MNA arguments require a components array");
  const Json& input = args["components"];
  if (input.empty() || input.size() > kMaxElements)
    throw std::invalid_argument("MNA component count must be 1-2048");
  std::vector<Element> elements;
  std::unordered_map<std::string, std::size_t> node_ids;
  std::vector<std::string> nodes;
  std::unordered_map<std::string, bool> names;
  auto const intern = [&](const std::string& node) {
    if (node == "0") return kGround;
    const auto canonical = lower_name(node);
    auto const it = node_ids.find(canonical);
    if (it != node_ids.end()) return it->second;
    if (nodes.size() >= kMaxNodes) throw std::invalid_argument("MNA exceeds 512 non-ground nodes");
    const auto id = nodes.size();
    nodes.push_back(canonical);
    node_ids.emplace(canonical, id);
    return id;
  };
  std::size_t source_count = 0;
  // Subcircuit models wired to one net may short a terminal pair. The stamps cancel then.
  const bool flattened = args.value("flattened", false);
  for (std::size_t index = 0; index < input.size(); ++index) {
    const Json& item = input[index];
    const std::string where = "components[" + std::to_string(index) + "]";
    if (!item.is_object()) throw std::invalid_argument(where + " must be an object");
    Element e;
    e.name = string_field(item, "name", where);
    e.type = string_field(item, "type", where);
    const bool transistor = e.type == "Q", mos = e.type == "M",
               controlled = e.type == "E" || e.type == "G", mirrored = e.type == "F" || e.type == "H";
    const auto listed = [](std::string_view key, std::initializer_list<std::string_view> keys) {
      return std::ranges::find(keys, key) != keys.end();
    };
    for (const auto& [key, field] : item.items()) {
      if (key == "type" || key == "name") continue;
      if ((key == "a" || key == "b") && !transistor && !mos) continue;
      if (key == "value" && !e.junction()) continue;
      if ((e.type == "V" || e.type == "I") && listed(key, {"ac", "phase", "waveform"})) continue;
      if (controlled && listed(key, {"cp", "cn"})) continue;
      if (mirrored && key == "control") continue;
      if (e.type == "D" && listed(key, {"model", "is", "n", "bv", "ibv", "nbv", "ikf"})) continue;
      if (transistor && listed(key, {"c", "b", "e", "model", "is", "bf", "br", "vaf", "var", "nf", "nr",
                                     "ikf", "ikr", "ise", "ne", "isc", "nc"}))
        continue;
      if (mos && listed(key, {"d", "g", "s", "bulk", "model", "is", "kp", "vto", "lambda", "gamma",
                              "phi", "w", "l"}))
        continue;
      throw std::invalid_argument(std::string(where).append(": unsupported field ").append(key));
    }
    e.a = string_field(item, transistor ? "c" : mos ? "d" : "a", where);
    e.b = string_field(item, mos ? "g" : "b", where);
    if (!e.junction()) e.value = number(item, "value", where);
    if (e.type != "R" && e.type != "L" && e.type != "C" && e.type != "V" && e.type != "I" &&
        !controlled && !mirrored && !e.junction())
      throw std::invalid_argument(where + ".type must be R, L, C, V, I, E, G, F, H, D, Q, or M");
    if (mirrored) e.control = lower_name(string_field(item, "control", where));
    if (e.junction()) {
      const auto read = [&](const char *key, double& target) {
        target = number(item, key, where, true, target);
      };
      const auto check = [&](bool ok, const char *what) {
        if (!ok) throw std::invalid_argument(where + " needs " + what);
      };
      read("is", e.is);
      check(e.is > 0, "a positive is");
      if (e.type == "D") {
        read("n", e.n);
        e.nbv = e.n;
        read("nbv", e.nbv);
        read("bv", e.bv);
        read("ibv", e.ibv);
        read("ikf", e.ikf);
        check(e.n > 0 && e.nbv > 0 && e.ibv > 0 && e.bv >= 0 && e.ikf >= 0,
              "positive n, nbv and ibv and bv and ikf of at least 0");
        if (e.bv > 0) e.xbv = breakdownVoltage(e);
      } else if (transistor) {
        for (const auto& [key, target] :
             {std::pair{"bf", &e.bf}, std::pair{"br", &e.br}, std::pair{"nf", &e.nf},
              std::pair{"nr", &e.nr}, std::pair{"ne", &e.ne}, std::pair{"nc", &e.nc}}) {
          read(key, *target);
          check(*target > 0, "positive bf, br, nf, nr, ne and nc");
        }
        for (const auto& [key, target] :
             {std::pair{"vaf", &e.vaf}, std::pair{"var", &e.var}, std::pair{"ikf", &e.ikf},
              std::pair{"ikr", &e.ikr}, std::pair{"ise", &e.ise}, std::pair{"isc", &e.isc}}) {
          read(key, *target);
          check(*target >= 0, "vaf, var, ikf, ikr, ise and isc of at least 0");
        }
      } else {
        for (const auto& [key, target] : {std::pair{"kp", &e.kp}, std::pair{"phi", &e.phi},
                                          std::pair{"w", &e.w}, std::pair{"l", &e.l}}) {
          read(key, *target);
          check(*target > 0, "positive kp, phi, w and l");
        }
        read("vto", e.vto);
        read("lambda", e.lambda);
        read("gamma", e.gamma);
        check(e.lambda >= 0 && e.gamma >= 0, "lambda and gamma of at least 0");
      }
    }
    if (transistor || mos) {
      const auto model = lower_name(string_field(item, "model", where));
      const auto *positive = mos ? "nmos" : "npn", *negative = mos ? "pmos" : "pnp";
      if (model != positive && model != negative)
        throw std::invalid_argument(where + ".model must be " + positive + " or " + negative);
      e.polarity = model == negative ? -1 : 1;
    }
    if ((e.type == "R" || e.type == "L" || e.type == "C") && e.value <= 0)
      throw std::invalid_argument(where + " passive value must be positive");
    e.name = lower_name(e.name);
    if (!names.emplace(e.name, true).second)
      throw std::invalid_argument("duplicate MNA component " + e.name);
    if (!flattened && !transistor && !mos && lower_name(e.a) == lower_name(e.b))
      throw std::invalid_argument(where + " terminals must differ");
    e.ia = intern(e.a);
    e.ib = intern(e.b);
    if (transistor) e.ie = intern(string_field(item, "e", where));
    if (mos) {
      const auto source = string_field(item, "s", where);
      e.ie = intern(source);
      e.ibulk = intern(item.contains("bulk") ? string_field(item, "bulk", where) : source);
    }
    if (controlled) {
      e.icp = intern(string_field(item, "cp", where));
      e.icn = intern(string_field(item, "cn", where));
    }
    if (e.type == "V" || e.type == "L" || e.type == "E" || e.type == "H") ++source_count;
    if (source_count > kMaxBranches)
      throw std::invalid_argument("MNA exceeds 128 voltage and inductor branches");
    e.ac = item.contains("ac") ? number(item, "ac", where) : 0.0;
    e.ac_phase = item.contains("phase") ? number(item, "phase", where) : 0.0;
    if (e.ac < 0) throw std::invalid_argument(where + ".ac magnitude must not be negative");
    if (item.contains("waveform")) {
      if (e.type != "V" && e.type != "I")
        throw std::invalid_argument(where + " waveform is only valid on V or I sources");
      e.wave = read_waveform(item, where);
    }
    elements.push_back(std::move(e));
  }
  for (auto& e : elements) {
    if (e.control.empty()) continue;
    const auto found = std::ranges::find_if(
      elements, [&](const Element& other) { return other.type == "V" && other.name == e.control; });
    if (found == elements.end())
      throw std::invalid_argument(e.name +
                                  " follows the current of an unknown voltage source: " + e.control);
    e.source = static_cast<std::size_t>(found - elements.begin());
  }
  const bool nonlinear = std::ranges::any_of(elements, [](const Element& e) { return e.junction(); });

  std::string analysis = "dc";
  bool transient = args.contains("step") || args.contains("steps");
  if (transient && (!args.contains("step") || !args.contains("steps")))
    throw std::invalid_argument("transient requires both step and steps");
  double dt = 0;
  std::size_t steps = 1;
  if (transient) {
    dt = number(args, "step", "args");
    const double raw_steps = number(args, "steps", "args");
    if (dt <= 0 || raw_steps < 1 || std::floor(raw_steps) != raw_steps || raw_steps > kMaxSamples)
      throw std::invalid_argument(
        "transient step must be positive and steps an integer from 1 to 100000");
    steps = static_cast<std::size_t>(raw_steps);
    if (!std::isfinite(dt * static_cast<double>(steps)))
      throw std::invalid_argument("transient stop time must be finite");
    analysis = "tran";
  }
  if (args.contains("uic") && (!transient || !args["uic"].is_boolean()))
    throw std::invalid_argument("uic must be boolean and requires transient analysis");

  const Json *sweep = args.contains("sweep") ? &args["sweep"] : nullptr;
  double sweep_start = 0, sweep_stop = 0, sweep_step = 0;
  std::size_t sweep_points = 1;
  std::string sweep_type, sweep_scale, sweep_source;
  if (sweep) {
    if (transient || !sweep->is_object() || !sweep->contains("type") || !(*sweep)["type"].is_string())
      throw std::invalid_argument(
        "sweep must be an object and cannot be combined with transient options");
    sweep_type = (*sweep)["type"].get<std::string>();
    if (sweep_type == "ac") {
      analysis = "ac";
      sweep_scale = string_field(*sweep, "scale", "sweep");
      sweep_start = number(*sweep, "start", "sweep");
      sweep_stop = number(*sweep, "stop", "sweep");
      const double count = number(*sweep, "points", "sweep");
      if (std::floor(count) != count || count < (sweep_scale == "lin" ? 2 : 1) || count > 10000 ||
          (sweep_scale != "dec" && sweep_scale != "lin" && sweep_scale != "oct"))
        throw std::invalid_argument("AC points must be an integer in range and scale dec, lin, or oct");
      const auto per = static_cast<std::size_t>(count);
      if ((sweep_scale == "lin" && (sweep_start < 0 || sweep_stop < sweep_start)) ||
          (sweep_scale != "lin" && (sweep_start <= 0 || sweep_stop <= sweep_start)))
        throw std::invalid_argument("AC sweep range is invalid");
      if (sweep_scale == "lin") sweep_points = sweep_start == sweep_stop ? 1 : per;
      else {
        const double span = (sweep_scale == "dec" ? std::log10(sweep_stop / sweep_start)
                                                  : std::log2(sweep_stop / sweep_start)) *
                            per;
        if (!std::isfinite(span) || span > kMaxSamples)
          throw std::invalid_argument("AC sweep exceeds sample limit");
        sweep_points = static_cast<std::size_t>(std::floor(span + 1e-10)) + 1;
      }
    } else if (sweep_type == "dc") {
      analysis = "dc";
      sweep_source = string_field(*sweep, "source", "sweep");
      sweep_start = number(*sweep, "start", "sweep");
      sweep_stop = number(*sweep, "stop", "sweep");
      sweep_step = number(*sweep, "step", "sweep");
      if (sweep_step == 0 || (sweep_stop - sweep_start) * sweep_step < 0)
        throw std::invalid_argument("DC sweep step direction is invalid");
      const double count = std::floor(std::abs((sweep_stop - sweep_start) / sweep_step) + 1e-10) + 1;
      if (!std::isfinite(count) || count > kMaxSamples ||
          std::abs(sweep_start + (count - 1) * sweep_step - sweep_stop) >
            1e-8 * std::max(1.0, std::abs(sweep_stop)))
        throw std::invalid_argument("DC sweep stop must land on a bounded step grid");
      sweep_points = static_cast<std::size_t>(count);
      const auto source_name = std::ranges::find_if(elements, [&](const Element& e) {
        if (e.name.size() != sweep_source.size()) return false;
        for (std::size_t i = 0; i < e.name.size(); ++i) {
          const char a =
            e.name[i] >= 'A' && e.name[i] <= 'Z' ? static_cast<char>(e.name[i] - 'A' + 'a') : e.name[i];
          const char b = sweep_source[i] >= 'A' && sweep_source[i] <= 'Z'
                           ? static_cast<char>(sweep_source[i] - 'A' + 'a')
                           : sweep_source[i];
          if (a != b) return false;
        }
        return true;
      });
      if (source_name == elements.end() || (source_name->type != "V" && source_name->type != "I"))
        throw std::invalid_argument("DC sweep source must name a voltage or current source");
    } else throw std::invalid_argument("sweep.type must be ac or dc");
  }

  const auto run_point = [&](double time, bool ac_mode, double omega, const std::string& swept_source,
                             double swept_value, const std::vector<double>& cap_prev,
                             const std::vector<double>& ind_prev, double transient_dt,
                             const std::vector<Linearised>& devices) -> SolveResult {
    std::vector<std::size_t> branch_ids(elements.size(), kGround);
    std::vector<std::string> branch_names;
    std::size_t branches = 0;
    for (std::size_t i = 0; i < elements.size(); ++i) {
      const auto& e = elements[i];
      if (e.type == "V" || e.type == "E" || e.type == "H" ||
          (e.type == "L" && (!ac_mode || omega == 0.0))) {
        branch_ids[i] = nodes.size() + branches++;
        branch_names.push_back(e.name);
        elements[i].branch = branch_ids[i];
      } else elements[i].branch = kGround;
    }
    const std::size_t dimension = nodes.size() + branches;
    if (dimension == 0) throw std::invalid_argument("MNA has no unknowns");
    std::vector<std::vector<Complex>> matrix(dimension, std::vector<Complex>(dimension));
    std::vector<Complex> rhs(dimension);
    auto const stamp_y = [&](std::size_t a, std::size_t b, Complex y) {
      if (a != kGround) matrix[a][a] += y;
      if (b != kGround) matrix[b][b] += y;
      if (a != kGround && b != kGround) matrix[a][b] -= y, matrix[b][a] -= y;
    };
    auto const stamp_branch = [&](std::size_t a, std::size_t b, std::size_t k, Complex diagonal,
                                  Complex source) {
      if (a != kGround) matrix[a][k] += 1, matrix[k][a] += 1;
      if (b != kGround) matrix[b][k] -= 1, matrix[k][b] -= 1;
      matrix[k][k] += diagonal;
      rhs[k] += source;
    };
    for (std::size_t i = 0; i < elements.size(); ++i) {
      const Element& e = elements[i];
      const std::size_t branch = branch_ids[i];
      const bool is_swept = !swept_source.empty() && lower_name(e.name) == lower_name(swept_source);
      if (e.type == "R") stamp_y(e.ia, e.ib, Complex(1.0 / e.value, 0));
      else if (e.type == "C") {
        if (ac_mode) stamp_y(e.ia, e.ib, Complex(0, omega * e.value));
        else if (transient_dt > 0) {
          const double conductance = e.value / transient_dt;
          stamp_y(e.ia, e.ib, Complex(conductance, 0));
          const double history = conductance * cap_prev[i];
          if (e.ia != kGround) rhs[e.ia] += history;
          if (e.ib != kGround) rhs[e.ib] -= history;
        }
      } else if (e.type == "L") {
        if (ac_mode && omega > 0.0) stamp_y(e.ia, e.ib, Complex(0, -1.0 / (omega * e.value)));
        else {
          const double resistance = transient_dt > 0 ? e.value / transient_dt : 0;
          const double history = transient_dt > 0 ? -resistance * ind_prev[i] : 0;
          stamp_branch(e.ia, e.ib, branch, Complex(-resistance, 0), Complex(history, 0));
        }
      } else if (e.type == "V") {
        Complex source;
        if (ac_mode) source = std::polar(e.ac, e.ac_phase * (std::acos(-1.0) / 180.0));
        else source = is_swept ? swept_value : source_value(e, time, transient);
        stamp_branch(e.ia, e.ib, branch, {}, source);
      } else if (e.type == "I") {
        Complex current;
        if (ac_mode) current = std::polar(e.ac, e.ac_phase * (std::acos(-1.0) / 180.0));
        else current = is_swept ? swept_value : source_value(e, time, transient);
        if (e.ia != kGround) rhs[e.ia] -= current;
        if (e.ib != kGround) rhs[e.ib] += current;
      } else if (e.type == "E" || e.type == "H") {
        stamp_branch(e.ia, e.ib, branch, {}, {});
        if (e.type == "H") matrix[branch][branch_ids[e.source]] -= e.value;
        else {
          if (e.icp != kGround) matrix[branch][e.icp] -= e.value;
          if (e.icn != kGround) matrix[branch][e.icn] += e.value;
        }
      } else if (e.type == "G" || e.type == "F") {
        // The current leaves node a and enters node b.
        const auto follow = [&](std::size_t column, double gain) {
          if (column == kGround) return;
          if (e.ia != kGround) matrix[e.ia][column] += gain;
          if (e.ib != kGround) matrix[e.ib][column] -= gain;
        };
        if (e.type == "F") follow(branch_ids[e.source], e.value);
        else {
          follow(e.icp, e.value);
          follow(e.icn, -e.value);
        }
      }
    }
    for (const auto& device : devices) {
      for (std::size_t r = 0; r < device.count; ++r) {
        const auto row = device.node[r];
        if (row == kGround) continue;
        for (std::size_t c = 0; c < device.count; ++c)
          if (device.node[c] != kGround) matrix[row][device.node[c]] += device.g[r][c];
        if (!ac_mode) rhs[row] -= device.constant[r];
      }
    }
    for (std::size_t r = 0; r < dimension; ++r) {
      if (!std::isfinite(rhs[r].real()) || !std::isfinite(rhs[r].imag()))
        throw std::invalid_argument("MNA right side is not finite");
      for (const auto& value : matrix[r])
        if (!std::isfinite(value.real()) || !std::isfinite(value.imag()))
          throw std::invalid_argument("MNA matrix is not finite");
    }
    return solve(std::move(matrix), std::move(rhs), nodes, branch_names);
  };

  const std::size_t runs = transient ? steps : (sweep ? sweep_points : 1);
  const auto dimension_bound = static_cast<std::uint64_t>(nodes.size() + source_count);
  if (dimension_bound * dimension_bound * dimension_bound * runs > kMaxWork ||
      static_cast<std::uint64_t>(runs) * (nodes.size() + source_count + elements.size()) >
        kMaxSampleValues)
    throw std::invalid_argument("MNA request exceeds bounded solve work or sample storage");

  // Diodes and transistors: junction voltages of the last linearisation and the last solution.
  std::vector<Junctions> junctions(elements.size(), Junctions{});
  std::vector<double> previous(nodes.size(), 0.0);
  std::uint64_t solves = 0;
  const auto start_junctions = [&] {
    for (std::size_t i = 0; i < elements.size(); ++i) {
      const auto& e = elements[i];
      if (e.type == "M") junctions[i] = {e.polarity * e.vto + 0.5, 0, 0};
      else if (e.junction()) {
        const double vt = (e.type == "D" ? e.n : e.nf) * kThermalVoltage;
        junctions[i] = {vt * std::log(vt / (std::numbers::sqrt2 * e.is)), 0, 0};
      }
    }
    std::ranges::fill(previous, 0.0);
  };
  // Junction voltages of element e at these node voltages.
  const auto across = [&](const Element& e, const std::vector<Complex>& x) -> Junctions {
    const auto at = [&](std::size_t n) { return n == kGround ? 0.0 : x[n].real(); };
    const double p = e.polarity;
    if (e.type == "D") return {at(e.ia) - at(e.ib), 0, 0};
    if (e.type == "Q") return {p * (at(e.ib) - at(e.ie)), p * (at(e.ib) - at(e.ia)), 0};
    return {p * (at(e.ib) - at(e.ie)), p * (at(e.ia) - at(e.ie)), p * (at(e.ibulk) - at(e.ie))};
  };
  const auto solve_at = [&](double time, const std::string& swept_source, double swept_value,
                            const std::vector<double>& cap_prev, const std::vector<double>& ind_prev,
                            double transient_dt) -> SolveResult {
    if (!nonlinear)
      return run_point(time, false, 0, swept_source, swept_value, cap_prev, ind_prev, transient_dt, {});
    std::string worst;
    const auto iterate = [&](double gmin, SolveResult& result) {
      for (std::size_t iteration = 0; iteration < kMaxNewtonIterations; ++iteration) {
        std::vector<Linearised> devices;
        for (std::size_t i = 0; i < elements.size(); ++i)
          if (elements[i].junction()) devices.push_back(linearise(elements[i], junctions[i], gmin));
        const auto unknowns = static_cast<std::uint64_t>(nodes.size() + source_count);
        if (unknowns * unknowns * unknowns * ++solves > kMaxWork)
          throw std::invalid_argument("MNA request exceeds bounded solve work");
        result = run_point(time, false, 0, swept_source, swept_value, cap_prev, ind_prev, transient_dt,
                           devices);
        bool converged = iteration > 0;
        const auto moved = [&](double next, double last) {
          return std::abs(next - last) > 1e-9 + 1e-9 * std::abs(next);
        };
        for (std::size_t i = 0; i < elements.size(); ++i) {
          const auto& e = elements[i];
          if (!e.junction()) continue;
          const auto next = across(e, result.x);
          for (std::size_t j = 0; j < next.size(); ++j)
            if (moved(next[j], junctions[i][j])) converged = false, worst = e.name;
          junctions[i] = limited(e, next, junctions[i]);
        }
        for (std::size_t n = 0; n < nodes.size(); ++n) {
          if (moved(result.x[n].real(), previous[n])) converged = false;
          previous[n] = result.x[n].real();
        }
        if (converged) return true;
      }
      return false;
    };
    SolveResult result;
    if (iterate(kGmin, result)) return result;
    // Start again with leaky junctions and tighten them step by step.
    start_junctions();
    bool converged = true;
    for (double gmin = 1e-2; converged && gmin > kGmin * 2; gmin /= 10)
      converged = iterate(gmin, result);
    if (converged && iterate(kGmin, result)) return result;
    throw std::invalid_argument("MNA did not converge at diode or transistor " + worst);
  };
  if (nonlinear) start_junctions();

  std::vector<double> cap_previous(elements.size(), 0.0), ind_previous(elements.size(), 0.0);
  if (transient && args.value("uic", false) == false) {
    const auto op = solve_at(0, "", 0, cap_previous, ind_previous, 0);
    for (std::size_t i = 0; i < elements.size(); ++i) {
      const auto& e = elements[i];
      if (e.type == "C")
        cap_previous[i] =
          (e.ia == kGround ? 0 : op.x[e.ia].real()) - (e.ib == kGround ? 0 : op.x[e.ib].real());
      else if (e.type == "L") ind_previous[i] = op.x[e.branch].real();
    }
  }
  // Small signal AC: slopes of the diodes and transistors at the DC operating point.
  std::vector<Linearised> small;
  if (nonlinear && sweep && sweep_type == "ac") {
    const auto op = solve_at(0, "", 0, cap_previous, ind_previous, 0);
    for (const auto& e : elements) {
      if (!e.junction()) continue;
      small.push_back(linearise(e, across(e, op.x), kGmin));
    }
  }
  Json samples = Json::array();
  double max_kcl_residual = 0, max_kvl_residual = 0;
  for (std::size_t index = 0; index < runs; ++index) {
    double time = transient ? dt * static_cast<double>(index + 1) : 0;
    double omega = 0;
    double sweep_value = 0;
    std::string swept_source;
    if (sweep && sweep_type == "ac") {
      if (sweep_scale == "lin")
        omega =
          2 * std::acos(-1.0) *
          (sweep_points == 1 ? sweep_start
                             : sweep_start + (sweep_stop - sweep_start) * index / (sweep_points - 1));
      else if (sweep_scale == "dec")
        omega =
          2 * std::acos(-1.0) *
          (sweep_points == 1 ? sweep_start
                             : sweep_start * std::pow(sweep_stop / sweep_start,
                                                      static_cast<double>(index) / (sweep_points - 1)));
      else
        omega = 2 * std::acos(-1.0) * sweep_start *
                std::pow(2.0, static_cast<double>(index) / number(*sweep, "points", "sweep"));
      if (sweep_scale == "oct" && omega / (2 * std::acos(-1.0)) > sweep_stop * (1 + 1e-12))
        throw std::invalid_argument("OCT frequency grid exceeded stop");
    } else if (sweep && sweep_type == "dc") {
      swept_source = sweep_source;
      sweep_value = sweep_start + index * sweep_step;
    }
    const auto result =
      sweep && sweep_type == "ac"
        ? run_point(time, true, omega, swept_source, sweep_value, cap_previous, ind_previous,
                    transient ? dt : 0, small)
        : solve_at(time, swept_source, sweep_value, cap_previous, ind_previous, transient ? dt : 0);
    max_kcl_residual = std::max(max_kcl_residual, result.max_kcl);
    max_kvl_residual = std::max(max_kvl_residual, result.max_kvl);
    auto const node_value = [&](std::size_t n) { return n == kGround ? Complex{} : result.x[n]; };
    Json voltages = Json::object();
    voltages["0"] = sweep && sweep_type == "ac" ? ac_json({}) : Json(0.0);
    for (std::size_t n = 0; n < nodes.size(); ++n)
      voltages[nodes[n]] = sweep && sweep_type == "ac" ? ac_json(result.x[n]) : Json(result.x[n].real());
    Json currents = Json::object();
    Json terminals = Json::object();
    const auto value = [&](Complex x) {
      return sweep && sweep_type == "ac" ? ac_json(x) : Json(x.real());
    };
    std::size_t device = 0;
    for (std::size_t i = 0; i < elements.size(); ++i) {
      const auto& e = elements[i];
      Complex current{};
      if (e.type == "R") current = (node_value(e.ia) - node_value(e.ib)) / e.value;
      else if (e.junction()) {
        std::array<Complex, 4> into{};
        if (sweep && sweep_type == "ac") {
          const auto& slopes = small[device++];
          for (std::size_t r = 0; r < slopes.count; ++r)
            for (std::size_t c = 0; c < slopes.count; ++c)
              into[r] += slopes.g[r][c] * node_value(slopes.node[c]);
        } else {
          const auto exact = linearise(e, across(e, result.x), kGmin);
          for (std::size_t r = 0; r < exact.count; ++r) into[r] = exact.current[r];
        }
        current = into[0];
        // Currents into collector, base, emitter or into drain, gate, source, bulk.
        if (e.type != "D") {
          auto& list = terminals[e.name] = Json::array();
          for (std::size_t r = 0; r < (e.type == "Q" ? 3uz : 4uz); ++r) list.push_back(value(into[r]));
        }
      } else if (e.type == "E" || e.type == "H") current = result.x[e.branch];
      else if (e.type == "G") current = e.value * (node_value(e.icp) - node_value(e.icn));
      else if (e.type == "F") current = e.value * result.x[elements[e.source].branch];
      else if (e.type == "C" && transient) {
        const double previous = cap_previous[i];
        current = e.value / dt * ((node_value(e.ia) - node_value(e.ib)).real() - previous);
      } else if (e.type == "C" && sweep && sweep_type == "ac")
        current = Complex(0, 2 * std::acos(-1.0) * (omega / (2 * std::acos(-1.0))) * e.value) *
                  (node_value(e.ia) - node_value(e.ib));
      else if (e.type == "L") {
        if (sweep && sweep_type == "ac" && omega > 0.0)
          current = Complex(0, -1.0 / (omega * e.value)) * (node_value(e.ia) - node_value(e.ib));
        else current = result.x[e.branch];
      } else if (e.type == "V") current = result.x[e.branch];
      else if (e.type == "I")
        current =
          (lower_name(swept_source) == lower_name(e.name)
             ? Complex(sweep_value, 0)
             : (sweep && sweep_type == "ac" ? std::polar(e.ac, e.ac_phase * (std::acos(-1.0) / 180.0))
                                            : Complex(source_value(e, time, transient), 0)));
      if (!std::isfinite(current.real()) || !std::isfinite(current.imag()))
        throw std::invalid_argument("MNA current for " + e.name + " is non-finite");
      currents[e.name] = sweep && sweep_type == "ac" ? ac_json(current) : Json(current.real());
    }
    Json sample;
    if (transient)
      sample = {{"time", time}, {"voltages", std::move(voltages)}, {"currents", std::move(currents)}};
    else if (sweep && sweep_type == "ac")
      sample = {{"frequency", omega / (2 * std::acos(-1.0))},
                {"voltages", std::move(voltages)},
                {"currents", std::move(currents)}};
    else
      sample = {{"sweep", sweep ? sweep_start + index * sweep_step : 0.0},
                {"voltages", std::move(voltages)},
                {"currents", std::move(currents)}};
    if (!terminals.empty()) sample["terminals"] = std::move(terminals);
    samples.push_back(std::move(sample));
    if (transient) {
      for (std::size_t i = 0; i < elements.size(); ++i) {
        const auto& e = elements[i];
        if (e.type == "C") cap_previous[i] = (node_value(e.ia) - node_value(e.ib)).real();
        else if (e.type == "L") {
          const auto branch = e.branch;
          ind_previous[i] = result.x[branch].real();
        }
      }
    }
  }
  Json sweep_result = Json::object();
  if (sweep && sweep_type == "dc")
    sweep_result = {{"type", "dc"},
                    {"source", lower_name(sweep_source)},
                    {"start", sweep_start},
                    {"stop", sweep_stop},
                    {"step", sweep_step}};
  else if (sweep && sweep_type == "ac")
    sweep_result = {{"type", "ac"},
                    {"scale", sweep_scale},
                    {"points", number(*sweep, "points", "sweep")},
                    {"start", sweep_start},
                    {"stop", sweep_stop}};
  else if (transient) sweep_result = {{"step", dt}, {"steps", steps}};
  return Json{{"analysis", analysis},
              {"backend", "mna"},
              {"sweep", std::move(sweep_result)},
              {"samples", std::move(samples)},
              {"residuals", {{"maxKcl", max_kcl_residual}, {"maxKvl", max_kvl_residual}}}};
}

}  // namespace scadagent::eda
