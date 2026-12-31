#include "compact.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"
#include "../mos/mos.h"
#include "../bsimdc/bsimdc.h"

namespace scadagent::eda {
namespace {

constexpr double kEps0 = 8.8541878128e-12;
constexpr double kVt = 0.025864925786;
constexpr std::size_t kMaxElements = 128;
constexpr std::size_t kMaxNodes = 64;
constexpr std::size_t kMaxSamples = 501;
constexpr std::size_t kMaxIterations = 50;

std::string lower(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

std::string upper(std::string value)
{
  for (char& c : value)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return value;
}

bool safeToken(const std::string& text)
{
  if (text.empty() || text.size() > 64) return false;
  for (unsigned char const c : text)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
      return false;
  return true;
}

double numeric(const Json& object, const char *key, double fallback, bool required = false)
{
  if (!object.contains(key)) {
    if (required) throw std::invalid_argument(std::string("model requires '") + key + "'");
    return fallback;
  }
  if (!object[key].is_number())
    throw std::invalid_argument(std::string("model '") + key + "' must be numeric");
  const double result = object[key].get<double>();
  if (!std::isfinite(result))
    throw std::invalid_argument(std::string("model '") + key + "' must be finite");
  return result;
}

struct Model {
  std::string name;
  int polarity = 1;
  int level = 49;
  std::string version;
  double vth0 = 0;
  double u0 = 0;
  double tox = 0;
  double k1 = 0;
  double phi = 0.7;
  double ua = 0;
  double ub = 0;
  double vsat = 0;
  double lambda = 0;
};

Model parseModel(const Json& input)
{
  if (!input.is_object() || !input.contains("type") || !input["type"].is_string() ||
      !input.contains("level") || !input["level"].is_number_integer() || !input.contains("name") ||
      !input["name"].is_string() || !safeToken(input["name"].get<std::string>()) ||
      !input.contains("parameters") || !input["parameters"].is_object())
    throw std::invalid_argument(
      "MOS model requires a safe name, type, level, and numeric parameters object");
  if (input.contains("nativeCompatible") &&
      (!input["nativeCompatible"].is_boolean() || !input["nativeCompatible"].get<bool>()))
    throw std::invalid_argument("PDK marks this model incompatible with the native BSIM subset");
  const std::set<std::string> modelFields{"name",    "type",       "level",
                                          "version", "parameters", "nativeCompatible"};
  for (auto it = input.begin(); it != input.end(); ++it)
    if (!modelFields.contains(it.key()))
      throw std::invalid_argument("unsupported MOS model field '" + it.key() + "'");
  const std::string type = lower(input["type"].get<std::string>());
  if (type != "nmos" && type != "pmos")
    throw std::invalid_argument("compact supports NMOS and PMOS only");
  if (!input["level"].is_number_integer() || (input["level"] != 49 && input["level"] != 54))
    throw std::invalid_argument("compact supports BSIM3 LEVEL=49 or BSIM4 LEVEL=54 only");
  const auto& original = input["parameters"];
  Json p = Json::object();
  for (auto it = original.begin(); it != original.end(); ++it) {
    const std::string key = lower(it.key());
    if (p.contains(key))
      throw std::invalid_argument("duplicate case-insensitive model parameter '" + key + "'");
    p[key] = it.value();
  }
  const std::set<std::string> accepted{"level", "version", "vth0", "u0",   "tox",   "k1",
                                       "phi",   "ua",      "ub",   "vsat", "lambda"};
  for (auto it = p.begin(); it != p.end(); ++it)
    if (!accepted.contains(lower(it.key())))
      throw std::invalid_argument("unsupported native BSIM parameter '" + it.key() + "'");
  if (p.contains("level") && p["level"] != input["level"])
    throw std::invalid_argument("model level metadata disagrees");
  if (input.contains("version") && !input["version"].is_string())
    throw std::invalid_argument("model version must be a string");
  if (p.contains("version") && !p["version"].is_string())
    throw std::invalid_argument("model version must be a string");
  if (p.contains("version") && input.contains("version") && p["version"] != input["version"])
    throw std::invalid_argument("model version metadata disagrees");
  Model m;
  m.name = input.value("name", std::string("native_bsim"));
  m.polarity = type == "nmos" ? 1 : -1;
  m.level = input["level"].get<int>();
  if (input.contains("version")) m.version = input["version"].get<std::string>();
  m.vth0 = numeric(p, "vth0", 0, true);
  m.u0 = numeric(p, "u0", 0, true);
  m.tox = numeric(p, "tox", 0, true);
  m.k1 = numeric(p, "k1", 0);
  m.phi = numeric(p, "phi", 0.7);
  m.ua = numeric(p, "ua", 0);
  m.ub = numeric(p, "ub", 0);
  m.vsat = numeric(p, "vsat", 0);
  m.lambda = numeric(p, "lambda", 0);
  if (m.u0 <= 0 || m.tox <= 0 || m.phi <= 0 || m.vsat < 0 || m.lambda < 0)
    throw std::invalid_argument("U0/TOX/PHI must be positive; VSAT/LAMBDA must be nonnegative");
  return m;
}

struct Element {
  std::string name;
  char type = '?';
  int a = -1, b = -1, c = -1, d = -1;
  double value = 0;
  double w = 0, l = 0;
  Model model;
  bool nativeMos = false;
  bool useBsimDc = false;
  Json mosModel;
  double tempC = 27.0;
  std::size_t branch = 0;
};

struct Circuit {
  std::vector<Element> elements;
  std::map<std::string, int> nodeIds;
  std::vector<std::string> nodes;
  std::vector<std::size_t> sources;
  std::size_t dimension = 0;
};

double finiteNumber(const Json& object, const char *key, double min, double max, bool minStrict = false)
{
  if (!object.contains(key) || !object[key].is_number())
    throw std::invalid_argument(std::string("component requires numeric '") + key + "'");
  const double value = object[key].get<double>();
  if (!std::isfinite(value) || (minStrict ? value <= min : value < min) || value > max)
    throw std::invalid_argument(std::string("component '") + key + "' is out of range");
  return value;
}

Circuit parseCircuit(const Json& args)
{
  if (!args.is_object() || !args.contains("components") || !args["components"].is_array() ||
      args["components"].empty() || args["components"].size() > kMaxElements)
    throw std::invalid_argument("compact requires 1..128 components");
  Circuit circuit;
  circuit.nodeIds["0"] = -1;
  auto const pin = [&](const Json& item, const char *field) {
    if (!item.contains(field) || !item[field].is_string() || !safeToken(item[field].get<std::string>()))
      throw std::invalid_argument(std::string("component pin '") + field + "' must be a safe token");
    const std::string name = lower(item[field].get<std::string>());
    if (name == "0") return -1;
    if (auto const it = circuit.nodeIds.find(name); it != circuit.nodeIds.end()) return it->second;
    if (circuit.nodes.size() >= kMaxNodes)
      throw std::invalid_argument("compact circuit exceeds 64 nodes");
    const int id = static_cast<int>(circuit.nodes.size());
    circuit.nodes.push_back(name);
    circuit.nodeIds[name] = id;
    return id;
  };
  std::set<std::string> names;
  for (const auto& component : args["components"]) {
    if (!component.is_object() || !component.contains("name") || !component["name"].is_string() ||
        !component.contains("type") || !component["type"].is_string())
      throw std::invalid_argument("component requires name and type");
    const std::string name = lower(component["name"].get<std::string>());
    const std::string type = upper(component["type"].get<std::string>());
    if (!safeToken(name) || !names.insert(name).second)
      throw std::invalid_argument("component names must be unique safe tokens");
    const std::set<std::string> common{"name", "type"};
    std::set<std::string> allowed = common;
    if (type == "R" || type == "V") allowed.insert({"a", "b", "value"});
    else if (type == "M")
      allowed.insert({"d", "g", "s", "bulk", "w", "l", "model", "modelEngine", "tempC"});
    else throw std::invalid_argument("compact supports only R, V, and M components");
    for (auto it = component.begin(); it != component.end(); ++it)
      if (!allowed.contains(it.key()))
        throw std::invalid_argument("unsupported component field '" + it.key() + "'");
    Element e;
    e.name = name;
    if (type == "R") {
      e.type = 'R';
      e.a = pin(component, "a");
      e.b = pin(component, "b");
      e.value = finiteNumber(component, "value", 0, 1e15, true);
    } else if (type == "V") {
      e.type = 'V';
      e.a = pin(component, "a");
      e.b = pin(component, "b");
      e.value = finiteNumber(component, "value", -1e6, 1e6);
      e.branch = circuit.nodes.size() + circuit.sources.size();
      circuit.sources.push_back(circuit.elements.size());
    } else if (type == "M") {
      e.type = 'M';
      e.a = pin(component, "d");
      e.b = pin(component, "g");
      e.c = pin(component, "s");
      e.d = pin(component, "bulk");
      e.w = finiteNumber(component, "w", 1e-12, 0.1, true);
      e.l = finiteNumber(component, "l", 1e-12, 0.1, true);
      if (!component.contains("model"))
        throw std::invalid_argument("MOS component requires an inline model object");
      if (component.contains("modelEngine")) {
        if (!component["modelEngine"].is_string() ||
            (component["modelEngine"] != "mos" && component["modelEngine"] != "bsimdc"))
          throw std::invalid_argument("modelEngine must be mos or bsimdc");
        e.nativeMos = true;
        e.useBsimDc = component["modelEngine"] == "bsimdc";
        e.mosModel = component["model"];
        e.tempC = component.contains("tempC") ? finiteNumber(component, "tempC", -100, 300) : 27.0;
        // Validate the opt-in model before Newton iterations begin.
        if (e.useBsimDc) (void)scadagent::eda::evaluateBsimDc(e.mosModel, e.w, e.l, e.tempC, 0, 0, 0, 0);
        else (void)scadagent::eda::evaluateMos(e.mosModel, e.w, e.l, e.tempC, 0, 0, 0, 0);
      } else {
        if (component.contains("tempC"))
          throw std::invalid_argument("tempC requires modelEngine mos or bsimdc");
        e.model = parseModel(component["model"]);
      }
    } else throw std::invalid_argument("compact supports only R, V, and M components");
    circuit.elements.push_back(std::move(e));
  }
  circuit.dimension = circuit.nodes.size() + circuit.sources.size();
  for (std::size_t i = 0; i < circuit.sources.size(); ++i)
    circuit.elements[circuit.sources[i]].branch = circuit.nodes.size() + i;
  if (circuit.dimension == 0 || circuit.dimension > 128)
    throw std::invalid_argument("compact MNA dimension must be 1..128");
  return circuit;
}

double nodeValue(const Circuit& c, const std::vector<double>& x, int node)
{
  (void)c;
  return node < 0 ? 0.0 : x[static_cast<std::size_t>(node)];
}

std::array<double, 4> mosCurrents(const Element& e, const Circuit& c, const std::vector<double>& x)
{
  const double vd = nodeValue(c, x, e.a), vg = nodeValue(c, x, e.b);
  const double vs = nodeValue(c, x, e.c), vb = nodeValue(c, x, e.d);
  if (e.useBsimDc) {
    const auto current =
      scadagent::eda::evaluateBsimDcTerminals(e.mosModel, e.w, e.l, e.tempC, vd, vg, vs, vb);
    return {current.drain, current.gate, current.source, current.bulk};
  }
  if (e.nativeMos) {
    const double id = scadagent::eda::evaluateMos(e.mosModel, e.w, e.l, e.tempC, vd, vg, vs, vb).id;
    return {id, 0, -id, 0};
  }
  const auto s = static_cast<double>(e.model.polarity);
  const double vds = s * (vd - vs);
  // Exchange the intrinsic source and drain for reverse channel conduction.
  const double reference = vds < 0 ? vd : vs;
  const double vgs = s * (vg - reference), vbs = s * (vb - reference);
  const double phi = e.model.phi;
  const double root = std::sqrt(std::max(1e-12, phi - vbs));
  const double vth = s * e.model.vth0 + e.model.k1 * (root - std::sqrt(phi));
  const double nvt = 3.0 * kVt;  // 2*n*Vt in the BSIM3v3.3 Vgsteff expression (n fixed at 1.5).
  const double z = (vgs - vth) / nvt;
  const double overdrive =
    z > 40 ? vgs - vth : (z < -40 ? nvt * std::exp(z) : nvt * std::log1p(std::exp(z)));
  const double fieldTerm = (overdrive + 2.0 * vth) / e.model.tox;
  const double mobilityDenom = 1.0 + e.model.ua * fieldTerm + e.model.ub * fieldTerm * fieldTerm;
  if (!std::isfinite(mobilityDenom) || mobilityDenom <= 0)
    throw std::invalid_argument("BSIM mobility correction is nonphysical");
  const double mu = e.model.u0 * 1e-4 / mobilityDenom;
  const double cox = 3.9 * kEps0 / e.model.tox;
  const double forward = std::abs(vds);
  const double vbias = overdrive + 2.0 * kVt;
  double vdsat = overdrive;
  if (e.model.vsat > 0 && overdrive > 0) {
    const double esatL = (2.0 * e.model.vsat / mu) * e.l;
    vdsat = esatL * vbias / (esatL + vbias);
  }
  constexpr double kVdsSmooth = 0.01;
  const double diff = vdsat - forward - kVdsSmooth;
  const double effectiveVds = vdsat - 0.5 * (diff + std::sqrt(diff * diff + 4.0 * kVdsSmooth * vdsat));
  const double qch = cox * overdrive;
  const double esatL =
    e.model.vsat > 0 ? (2.0 * e.model.vsat / mu) * e.l : std::numeric_limits<double>::infinity();
  double current = (e.w * mu * qch * effectiveVds * (1.0 - effectiveVds / (2.0 * vbias))) /
                   (e.l * (1.0 + effectiveVds / esatL));
  current *= 1.0 + e.model.lambda * std::max(0.0, forward - effectiveVds);
  if (!std::isfinite(current)) throw std::invalid_argument("BSIM intrinsic current is non-finite");
  const double direction = vds < 0 ? -1.0 : 1.0;
  const double id = s * direction * current;
  return {id, 0, -id, 0};
}

struct Residual {
  std::vector<double> f;
  std::vector<std::vector<double>> j;
  double maxKcl = 0;
  double maxKvl = 0;
  double scaled = 0;
};

void addNode(Residual& r, const Circuit& c, int node, double value)
{
  (void)c;
  if (node >= 0) r.f[static_cast<std::size_t>(node)] += value;
}

void addJacobian(Residual& r, int row, int col, double value)
{
  if (row >= 0 && col >= 0) r.j[static_cast<std::size_t>(row)][static_cast<std::size_t>(col)] += value;
}

Residual assemble(const Circuit& c, const std::vector<double>& x, std::size_t sweepElement,
                  double sweepValue, bool withJacobian)
{
  Residual r;
  r.f.assign(c.dimension, 0.0);
  if (withJacobian) r.j.assign(c.dimension, std::vector<double>(c.dimension, 0.0));
  for (std::size_t ei = 0; ei < c.elements.size(); ++ei) {
    const Element& e = c.elements[ei];
    if (e.type == 'R') {
      const double g = 1.0 / e.value;
      const double current = g * (nodeValue(c, x, e.a) - nodeValue(c, x, e.b));
      addNode(r, c, e.a, current);
      addNode(r, c, e.b, -current);
      if (withJacobian) {
        addJacobian(r, e.a, e.a, g);
        addJacobian(r, e.a, e.b, -g);
        addJacobian(r, e.b, e.a, -g);
        addJacobian(r, e.b, e.b, g);
      }
    } else if (e.type == 'V') {
      addNode(r, c, e.a, x[e.branch]);
      addNode(r, c, e.b, -x[e.branch]);
      const double value = ei == sweepElement ? sweepValue : e.value;
      r.f[e.branch] = nodeValue(c, x, e.a) - nodeValue(c, x, e.b) - value;
      if (withJacobian) {
        addJacobian(r, e.a, static_cast<int>(e.branch), 1);
        addJacobian(r, e.b, static_cast<int>(e.branch), -1);
        addJacobian(r, static_cast<int>(e.branch), e.a, 1);
        addJacobian(r, static_cast<int>(e.branch), e.b, -1);
      }
    } else {
      const auto currents = mosCurrents(e, c, x);
      const std::array<int, 4> rows{e.a, e.b, e.c, e.d};
      for (std::size_t terminal = 0; terminal < rows.size(); ++terminal)
        addNode(r, c, rows[terminal], currents[terminal]);
      if (withJacobian) {
        const std::set<int> terminals{e.a, e.b, e.c, e.d};
        for (int const column : terminals) {
          if (column < 0) continue;
          const auto index = static_cast<std::size_t>(column);
          const double h = 1e-6 * std::max(1.0, std::abs(x[index]));
          auto plus = x, minus = x;
          plus[index] += h;
          minus[index] -= h;
          const auto plusCurrent = mosCurrents(e, c, plus);
          const auto minusCurrent = mosCurrents(e, c, minus);
          for (std::size_t terminal = 0; terminal < rows.size(); ++terminal) {
            const double derivative = (plusCurrent[terminal] - minusCurrent[terminal]) / (2.0 * h);
            addJacobian(r, rows[terminal], column, derivative);
          }
        }
      }
    }
  }
  for (std::size_t i = 0; i < c.nodes.size(); ++i) {
    const double residual = std::abs(r.f[i]);
    r.maxKcl = std::max(r.maxKcl, residual);
    r.scaled = std::max(r.scaled, residual / 1e-10);
  }
  for (std::size_t i = c.nodes.size(); i < c.dimension; ++i) {
    const double residual = std::abs(r.f[i]);
    r.maxKvl = std::max(r.maxKvl, residual);
    r.scaled = std::max(r.scaled, residual / 1e-10);
  }
  return r;
}

std::vector<double> linearSolve(std::vector<std::vector<double>> a, std::vector<double> b)
{
  const std::size_t n = b.size();
  for (std::size_t k = 0; k < n; ++k) {
    std::size_t pivot = k;
    for (std::size_t i = k + 1; i < n; ++i)
      if (std::abs(a[i][k]) > std::abs(a[pivot][k])) pivot = i;
    if (std::abs(a[pivot][k]) < 1e-20) throw std::invalid_argument("singular compact MNA matrix");
    std::swap(a[k], a[pivot]);
    std::swap(b[k], b[pivot]);
    const double d = a[k][k];
    for (std::size_t j = k; j < n; ++j) a[k][j] /= d;
    b[k] /= d;
    for (std::size_t i = 0; i < n; ++i) {
      if (i == k) continue;
      const double factor = a[i][k];
      if (factor == 0) continue;
      for (std::size_t j = k; j < n; ++j) a[i][j] -= factor * a[k][j];
      b[i] -= factor * b[k];
    }
  }
  return b;
}

struct SolveResult {
  std::vector<double> x;
  std::size_t iterations = 0;
  double kcl = 0, kvl = 0;
};

SolveResult newton(const Circuit& c, std::vector<double> x, std::size_t sweepElement, double sweepValue)
{
  for (std::size_t iteration = 0; iteration < kMaxIterations; ++iteration) {
    const Residual current = assemble(c, x, sweepElement, sweepValue, true);
    if (!std::isfinite(current.scaled))
      throw std::invalid_argument("compact Newton residual is non-finite");
    // Zero residual alone can also describe an underdetermined floating net.
    if (current.scaled <= 1.0) {
      (void)linearSolve(current.j, current.f);
      return {.x = std::move(x), .iterations = iteration, .kcl = current.maxKcl, .kvl = current.maxKvl};
    }
    std::vector<double> rhs = current.f;
    for (double& v : rhs) v = -v;
    const std::vector<double> delta = linearSolve(current.j, rhs);
    bool accepted = false;
    double damping = 1.0;
    for (int attempt = 0; attempt < 16; ++attempt) {
      auto candidate = x;
      for (std::size_t i = 0; i < x.size(); ++i) candidate[i] += damping * delta[i];
      const Residual trial = assemble(c, candidate, sweepElement, sweepValue, false);
      if (std::isfinite(trial.scaled) && trial.scaled < current.scaled) {
        x = std::move(candidate);
        accepted = true;
        break;
      }
      damping *= 0.5;
    }
    if (!accepted) throw std::invalid_argument("compact Newton line search failed to reduce residual");
  }
  throw std::invalid_argument("compact Newton solver did not converge in 50 iterations");
}

}  // namespace

Json compact(const Json& args)
{
  if (!args.is_object() || !args.contains("components") || !args.contains("sweep") ||
      !args["sweep"].is_object())
    throw std::invalid_argument("compact requires components and sweep");
  for (auto it = args.begin(); it != args.end(); ++it)
    if (it.key() != "components" && it.key() != "sweep")
      throw std::invalid_argument("unsupported compact argument '" + it.key() + "'");
  const Circuit circuit = parseCircuit(args);
  const Json& sweep = args["sweep"];
  for (auto it = sweep.begin(); it != sweep.end(); ++it)
    if (it.key() != "source" && it.key() != "start" && it.key() != "stop" && it.key() != "step")
      throw std::invalid_argument("unsupported sweep field '" + it.key() + "'");
  if (!sweep.contains("source") || !sweep["source"].is_string() ||
      !safeToken(sweep["source"].get<std::string>()))
    throw std::invalid_argument("sweep requires a safe voltage source name");
  const std::string source = lower(sweep["source"].get<std::string>());
  std::size_t sourceElement = circuit.elements.size();
  for (std::size_t i = 0; i < circuit.elements.size(); ++i)
    if (circuit.elements[i].type == 'V' && circuit.elements[i].name == source) sourceElement = i;
  if (sourceElement == circuit.elements.size())
    throw std::invalid_argument("sweep source does not name a voltage source");
  const double start = finiteNumber(sweep, "start", -100, 100);
  const double stop = finiteNumber(sweep, "stop", -100, 100);
  const double step = finiteNumber(sweep, "step", -100, 100, true);
  if (step == 0) throw std::invalid_argument("sweep step cannot be zero");
  const double interval = (stop - start) / step;
  const double rounded = std::round(interval);
  if (!std::isfinite(interval) || interval < -1e-10 || std::abs(interval - rounded) > 1e-8 ||
      rounded + 1 > kMaxSamples)
    throw std::invalid_argument(
      "sweep must reach stop with step direction and contain at most 501 points");
  const auto samplesCount = static_cast<std::size_t>(rounded + 1);
  if (samplesCount * (circuit.nodes.size() + circuit.elements.size()) > 200'000 ||
      circuit.dimension * circuit.dimension * circuit.dimension * samplesCount * kMaxIterations >
        50'000'000ull)
    throw std::invalid_argument("compact requested sweep exceeds bounded work or output size");
  std::vector<double> x(circuit.dimension, 0.0);
  Json samples = Json::array();
  std::size_t totalIterations = 0;
  double maxKcl = 0, maxKvl = 0;
  for (std::size_t si = 0; si < samplesCount; ++si) {
    const double value = start + static_cast<double>(si) * step;
    SolveResult const solved = newton(circuit, std::move(x), sourceElement, value);
    x = solved.x;
    totalIterations += solved.iterations;
    maxKcl = std::max(maxKcl, solved.kcl);
    maxKvl = std::max(maxKvl, solved.kvl);
    Json voltages = Json::object();
    voltages["0"] = 0.0;
    for (std::size_t ni = 0; ni < circuit.nodes.size(); ++ni) voltages[circuit.nodes[ni]] = x[ni];
    Json currents = Json::object(), terminalCurrents = Json::object();
    for (const Element& e : circuit.elements) {
      double current = 0;
      if (e.type == 'R') current = (nodeValue(circuit, x, e.a) - nodeValue(circuit, x, e.b)) / e.value;
      else if (e.type == 'V') current = x[e.branch];
      else {
        const auto terminals = mosCurrents(e, circuit, x);
        current = terminals[0];
        if (e.useBsimDc)
          terminalCurrents[e.name] = {
            {"d", terminals[0]}, {"g", terminals[1]}, {"s", terminals[2]}, {"bulk", terminals[3]}};
      }
      if (!std::isfinite(current))
        throw std::invalid_argument("compact produced non-finite component current");
      currents[e.name] = current;
    }
    samples.push_back(
      {{"sweep", value}, {"voltages", std::move(voltages)}, {"currents", std::move(currents)}});
    if (!terminalCurrents.empty()) samples.back()["terminalCurrents"] = std::move(terminalCurrents);
  }
  const double avgIterations = static_cast<double>(totalIterations) / static_cast<double>(samplesCount);
  Json models = Json::array();
  bool usedNativeMos = false;
  for (const auto& e : circuit.elements) {
    if (e.type != 'M') continue;
    if (e.nativeMos) {
      usedNativeMos = true;
      models.push_back({{"name", e.mosModel.value("name", std::string())},
                        {"type", e.mosModel.value("type", std::string())},
                        {"level", e.mosModel.value("level", 0)},
                        {"version", e.mosModel.value("version", std::string())},
                        {"modelEngine", e.useBsimDc ? "bsimdc" : "mos"},
                        {"tempC", e.tempC},
                        {"parameters", e.mosModel.value("parameters", Json::object())}});
    } else {
      models.push_back(
        {{"name", e.model.name},
         {"type", e.model.polarity > 0 ? "nmos" : "pmos"},
         {"level", e.model.level},
         {"version", e.model.version},
         {"parameters",
          {{"vth0", e.model.vth0},
           {"u0", e.model.u0},
           {"tox", e.model.tox},
           {"k1", e.model.k1},
           {"phi", e.model.phi},
           {"ua", e.model.ua},
           {"ub", e.model.ub},
           {"vsat", e.model.vsat},
           {"lambda", e.model.lambda}}},
         {"equation",
          "BSIM3v3.3 subset: effective threshold, softplus Vgsteff approximation, U0/UA/UB effective "
          "mobility, intrinsic Ids0 unified current and Vdsat/Vdseff; optional lambda output slope"}});
    }
  }
  return Json{
    {"analysis", "dc"},
    {"backend", "native-bsim-subset"},
    {"sweepUnit", "V"},
    {"modelScope",
     usedNativeMos
       ? "MOS-engine devices use the reduced intrinsic BSIM3/BSIM4 subset documented by each selected "
         "engine; "
         "legacy devices use the compact BSIM3 subset. No foundry accuracy claim."
       : "Reduced intrinsic BSIM3 DC model for both level tags. No BSIM4 or foundry accuracy claim."},
    {"sweep", sweep},
    {"samples", std::move(samples)},
    {"models", std::move(models)},
    {"iterations", {{"total", totalIterations}, {"average", avgIterations}}},
    {"residuals", {{"maxKcl", maxKcl}, {"maxKvl", maxKvl}}},
    {"assumptions",
     Json::array({"Intrinsic channel only: no junction diodes, charge/capacitance, noise, temperature "
                  "scaling, RDSW, DIBL, narrow-width correction, or process corner variation.",
                  "U0 is interpreted in cm^2/V/s; TOX in metres; VSAT in m/s; W and L in metres.",
                  "Intrinsic current uses the reduced BSIM3v3.3 equations 3.3.4 and 3.4.3 with Abulk=1, "
                  "Rds=0 and a fixed 10 mV Vdseff smoothing; Vgsteff uses a softplus approximation, and "
                  "lambda is a simplified output-slope factor.",
                  "Reference: UC Berkeley BSIM3v3.3 MOSFET Model User Manual (2005), "
                  "https://ngspice.sourceforge.io/external-documents/models/bsim330_manual.pdf"})}};
}

}  // namespace scadagent::eda
