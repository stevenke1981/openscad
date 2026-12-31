#include "mos.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include "agent.h"

namespace scadagent::eda {
namespace {
constexpr double E0 = 8.8541878128e-12;
constexpr double Esi = 11.7 * E0;
constexpr double Q = 1.602176634e-19;
constexpr double KQ = 8.617333262145e-5;
constexpr std::size_t MaxSamples = 2001;

std::string lower(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

bool safeName(const std::string& value)
{
  if (value.empty() || value.size() > 64) return false;
  for (unsigned char const c : value)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
      return false;
  return true;
}

double get(const Json& j, const char *key, double fallback, bool required = false)
{
  if (!j.contains(key)) {
    if (required) throw std::invalid_argument(std::string("MOS model requires '") + key + "'");
    return fallback;
  }
  if (!j[key].is_number())
    throw std::invalid_argument(std::string("MOS model '") + key + "' must be numeric");
  const double value = j[key].get<double>();
  if (!std::isfinite(value))
    throw std::invalid_argument(std::string("MOS model '") + key + "' must be finite");
  return value;
}

double inputNumber(const Json& j, const char *key, double lo, double hi, bool strictLo = false)
{
  if (!j.contains(key) || !j[key].is_number())
    throw std::invalid_argument(std::string("requires numeric '") + key + "'");
  const double v = j[key].get<double>();
  if (!std::isfinite(v) || (strictLo ? v <= lo : v < lo) || v > hi)
    throw std::invalid_argument(std::string("field '") + key + "' is outside its supported range");
  return v;
}

const std::set<std::string>& supported()
{
  static const std::set<std::string> names{
    "level", "version", "vth0", "u0",      "tox",  "toxe",    "k1",      "k2",     "phi",
    "ua",    "ub",      "uc",   "vsat",    "at",   "ute",     "tnom",    "eta0",   "rdsw",
    "lint",  "wint",    "dlc",  "dwc",     "pclm", "pdiblc1", "pdiblc2", "cgso",   "cgdo",
    "cgbo",  "cbd",     "cbs",  "nfactor", "voff", "kt1",     "kt2",     "lambda", "nch"};
  return names;
}

struct Model {
  std::string name, type;
  int level = 49, polarity = 1;
  double tox = 0, tnom = 27;
  std::map<std::string, double> p;
};

Model parse(const Json& input)
{
  if (!input.is_object() || !input.contains("name") || !input["name"].is_string() ||
      !safeName(input["name"].get<std::string>()) || !input.contains("type") ||
      !input["type"].is_string() || !input.contains("level") || !input["level"].is_number_integer() ||
      !input.contains("parameters") || !input["parameters"].is_object())
    throw std::invalid_argument("MOS model requires name, type, integer level and parameters");
  const std::set<std::string> fields{"name",    "type",       "level",
                                     "version", "parameters", "nativeCompatible"};
  for (auto it = input.begin(); it != input.end(); ++it)
    if (!fields.contains(it.key()))
      throw std::invalid_argument("unsupported MOS model field '" + it.key() + "'");
  if (input.contains("nativeCompatible") && !input["nativeCompatible"].is_boolean())
    throw std::invalid_argument("nativeCompatible must be Boolean");
  if (input.contains("nativeCompatible") && !input["nativeCompatible"].get<bool>())
    throw std::invalid_argument("PDK marks this model incompatible with the native MOS subset");
  if (input.contains("unsupportedNativeParameters")) {
    if (!input["unsupportedNativeParameters"].is_array())
      throw std::invalid_argument("unsupported parameter list must be an array");
    for (const auto& name : input["unsupportedNativeParameters"])
      if (!name.is_string() || !supported().contains(lower(name.get<std::string>())))
        throw std::invalid_argument("MOS model includes unsupported native parameters");
  }
  Model m;
  m.name = input["name"].get<std::string>();
  m.type = lower(input["type"].get<std::string>());
  if (m.type != "nmos" && m.type != "pmos") throw std::invalid_argument("MOS type must be nmos or pmos");
  m.polarity = m.type == "nmos" ? 1 : -1;
  m.level = input["level"].get<int>();
  if (m.level != 49 && m.level != 54)
    throw std::invalid_argument("MOS supports LEVEL=49 or LEVEL=54 only");
  if (input.contains("version") && !input["version"].is_string())
    throw std::invalid_argument("model VERSION must be text");
  const auto& params = input["parameters"];
  for (auto it = params.begin(); it != params.end(); ++it) {
    const std::string key = lower(it.key());
    if (!supported().contains(key))
      throw std::invalid_argument("unsupported MOS parameter '" + it.key() + "'");
    if (key == "level") {
      if (!it.value().is_number_integer() || it.value().get<int>() != m.level)
        throw std::invalid_argument("MOS model LEVEL metadata disagrees");
      continue;
    }
    if (key == "version") {
      if (!it.value().is_string())
        throw std::invalid_argument("MOS model VERSION parameter must be text");
      if (input.contains("version") && input["version"] != it.value())
        throw std::invalid_argument("MOS model VERSION metadata disagrees");
      continue;
    }
    if (!it.value().is_number() || !std::isfinite(it.value().get<double>()))
      throw std::invalid_argument("MOS parameter '" + key + "' must be finite numeric");
    if (!m.p.emplace(key, it.value().get<double>()).second)
      throw std::invalid_argument("duplicate MOS parameter '" + key + "'");
  }
  const char *oxide = m.level == 49 ? "tox" : "toxe";
  if (!m.p.contains(oxide))
    throw std::invalid_argument(std::string("BSIM LEVEL=") + std::to_string(m.level) + " requires " +
                                oxide);
  if (!m.p.contains("vth0")) throw std::invalid_argument("MOS model requires VTH0");
  m.tox = m.p.at(oxide);
  m.tnom = m.p.contains("tnom") ? m.p.at("tnom") : 27.0;
  if (m.tox <= 0 || get(Json(m.p), "u0", 0, true) <= 0 || m.tnom < -100 || m.tnom > 300)
    throw std::invalid_argument("MOS TOX/TOXE, U0 or TNOM is outside physical range");
  for (const char *key :
       {"vsat", "rdsw", "cgso", "cgdo", "cgbo", "cbd", "cbs", "pclm", "pdiblc1", "pdiblc2"})
    if (m.p.contains(key) && m.p.at(key) < 0)
      throw std::invalid_argument(std::string("MOS parameter '") + key + "' cannot be negative");
  return m;
}

double p(const Model& m, const char *key, double def = 0)
{
  const auto it = m.p.find(key);
  return it == m.p.end() ? def : it->second;
}

struct Core {
  double id, vdseff, vgst, vth, cox, mu, w, l;
};

Core core(const Model& m, double w, double l, double tc, double vd, double vg, double vs, double vb)
{
  if (!std::isfinite(w) || !std::isfinite(l) || w <= 0 || l <= 0 || w > 0.1 || l > 0.1 ||
      !std::isfinite(tc) || tc < -100 || tc > 300 || !std::isfinite(vd) || !std::isfinite(vg) ||
      !std::isfinite(vs) || !std::isfinite(vb))
    throw std::invalid_argument("MOS geometry, temperature or bias is outside supported range");
  const double weff = w - 2 * (p(m, "wint") + p(m, "dwc"));
  const double leff = l - 2 * (p(m, "lint") + p(m, "dlc"));
  if (weff <= 0 || leff <= 0) throw std::invalid_argument("MOS effective geometry must remain positive");
  const auto pol = static_cast<double>(m.polarity);
  const double tk = tc + 273.15, tnomK = m.tnom + 273.15;
  const double vt = KQ * tk;
  const double terminalVds = pol * (vd - vs);
  // Intrinsic channel equations use the lower-potential terminal in carrier
  // coordinates as source, even when the external D/S names are reversed.
  const double internalSource = terminalVds < 0 ? vd : vs;
  const double vgs = pol * (vg - internalSource);
  const double vbs = pol * (vb - internalSource);
  const double phi = p(m, "phi", 0.7);
  if (phi <= 0) throw std::invalid_argument("PHI must be positive");
  const double body = std::sqrt(std::max(1e-12, phi - vbs)) - std::sqrt(phi);
  const double tempRatio = tk / tnomK;
  const double vth0 = pol * p(m, "vth0");
  const double vth = vth0 + p(m, "k1") * body + p(m, "k2") * vbs + p(m, "kt1") * (tempRatio - 1) +
                     p(m, "kt2") * (tempRatio - 1) * (tempRatio - 1) -
                     p(m, "eta0") * std::abs(terminalVds);
  const double cox = 3.9 * E0 / m.tox;
  const double nf = p(m, "nfactor", 1.5);
  if (nf <= 0) throw std::invalid_argument("NFACTOR must be positive");
  const double smooth = 2.0 * nf * vt;
  const double over = vgs - vth - p(m, "voff");
  const double z = over / smooth;
  const double soft = z > 40 ? over : z < -40 ? smooth * std::exp(z) : smooth * std::log1p(std::exp(z));
  double subthresholdDenom = 1.0;
  if (m.p.contains("nch")) {
    const double nch = p(m, "nch") * 1e6;
    if (nch <= 0) throw std::invalid_argument("NCH must be positive");
    const double factor = 2 * nf * cox * std::sqrt(2 * phi / (Q * Esi * nch));
    const double expArg = std::clamp(-(over - 2 * p(m, "voff")) / smooth, -700.0, 700.0);
    subthresholdDenom += factor * std::exp(expArg);
  }
  // DIBL output conductance scales channel current below. Adding a second
  // gate-independent overdrive here would force a conducting channel in cutoff.
  const double vgst = soft / subthresholdDenom;
  const double field = (vgst + 2 * std::max(0.0, vth)) / m.tox;
  const double mobDenom = 1 + (p(m, "ua") + p(m, "uc") * vbs) * field + p(m, "ub") * field * field;
  if (mobDenom <= 0 || !std::isfinite(mobDenom))
    throw std::invalid_argument("MOS mobility correction is nonphysical");
  const double mu = p(m, "u0") * 1e-4 * std::pow(tempRatio, p(m, "ute", -1.5)) / mobDenom;
  if (mu <= 0 || !std::isfinite(mu))
    throw std::invalid_argument("MOS effective mobility is nonphysical");
  const double vsat = p(m, "vsat") > 0 ? p(m, "vsat") * std::pow(tempRatio, p(m, "at")) : 0;
  const double esatL = vsat > 0 ? 2 * vsat * leff / mu : 1e30;
  const double vbulk = vgst + 2 * vt;
  const double abulk = m.level == 54 ? std::max(0.5, 1 + p(m, "k2") * vbs) : 1.0;
  const double vdsat = vbulk > 0 ? esatL * vbulk / (abulk * esatL + vbulk) : 0;
  const double vdsabs = std::abs(terminalVds);
  constexpr double delta = 0.01;
  const double diff = vdsat - vdsabs - delta;
  const double vdseff = vdsat - 0.5 * (diff + std::sqrt(diff * diff + 4 * delta * vdsat));
  const double vbias = std::max(1e-12, vbulk / abulk);
  const double qchs = cox * vgst;
  double ids = weff * mu * qchs * vdseff * (1 - vdseff / (2 * vbias)) / (leff * (1 + vdseff / esatL));
  const double rds = p(m, "rdsw") / std::max(weff * 1e6, 1e-12);
  if (rds > 0 && vdseff > 1e-15) ids /= 1 + rds * ids / vdseff;
  const double excess = std::max(0.0, vdsabs - vdseff);
  if (m.level == 49) ids *= 1 + p(m, "lambda") * excess;
  else {
    const double dibl = p(m, "pdiblc1") + p(m, "pdiblc2") * std::max(0.0, vbs);
    ids *= (1 + p(m, "pclm") * excess) * (1 + dibl * excess);
  }
  return {.id = pol * (terminalVds < 0 ? -1 : 1) * ids,
          .vdseff = vdseff,
          .vgst = vgst,
          .vth = vth,
          .cox = cox,
          .mu = mu,
          .w = weff,
          .l = leff};
}

}  // namespace

MosEvaluation evaluateMos(const Json& input, double w, double l, double tempC, double vd, double vg,
                          double vs, double vb)
{
  const Model m = parse(input);
  const Core c = core(m, w, l, tempC, vd, vg, vs, vb);
  const auto derivative = [&](int axis) {
    const double value = axis == 0 ? vd : axis == 1 ? vg : vb;
    const double h = 1e-6 * std::max(1.0, std::abs(value));
    double dp = vd, dm = vd, gp = vg, gm = vg, bp = vb, bm = vb;
    if (axis == 0) {
      dp += h;
      dm -= h;
    } else if (axis == 1) {
      gp += h;
      gm -= h;
    } else {
      bp += h;
      bm -= h;
    }
    return (core(m, w, l, tempC, dp, gp, vs, bp).id - core(m, w, l, tempC, dm, gm, vs, bm).id) / (2 * h);
  };
  MosEvaluation result;
  result.id = c.id;
  result.gds = derivative(0);
  result.gm = derivative(1);
  result.gmb = derivative(2);
  const auto sign = static_cast<double>(m.polarity);
  const double qchannel = c.cox * c.w * c.l * c.vgst;
  const double vbulk = std::max(1e-12, c.vgst + 2 * KQ * (tempC + 273.15));
  const double internalDrainFraction = std::clamp(0.5 - c.vdseff / (6 * vbulk), 1.0 / 3.0, 0.5);
  const double fractionD =
    m.polarity * (vd - vs) < 0 ? 1.0 - internalDrainFraction : internalDrainFraction;
  result.qg = sign * qchannel;
  result.qd = -sign * qchannel * fractionD;
  result.qs = -sign * qchannel * (1 - fractionD);
  const double cgso = p(m, "cgso"), cgdo = p(m, "cgdo"), cgbo = p(m, "cgbo");
  const double qgs = cgso * c.w * (vg - vs);
  const double qgd = cgdo * c.w * (vg - vd);
  const double qgb = cgbo * c.l * (vg - vb);
  result.qg += qgs + qgd + qgb;
  result.qs -= qgs;
  result.qd -= qgd;
  result.qb -= qgb;
  const double qdb = p(m, "cbd") * (vd - vb);
  const double qsb = p(m, "cbs") * (vs - vb);
  result.qd += qdb;
  result.qb -= qdb;
  result.qs += qsb;
  result.qb -= qsb;
  if (!std::isfinite(result.id) || !std::isfinite(result.gm) || !std::isfinite(result.gds) ||
      !std::isfinite(result.gmb) || !std::isfinite(result.qd + result.qg + result.qs + result.qb))
    throw std::invalid_argument("MOS evaluator produced a non-finite result");
  return result;
}

Json mos(const Json& args)
{
  if (!args.is_object() || !args.contains("model") || !args.contains("w") || !args.contains("l") ||
      !args.contains("sweep") || !args["sweep"].is_object() || !args.contains("bias") ||
      !args["bias"].is_object())
    throw std::invalid_argument("mos requires model, w, l, sweep and bias");
  const std::set<std::string> allowed{"model", "w", "l", "tempC", "sweep", "bias"};
  for (auto it = args.begin(); it != args.end(); ++it)
    if (!allowed.contains(it.key()))
      throw std::invalid_argument("unsupported mos argument '" + it.key() + "'");
  const Model model = parse(args["model"]);
  const double w = inputNumber(args, "w", 1e-12, 0.1, true);
  const double l = inputNumber(args, "l", 1e-12, 0.1, true);
  const double tempC = args.contains("tempC") ? inputNumber(args, "tempC", -100, 300) : 27;
  const Json& sweep = args["sweep"];
  for (auto it = sweep.begin(); it != sweep.end(); ++it)
    if (it.key() != "type" && it.key() != "start" && it.key() != "stop" && it.key() != "step")
      throw std::invalid_argument("unsupported MOS sweep field '" + it.key() + "'");
  if (!sweep.contains("type") || !sweep["type"].is_string())
    throw std::invalid_argument("sweep type must be vgs or vds");
  const std::string type = lower(sweep["type"].get<std::string>());
  if (type != "vgs" && type != "vds") throw std::invalid_argument("sweep type must be vgs or vds");
  const double start = inputNumber(sweep, "start", -100, 100);
  const double stop = inputNumber(sweep, "stop", -100, 100);
  const double step = inputNumber(sweep, "step", -100, 100, true);
  if (step == 0) throw std::invalid_argument("MOS sweep step cannot be zero");
  const double intervals = (stop - start) / step;
  const double rounded = std::round(intervals);
  if (!std::isfinite(intervals) || intervals < -1e-10 || std::abs(intervals - rounded) > 1e-8 ||
      rounded + 1 > MaxSamples)
    throw std::invalid_argument("MOS sweep must reach stop and contain at most 2001 samples");
  const Json& bias = args["bias"];
  for (auto it = bias.begin(); it != bias.end(); ++it)
    if (it.key() != "vgs" && it.key() != "vds" && it.key() != "vbs")
      throw std::invalid_argument("unsupported MOS bias field '" + it.key() + "'");
  const double vgsBias = type == "vds" ? inputNumber(bias, "vgs", -100, 100) : 0;
  const double vdsBias = type == "vgs" ? inputNumber(bias, "vds", -100, 100) : 0;
  const double vbs = bias.contains("vbs") ? inputNumber(bias, "vbs", -100, 100) : 0;
  Json samples = Json::array();
  for (std::size_t i = 0; i < static_cast<std::size_t>(rounded + 1); ++i) {
    const double x = start + static_cast<double>(i) * step;
    const double vg = type == "vgs" ? x : vgsBias;
    const double vd = type == "vds" ? x : vdsBias;
    const MosEvaluation e = evaluateMos(args["model"], w, l, tempC, vd, vg, 0, vbs);
    samples.push_back({{"sweep", x},
                       {"voltages", {{"d", vd}, {"g", vg}, {"s", 0.0}, {"b", vbs}}},
                       {"currents", {{"d", e.id}, {"g", 0.0}, {"s", -e.id}, {"b", 0.0}}},
                       {"id", e.id},
                       {"gm", e.gm},
                       {"gds", e.gds},
                       {"gmb", e.gmb},
                       {"charges", {{"d", e.qd}, {"g", e.qg}, {"s", e.qs}, {"b", e.qb}}}});
  }
  return Json{
    {"analysis", "dc"},
    {"sweepUnit", "V"},
    {"backend", "native-bsim34-subset"},
    {"model", args["model"]},
    {"w", w},
    {"l", l},
    {"tempC", tempC},
    {"sweep", {{"type", type}, {"start", start}, {"stop", stop}, {"step", step}, {"unit", "V"}}},
    {"samples", std::move(samples)},
    {"acceptedKeys", supported()},
    {"assumptions",
     Json::array({"Intrinsic BSIM3/4 DC subset. No noise, NQS, leakage or self-heating.",
                  "LEVEL 49 requires TOX. LEVEL 54 requires TOXE.",
                  "W and L in m, U0 in cm^2/V/s, RDSW in ohm-micrometres.",
                  "Approximate channel charge split, overlap CGSO/CGDO/CGBO and linear CBD/CBS.",
                  "Full transient charge equations are unavailable.",
                  "UC Berkeley BSIM3v3.3 MOSFET Model User Manual (2005).",
                  "https://ngspice.sourceforge.io/external-documents/models/bsim330_manual.pdf"})}};
}

}  // namespace scadagent::eda
