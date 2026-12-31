#include "bsimphysics.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace scadagent::eda {
namespace {
constexpr double Kq = 8.617333262145e-5;
constexpr double Eg = 1.12;

std::string lower(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

std::map<std::string, double> parameters(const Json& model)
{
  if (!model.is_object() || !model.contains("parameters") || !model["parameters"].is_object())
    throw std::invalid_argument("BSIM physics requires a parameter object");
  std::map<std::string, double> values;
  for (auto it = model["parameters"].begin(); it != model["parameters"].end(); ++it) {
    const std::string key = lower(it.key());
    if (key == "version") continue;
    if (!it.value().is_number() || !std::isfinite(it.value().get<double>()))
      throw std::invalid_argument("BSIM physics parameter must be finite numeric");
    values[key] = it.value().get<double>();
  }
  return values;
}

double p(const std::map<std::string, double>& values, const char *key, double fallback = 0)
{
  const auto it = values.find(key);
  return it == values.end() ? fallback : it->second;
}

double diodeCharge(double voltage, double c0, double vj, double grading, double fc)
{
  if (c0 == 0) return 0;
  if (vj <= 0 || grading < 0 || grading > 1 || fc <= 0 || fc >= 1)
    throw std::invalid_argument("junction capacitance parameters are outside the supported range");
  const double transition = fc * vj;
  // BSIM junction depletion capacitance uses C(V)=C0*(1-V/PB)^(-M).
  // Integrate that law so the charge state is conservative instead of using
  // C(V)*V; above FC*PB continue with the tangent capacitance at FC.
  const auto primitive = [&](double value) {
    const double normalized = std::max(1e-12, 1.0 - value / vj);
    if (std::abs(grading - 1.0) < 1e-9) return -c0 * vj * std::log(normalized);
    return c0 * vj * (1.0 - std::pow(normalized, 1.0 - grading)) / (1.0 - grading);
  };
  if (voltage <= transition) return primitive(voltage);
  const double cAtFc = c0 * std::pow(1.0 - fc, -grading);
  return primitive(transition) + cAtFc * (voltage - transition);
}

double diodeCap(double voltage, double c0, double vj, double grading, double fc)
{
  if (c0 == 0) return 0;
  if (vj <= 0 || grading < 0 || grading > 1 || fc <= 0 || fc >= 1)
    throw std::invalid_argument("junction capacitance parameters are outside the supported range");
  const double normalized = 1.0 - std::min(voltage, fc * vj) / vj;
  return c0 * std::pow(std::max(1e-12, normalized), -grading);
}

}  // namespace

double bsimThresholdCorrection(const Json& model, double w, double l, double vd, double vs, double vb)
{
  const auto values = parameters(model);
  const bool pmos = lower(model.at("type").get<std::string>()) == "pmos";
  const double polarity = pmos ? -1.0 : 1.0;
  const double tox = model.at("level").get<int>() == 49 ? p(values, "tox") : p(values, "toxe");
  const double weff = w - 2 * (p(values, "wint") + p(values, "dwc"));
  const double leff = l - 2 * (p(values, "lint") + p(values, "dlc"));
  if (tox <= 0 || weff <= 0 || leff <= 0)
    throw std::invalid_argument("invalid geometry for DVT correction");
  const double internalSource = polarity * (vd - vs) < 0 ? vd : vs;
  const double vbs = polarity * (vb - internalSource);
  const double phi = p(values, "phi", 0.7);
  const double xj = p(values, "xj", std::max(leff / 3, 1e-9));
  if (phi <= 0 || xj <= 0) throw std::invalid_argument("PHI and XJ must be positive");
  const double characteristicLength = std::sqrt((11.7 / 3.9) * tox * xj);
  const double builtIn = 0.7 + phi;
  // Reduced BSIM3 short-channel/narrow-width threshold terms, using the
  // characteristic electrostatic length sqrt(epsSi/epsOx * TOX * XJ).
  const double longRange =
    p(values, "dvt0") *
    std::exp(std::clamp(-p(values, "dvt1") * leff / characteristicLength, -100.0, 100.0)) *
    (1 + p(values, "dvt2") * vbs) * (builtIn - phi);
  const double narrowWidth =
    p(values, "dvt0w") *
    std::exp(std::clamp(-p(values, "dvt1w") * weff / characteristicLength, -100.0, 100.0)) *
    (1 + p(values, "dvt2w") * vbs) * (builtIn - phi);
  const double widthFactor =
    p(values, "k3") * tox / weff * (1 - p(values, "k3b") * vbs) * (builtIn - phi);
  // Reduced form of the BSIM3 short-channel/narrow-width Vth correction terms;
  // coefficients follow the model-card definitions and lengths are SI metres.
  const double correction = -longRange - narrowWidth + widthFactor;
  if (!std::isfinite(correction)) throw std::invalid_argument("BSIM threshold correction is non-finite");
  return polarity * correction;
}

BsimJunctionResult bsimJunction(const Json& model, double tempC, bool pmos, bool source, double area,
                                double perimeter, double gatePerimeter, double anodeCathodeVoltage)
{
  const auto values = parameters(model);
  if (!std::isfinite(tempC) || tempC < -100 || tempC > 300 || area < 0 || perimeter < 0 ||
      gatePerimeter < 0)
    throw std::invalid_argument("junction temperature or geometry is invalid");
  const double js = p(values, source ? "jss" : "jsd", p(values, "js"));
  const double jsw = source ? p(values, "jsws", p(values, "jssw", p(values, "jsw")))
                            : p(values, "jswd", p(values, "jsw"));
  const double jswg = source ? p(values, "jswgs", p(values, "jsswg", p(values, "jswg")))
                             : p(values, "jswgd", p(values, "jswg"));
  if (js < 0 || jsw < 0 || jswg < 0)
    throw std::invalid_argument("junction current densities cannot be negative");
  // Temperature-scaled saturation current follows the BSIM junction form:
  // Is(T)=Is(Tnom)*(T/Tnom)^XTI*exp[-Eg/k*(1/T-1/Tnom)].
  const double isNominal = js * area + jsw * perimeter + jswg * gatePerimeter;
  const double t = tempC + 273.15, tnom = p(values, "tnom", 27) + 273.15;
  const double xti = p(values, "xti", 3.0);
  const double thermalExponent = -Eg / Kq * (1.0 / t - 1.0 / tnom);
  const double is =
    isNominal * std::pow(t / tnom, xti) * std::exp(std::clamp(thermalExponent, -100.0, 100.0));
  const double emission = p(values, "n", 1.0);
  if (emission <= 0 || emission > 10)
    throw std::invalid_argument("junction emission N must be in (0,10]");
  const double vthermal = Kq * t * emission;
  // Shockley diffusion current with model emission coefficient N.
  const double diodeForward =
    is * (std::exp(std::clamp(anodeCathodeVoltage / vthermal, -100.0, 100.0)) - 1.0);
  const double cArea = p(values, source ? "cjs" : "cjd", p(values, "cj"));
  const double cSide = p(values, "cjsw");
  const double cGate = p(values, "cjswg");
  const double mj = p(values, source ? "mjs" : "mjd", p(values, "mj", 0.5));
  const double mSide = p(values, "mjsw", 0.33), mGate = p(values, "mjswg", mSide);
  const double pb = p(values, "pb", 0.8), pbsw = p(values, "pbsw", pb), pbswg = p(values, "pbswg", pbsw);
  const double fc = p(values, "fc", 0.5);
  const double qAnode = diodeCharge(anodeCathodeVoltage, cArea * area, pb, mj, fc) +
                        diodeCharge(anodeCathodeVoltage, cSide * perimeter, pbsw, mSide, fc) +
                        diodeCharge(anodeCathodeVoltage, cGate * gatePerimeter, pbswg, mGate, fc) +
                        p(values, "tt") * std::max(0.0, diodeForward);
  const double cap = diodeCap(anodeCathodeVoltage, cArea * area, pb, mj, fc) +
                     diodeCap(anodeCathodeVoltage, cSide * perimeter, pbsw, mSide, fc) +
                     diodeCap(anodeCathodeVoltage, cGate * gatePerimeter, pbswg, mGate, fc);
  if (!std::isfinite(is) || !std::isfinite(diodeForward) || !std::isfinite(qAnode) ||
      !std::isfinite(cap))
    throw std::invalid_argument("BSIM junction equation produced a non-finite result");
  // The physical diffusion terminal is cathode for NMOS and anode for PMOS.
  const double terminalSign = pmos ? 1.0 : -1.0;
  return {.currentIntoDiffusion = terminalSign * diodeForward,
          .chargeOnDiffusion = terminalSign * qAnode,
          .capacitance = cap};
}

double bsimGateBodyLeakage(const Json& model, double w, double l, double tox, double vgate, double vbulk,
                           bool pmos)
{
  const auto values = parameters(model);
  const double mode = p(values, "igbmod");
  if (mode == 0) return 0;
  if (mode != 1) throw std::invalid_argument("only IGBMOD=0 or 1 is supported");
  if (tox <= 0 || w <= 0 || l <= 0) throw std::invalid_argument("invalid gate tunneling geometry");
  const double voltage = vgate - vbulk;
  const bool inversion = (pmos ? -1.0 : 1.0) * voltage >= 0;
  const double coefficient = p(values, inversion ? "aigbinv" : "aigbacc");
  const double barrier = p(values, inversion ? "bigbinv" : "bigbacc");
  if (coefficient < 0 || barrier < 0)
    throw std::invalid_argument("gate tunneling coefficients cannot be negative");
  const double field = std::abs(voltage) / tox;
  if (field == 0) return 0;
  // Reduced Fowler-Nordheim form J=A*Eox^2*exp(-B/Eox), integrated over W*L.
  const double current =
    coefficient * w * l * field * field * std::exp(std::clamp(-barrier / field, -100.0, 0.0));
  if (!std::isfinite(current)) throw std::invalid_argument("gate-body leakage is non-finite");
  return std::copysign(current, voltage);
}

BsimGidlResult bsimGidl(const Json& model, double w, double tox, bool pmos, double vd, double vg,
                        double vs, double vb)
{
  const auto values = parameters(model);
  if (!std::isfinite(w) || !std::isfinite(tox) || w <= 0 || tox <= 0)
    throw std::invalid_argument("invalid GIDL geometry");
  const double mode = p(values, "gidlmod");
  if (mode == 0) return {};
  if (mode != 1) throw std::invalid_argument("only GIDLMOD=0 or 1 is supported");
  const double polarity = pmos ? -1.0 : 1.0;
  const auto sideCurrent = [&](double diffusion, double gate, double bulk, const char *akey,
                               const char *bkey, const char *ckey, const char *ekey) {
    const double a = p(values, akey), b = p(values, bkey), c = p(values, ckey);
    if (a < 0 || b < 0 || c < 0 || p(values, ekey) < 0)
      throw std::invalid_argument("GIDL/GISL coefficients cannot be negative");
    // BSIM4 GIDL/GISL core (manual section 6.2): A*W*Vdg/(3*Toxe) times
    // exp(-3*Toxe*B/Vdg) and the body-bias factor Vdb^3/(C+Vdb^3).
    const double reverseBias = std::max(0.0, polarity * (diffusion - gate) - p(values, ekey));
    const double bodyBias = std::max(0.0, polarity * (diffusion - bulk));
    if (reverseBias == 0 || bodyBias == 0 || a == 0) return 0.0;
    const double bodyCube = bodyBias * bodyBias * bodyBias;
    const double denominator = c + bodyCube;
    if (denominator <= 0) return 0.0;
    const double current = a * w * reverseBias / (3 * tox) *
                           std::exp(std::clamp(-3 * tox * b / reverseBias, -100.0, 0.0)) * bodyCube /
                           denominator;
    if (!std::isfinite(current)) throw std::invalid_argument("GIDL/GISL current is non-finite");
    return polarity * current;
  };
  return {.drain = sideCurrent(vd, vg, vb, "agidl", "bgidl", "cgidl", "egidl"),
          .source = sideCurrent(vs, vg, vb, "agisl", "bgisl", "cgisl", "egisl")};
}

}  // namespace scadagent::eda
