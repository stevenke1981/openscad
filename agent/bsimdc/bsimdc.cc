#include "bsimdc.h"

#include "../bsimphysics/bsimphysics.h"
#include "../mos/mos.h"
#include "agent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace scadagent::eda {
namespace {
constexpr std::size_t MaxSamples = 1001;

std::string lower(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

double number(const Json& object, const char *key, double fallback, bool required = false)
{
  if (!object.contains(key)) {
    if (required) throw std::invalid_argument(std::string("requires '") + key + "'");
    return fallback;
  }
  if (!object[key].is_number() || !std::isfinite(object[key].get<double>()))
    throw std::invalid_argument(std::string("'") + key + "' must be a finite number");
  return object[key].get<double>();
}

const std::set<std::string>& keys()
{
  static const std::set<std::string> value{
    "level",  "version", "vth0",  "u0",      "tox",     "toxe",    "k1",      "k2",     "phi",
    "ua",     "ub",      "uc",    "vsat",    "at",      "ute",     "tnom",    "eta0",   "rdsw",
    "lint",   "wint",    "dlc",   "dwc",     "pclm",    "pdiblc1", "pdiblc2", "cgso",   "cgdo",
    "cgbo",   "cbd",     "cbs",   "nfactor", "voff",    "kt1",     "kt2",     "lambda", "nch",
    "js",     "jsw",     "jswg",  "jss",     "jssw",    "jsswg",   "jsd",     "jsws",   "jswd",
    "jswgs",  "jswgd",   "cj",    "cjd",     "cjs",     "cjsw",    "cjswg",   "mj",     "mjd",
    "mjs",    "mjsw",    "mjswg", "pb",      "pbsw",    "pbswg",   "fc",      "xti",    "tt",
    "dvt0",   "dvt1",    "dvt2",  "dvt0w",   "dvt1w",   "dvt2w",   "k3",      "k3b",    "xj",
    "igbmod", "gidlmod", "egidl", "aigbacc", "aigbinv", "bigbacc", "bigbinv", "agidl",  "bgidl",
    "cgidl",  "agisl",   "bgisl", "cgisl",   "egisl",   "n"};
  return value;
}

struct Model {
  Json original;
  Json channel;
  std::map<std::string, double> p;
  int polarity = 1;
  int level = 49;
  double tnom = 27;
  double width = 0, length = 0, areaD = 0, areaS = 0, perimD = 0, perimS = 0;
};

double get(const Model& m, const char *key, double fallback = 0)
{
  const auto found = m.p.find(key);
  return found == m.p.end() ? fallback : found->second;
}

Model parse(const Json& args)
{
  if (!args.is_object() || !args.contains("model") || !args["model"].is_object())
    throw std::invalid_argument("bsimdc requires a normalized model object");
  const Json& input = args["model"];
  const std::set<std::string> modelFields{"name",    "type",       "level",
                                          "version", "parameters", "nativeCompatible"};
  for (auto it = input.begin(); it != input.end(); ++it)
    if (!modelFields.contains(it.key()))
      throw std::invalid_argument("unsupported BSIM model field '" + it.key() + "'");
  if (input.contains("nativeCompatible") &&
      (!input["nativeCompatible"].is_boolean() || !input["nativeCompatible"].get<bool>()))
    throw std::invalid_argument("model is not marked compatible with the native BSIM subset");
  if (!input.contains("name") || !input["name"].is_string() || !input.contains("type") ||
      !input["type"].is_string() || !input.contains("level") || !input["level"].is_number_integer() ||
      !input.contains("parameters") || !input["parameters"].is_object())
    throw std::invalid_argument("model requires name, type, level and numeric parameters");
  if (input.contains("version") && !input["version"].is_string())
    throw std::invalid_argument("model VERSION must be text");
  Model m;
  m.original = input;
  m.level = input["level"].get<int>();
  if (m.level != 49 && m.level != 54)
    throw std::invalid_argument("bsimdc supports LEVEL=49 or LEVEL=54");
  const std::string type = lower(input["type"].get<std::string>());
  if (type != "nmos" && type != "pmos") throw std::invalid_argument("model type must be nmos or pmos");
  m.polarity = type == "nmos" ? 1 : -1;
  const auto& parameters = input["parameters"];
  for (auto it = parameters.begin(); it != parameters.end(); ++it) {
    const std::string key = lower(it.key());
    if (!keys().contains(key))
      throw std::invalid_argument("unsupported bsimdc parameter '" + it.key() + "'");
    if (key == "level") {
      if (!it.value().is_number_integer() || it.value().get<int>() != m.level)
        throw std::invalid_argument("model LEVEL metadata disagrees");
      continue;
    }
    if (key == "version") {
      if (!it.value().is_string()) throw std::invalid_argument("VERSION must be text");
      continue;
    }
    if (!it.value().is_number() || !std::isfinite(it.value().get<double>()))
      throw std::invalid_argument("BSIM parameter must be finite numeric");
    if (!m.p.emplace(key, it.value().get<double>()).second)
      throw std::invalid_argument("duplicate case-insensitive BSIM parameter '" + key + "'");
  }
  const char *oxide = m.level == 49 ? "tox" : "toxe";
  if (!m.p.contains(oxide) || !m.p.contains("vth0") || !m.p.contains("u0") || m.p.at(oxide) <= 0 ||
      m.p.at("u0") <= 0)
    throw std::invalid_argument(std::string("model requires positive ") + oxide + " and U0, plus VTH0");
  m.tnom = get(m, "tnom", 27);
  if (m.tnom < -100 || m.tnom > 300) throw std::invalid_argument("TNOM outside supported range");
  for (const char *key :
       {"js",      "jsw",   "jswg",  "jss",   "jssw",  "jsswg", "jsd",   "jsws",    "jswd",    "jswgs",
        "jswgd",   "cj",    "cjd",   "cjs",   "cjsw",  "cjswg", "tt",    "aigbacc", "aigbinv", "bigbacc",
        "bigbinv", "agidl", "bgidl", "cgidl", "agisl", "bgisl", "cgisl", "egidl",   "egisl"})
    if (get(m, key) < 0)
      throw std::invalid_argument(std::string("parameter '") + key + "' cannot be negative");
  for (const char *key : {"mj", "mjd", "mjs", "mjsw", "mjswg"})
    if (m.p.contains(key) && (get(m, key) < 0 || get(m, key) > 1))
      throw std::invalid_argument(std::string("grading coefficient '") + key + "' must be in [0,1]");
  if (m.p.contains("fc") && (get(m, "fc") <= 0 || get(m, "fc") >= 1))
    throw std::invalid_argument("FC must be between zero and one");
  if (m.p.contains("igbmod") && get(m, "igbmod") != 0 && get(m, "igbmod") != 1)
    throw std::invalid_argument("only IGBMOD=0 or 1 is supported");
  if (m.p.contains("gidlmod") && get(m, "gidlmod") != 0 && get(m, "gidlmod") != 1)
    throw std::invalid_argument("only GIDLMOD=0 or 1 is supported");
  if (get(m, "xj") < 0) throw std::invalid_argument("XJ cannot be negative");

  const std::set<std::string> channelKeys{
    "level", "version", "vth0", "u0",      "tox",  "toxe",    "k1",      "k2",     "phi",
    "ua",    "ub",      "uc",   "vsat",    "at",   "ute",     "tnom",    "eta0",   "rdsw",
    "lint",  "wint",    "dlc",  "dwc",     "pclm", "pdiblc1", "pdiblc2", "cgso",   "cgdo",
    "cgbo",  "cbd",     "cbs",  "nfactor", "voff", "kt1",     "kt2",     "lambda", "nch"};
  Json channelParams = Json::object();
  for (const auto& [key, value] : m.p)
    if (channelKeys.contains(key)) channelParams[key] = value;
  m.channel = {
    {"name", input["name"]}, {"type", type}, {"level", m.level}, {"parameters", channelParams}};

  m.width = number(args, "w", 0, true);
  m.length = number(args, "l", 0, true);
  if (m.width <= 0 || m.width > 0.1 || m.length <= 0 || m.length > 0.1)
    throw std::invalid_argument("W/L must be positive metres no larger than 0.1");
  const Json empty = Json::object();
  const Json& junction = args.contains("junction") ? args["junction"] : empty;
  if (!junction.is_object()) throw std::invalid_argument("junction must be an object");
  const std::set<std::string> junctionFields{"ad", "as", "pd", "ps"};
  for (auto it = junction.begin(); it != junction.end(); ++it)
    if (!junctionFields.contains(it.key()))
      throw std::invalid_argument("unsupported junction geometry field");
  m.areaD = number(junction, "ad", m.width * m.length);
  m.areaS = number(junction, "as", m.width * m.length);
  m.perimD = number(junction, "pd", 2 * m.width + 2 * m.length);
  m.perimS = number(junction, "ps", 2 * m.width + 2 * m.length);
  for (double const v : {m.areaD, m.areaS, m.perimD, m.perimS})
    if (v < 0 || v > 1) throw std::invalid_argument("junction geometry outside supported range");
  return m;
}

struct Value {
  std::array<double, 4> current{};  // D, G, S, B, positive into device.
  std::array<double, 4> charge{};   // D, G, S, B, charge-conserving.
  double drainJunction = 0, sourceJunction = 0, gateLeakage = 0, gidl = 0, gisl = 0;
};

Value evaluate(const Model& m, double tempC, const std::array<double, 4>& v)
{
  Json channelModel = m.channel;
  const double tox = m.level == 49 ? get(m, "tox") : get(m, "toxe");
  const double thresholdCorrection =
    bsimThresholdCorrection(m.original, m.width, m.length, v[0], v[2], v[3]);
  channelModel["parameters"]["vth0"] = m.p.at("vth0") + thresholdCorrection;
  const auto channel = evaluateMos(channelModel, m.width, m.length, tempC, v[0], v[1], v[2], v[3]);
  Value out;
  out.current[0] = channel.id;
  out.current[2] = -channel.id;
  out.charge = {channel.qd, channel.qg, channel.qs, channel.qb};
  const double gateD = m.width, gateS = m.width;
  // NMOS: bulk is the junction anode; PMOS: diffusion is the anode.
  const double vjD = m.polarity > 0 ? v[3] - v[0] : v[0] - v[3];
  const double vjS = m.polarity > 0 ? v[3] - v[2] : v[2] - v[3];
  const auto diodeD =
    bsimJunction(m.original, tempC, m.polarity < 0, false, m.areaD, m.perimD, gateD, vjD);
  const auto diodeS =
    bsimJunction(m.original, tempC, m.polarity < 0, true, m.areaS, m.perimS, gateS, vjS);
  out.drainJunction = diodeD.currentIntoDiffusion;
  out.sourceJunction = diodeS.currentIntoDiffusion;
  out.current[0] += out.drainJunction;
  out.current[2] += out.sourceJunction;
  out.current[3] -= out.drainJunction + out.sourceJunction;

  if (get(m, "igbmod") != 0) {
    out.gateLeakage =
      bsimGateBodyLeakage(m.original, m.width, m.length, tox, v[1], v[3], m.polarity < 0);
    out.current[1] += out.gateLeakage;
    out.current[3] -= out.gateLeakage;
  }

  const auto fieldLeakage = bsimGidl(m.original, m.width, tox, m.polarity < 0, v[0], v[1], v[2], v[3]);
  out.gidl = fieldLeakage.drain;
  out.gisl = fieldLeakage.source;
  out.current[0] += out.gidl;
  out.current[2] += out.gisl;
  out.current[3] -= out.gidl + out.gisl;

  // Depletion charge uses the integrated nonlinear C(V) law and remains finite
  // above FC by linearly continuing the capacitance at the forward-bias limit.
  out.charge[0] += diodeD.chargeOnDiffusion;
  out.charge[2] += diodeS.chargeOnDiffusion;
  out.charge[3] -= diodeD.chargeOnDiffusion + diodeS.chargeOnDiffusion;
  const double sum = out.charge[0] + out.charge[1] + out.charge[2] + out.charge[3];
  if (!std::isfinite(sum)) throw std::invalid_argument("BSIMDC produced non-finite terminal charge");
  for (double const x : out.charge)
    if (!std::isfinite(x)) throw std::invalid_argument("BSIMDC produced non-finite terminal charge");
  for (double const x : out.current)
    if (!std::isfinite(x)) throw std::invalid_argument("BSIMDC produced non-finite terminal current");
  return out;
}

double biasNumber(const Json& object, const char *key, double fallback, bool required)
{
  const double value = number(object, key, fallback, required);
  if (value < -100 || value > 100)
    throw std::invalid_argument(std::string("bias '") + key + "' is out of range");
  return value;
}

}  // namespace

BsimDcTerminalEvaluation evaluateBsimDcTerminals(const Json& model, double w, double l, double tempC,
                                                 double vd, double vg, double vs, double vb)
{
  const Json args{{"model", model}, {"w", w}, {"l", l}};
  const Model parsed = parse(args);
  if (!std::isfinite(tempC) || tempC < -100 || tempC > 300)
    throw std::invalid_argument("tempC outside supported range");
  const Value result = evaluate(parsed, tempC, {vd, vg, vs, vb});
  return {.drain = result.current[0],
          .gate = result.current[1],
          .source = result.current[2],
          .bulk = result.current[3]};
}

double evaluateBsimDc(const Json& model, double w, double l, double tempC, double vd, double vg,
                      double vs, double vb)
{
  return evaluateBsimDcTerminals(model, w, l, tempC, vd, vg, vs, vb).drain;
}

Json bsimdc(const Json& args)
{
  if (!args.is_object() || !args.contains("model") || !args.contains("w") || !args.contains("l") ||
      !args.contains("sweep") || !args["sweep"].is_object() || !args.contains("bias") ||
      !args["bias"].is_object())
    throw std::invalid_argument("bsimdc requires model, w, l, sweep and bias");
  const std::set<std::string> allowed{"model", "w", "l", "tempC", "sweep", "bias", "junction"};
  for (auto it = args.begin(); it != args.end(); ++it)
    if (!allowed.contains(it.key()))
      throw std::invalid_argument("unsupported bsimdc request field '" + it.key() + "'");
  Model m = parse(args);
  const double tempC = args.contains("tempC") ? number(args, "tempC", 27) : 27;
  if (tempC < -100 || tempC > 300) throw std::invalid_argument("tempC outside supported range");
  const Json& sweep = args["sweep"];
  for (auto it = sweep.begin(); it != sweep.end(); ++it)
    if (it.key() != "type" && it.key() != "start" && it.key() != "stop" && it.key() != "step")
      throw std::invalid_argument("unsupported sweep field '" + it.key() + "'");
  if (!sweep.contains("type") || !sweep["type"].is_string())
    throw std::invalid_argument("sweep type must be vgs or vds");
  const std::string type = lower(sweep["type"].get<std::string>());
  if (type != "vgs" && type != "vds") throw std::invalid_argument("sweep type must be vgs or vds");
  const double start = biasNumber(sweep, "start", 0, true), stop = biasNumber(sweep, "stop", 0, true);
  const double step = biasNumber(sweep, "step", 0, true);
  if (step == 0) throw std::invalid_argument("sweep step cannot be zero");
  const double intervals = (stop - start) / step, rounded = std::round(intervals);
  if (!std::isfinite(intervals) || intervals < -1e-10 || std::abs(intervals - rounded) > 1e-8 ||
      rounded + 1 > MaxSamples)
    throw std::invalid_argument("sweep must reach stop with at most 1001 samples");
  const Json& bias = args["bias"];
  for (auto it = bias.begin(); it != bias.end(); ++it)
    if (it.key() != "vgs" && it.key() != "vds" && it.key() != "vbs")
      throw std::invalid_argument("unsupported bias field '" + it.key() + "'");
  const double vgs = type == "vds" ? biasNumber(bias, "vgs", 0, true) : 0;
  const double vds = type == "vgs" ? biasNumber(bias, "vds", 0, true) : 0;
  const double vbs = biasNumber(bias, "vbs", 0, false);
  Json samples = Json::array();
  for (std::size_t index = 0; index < static_cast<std::size_t>(rounded + 1); ++index) {
    const double x = start + static_cast<double>(index) * step;
    const std::array<double, 4> voltages{type == "vds" ? x : vds, type == "vgs" ? x : vgs, 0.0, vbs};
    const Value value = evaluate(m, tempC, voltages);
    Json capacitances = Json::object();
    static constexpr const char *names[] = {"d", "g", "s", "b"};
    for (std::size_t col = 0; col < 4; ++col) {
      auto vp = voltages, vm = voltages;
      const double h = 1e-6 * std::max(1.0, std::abs(voltages[col]));
      vp[col] += h;
      vm[col] -= h;
      const Value plus = evaluate(m, tempC, vp), minus = evaluate(m, tempC, vm);
      for (std::size_t row = 0; row < 4; ++row) {
        const double cap = (plus.charge[row] - minus.charge[row]) / (2 * h);
        if (!std::isfinite(cap)) throw std::invalid_argument("BSIMDC capacitance is non-finite");
        capacitances[std::string("c") + names[row] + names[col]] = cap;
      }
    }
    Json currents = Json::object(), charges = Json::object();
    for (std::size_t terminal = 0; terminal < 4; ++terminal) {
      currents[names[terminal]] = value.current[terminal];
      charges[names[terminal]] = value.charge[terminal];
    }
    samples.push_back(
      {{"sweep", x},
       {"voltages", {{"d", voltages[0]}, {"g", voltages[1]}, {"s", voltages[2]}, {"b", voltages[3]}}},
       {"currents", std::move(currents)},
       {"charges", std::move(charges)},
       {"capacitances", std::move(capacitances)},
       {"id", value.current[0]},
       {"leakage",
        {{"junctionDrain", value.drainJunction},
         {"junctionSource", value.sourceJunction},
         {"gateBody", value.gateLeakage},
         {"gidl", value.gidl},
         {"gisl", value.gisl}}}});
  }
  return {
    {"analysis", "dc"},
    {"sweepUnit", "V"},
    {"backend", "native-bsimdc-subset"},
    {"model", m.original},
    {"w", m.width},
    {"l", m.length},
    {"tempC", tempC},
    {"sweep", {{"type", type}, {"start", start}, {"stop", stop}, {"step", step}, {"unit", "V"}}},
    {"samples", std::move(samples)},
    {"assumptions",
     Json::array(
       {("Uses the existing reduced intrinsic BSIM3/4 channel evaluator plus temperature-scaled "
         "diffusion junction currents."),
        ("Junction current densities JS/JSW/JSWG are A/m^2, A/m and A/m; AD/AS are m^2, PD/PS are "
         "m. Omitted geometry defaults to W*L and 2*(W+L)."),
        ("Junction depletion charge integrates CJ/CJSW/CJSWG with grading coefficients and FC "
         "continuation; TT adds forward diffusion charge. Four-terminal charge sums are conserved."),
        ("DVT0/1/2, DVT0W/1W/2W and K3/K3B add reduced short/narrow-channel threshold terms. "
         "IGBMOD=1 adds reduced Fowler-Nordheim gate-to-body leakage. GIDLMOD=1 enables reduced "
         "field-assisted drain/source leakage with AGIDL/BGIDL/CGIDL/EGIDL and "
         "AGISL/BGISL/CGISL/EGISL. NQS, noise, "
         "gate-channel tunneling and full BSIM3/4 coverage are not implemented."),
        "W/L in m, U0 in cm^2/V/s, temperature in degC.",
        ("Equation references: UC Berkeley BSIM3v3.3/BSIM4 MOSFET Model User Manuals, sections "
         "3.2-3.7 and 6.2; "
         "https://ngspice.sourceforge.io/external-documents/models/bsim330_manual.pdf")})}};
}

}  // namespace scadagent::eda
