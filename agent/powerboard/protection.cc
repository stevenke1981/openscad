#include "agent.h"
#include "revb.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace scadagent::eda::power::revb {
void analyze(Json& design, double ambient)
{
  const auto& p = design.at("power");
  const double vin = 3.3 + p.at("assumptions").at("passDropV").get<double>();
  const double amps = p.at("inputMa").get<double>() / 1000;
  const double load = p.at("loadMa").get<double>() / 1000;
  const double supply = p.at("inputV");
  const double ledDrop = p.at("outputV").get<double>() - 1.9;
  const double r = ledDrop * 1000 / p.at("ledMa").get<double>();
  // Catalog limits at 23 C. A PPTC is time dependent and will not limit a
  // current-limited LDO fault below its trip rating.
  design["protection"] = {
    {"ccOhms", {5100, 5100}},
    {"holdA23C", .25},
    {"tripA23C", .50},
    {"nominalFuseOhms", 1.5},
    {"fuseLossMw", 1500 * amps * amps},
    {"holdMarginMa23C", 250 - 1000 * amps},
    {"forwardDropV", .30},
    {"reversePath", "D2 blocks VIN to VBUS except leakage"},
    {"tvsStandOffV", 5.8},
    {"tvsLeakageAssumedMa", .1},
    {"tvsClampV", 10.5},
    {"clampTestA", 57.1},
    {"surgeQualified", false},
    {"regulatorInputV", vin},
    {"warning", "TVS pulse clamp exceeds LDO rating. No guaranteed surge survival."}};

  // One-pole pass current servo, C1 behind D2 and the fuse, C2 with a
  // resistive LED branch. Integrate charge using a fixed step and check DC recovery.
  constexpr double capacitance = 2.2e-6, dt = 1e-8, tau = 3e-6, rout = .15, bias = 1.6e-6;
  double in = 0, out = 0, pass = 0, low = 10, peak = 0;
  Json samples = Json::array();
  for (int i = 0; i <= 150000; ++i) {
    const double sink = i < 100000 ? 0 : load;
    if (i >= 100000) low = std::min(low, out);
    peak = std::max(peak, out);
    if (i % 500 == 0 || (i >= 100000 && i <= 103000 && i % 50 == 0))
      samples.push_back({i / 100., in, out, 1000 * pass});
    if (i == 150000) break;
    const double target = std::clamp((std::min(3.3, in - .18) - out) / rout, 0., .25);
    // Explicit 100 us supply ramp. An ideal voltage step would also imply
    // an unmodelled cable inrush spike at t=0.
    const double bus = supply * std::min(1., i / 10000.);
    const double source = std::max(0., (bus - .30 - in) / 1.5 - .0001);
    pass += (target - pass) * (1 - std::exp(-dt / tau));
    in = std::max(0., in + dt * (source - pass - bias) / capacitance);
    out = std::max(0., out + dt * (pass - sink - std::max(0., out - 1.9) / r) / capacitance);
  }
  if (!std::isfinite(out) || std::abs(out - p.at("outputV").get<double>()) > .001)
    throw std::runtime_error("Load-step model did not settle to the DC operating point");
  design["transient"] = {{"model", "bounded pass-current servo"},
                         {"timeStepNs", 10},
                         {"loopUs", 3},
                         {"stepUs", 1000},
                         {"supplyRampUs", 100},
                         {"columns", {"us", "vinV", "outputV", "passMa"}},
                         {"samples", samples},
                         {"stepMinimumV", low},
                         {"peakV", peak},
                         {"finalV", out}};

  // TO-92 junction-to-ambient figure from DS20001826F. Time constant is
  // an explicit assumption. Use the exact first-order response to constant DC load.
  constexpr double theta = 92, seconds = 30;
  const double rise = p.at("ldoLossMw").get<double>() * .001 * theta;
  Json curve = Json::array();
  for (int t = 0; t <= 180; t += 5) curve.push_back({t, ambient + rise * (1 - std::exp(-t / seconds))});
  design["thermal"] = {{"ambientC", ambient},
                       {"thetaJA", theta},
                       {"timeConstantS", seconds},
                       {"riseC", rise},
                       {"steadyJunctionC", ambient + rise},
                       {"withinRange", ambient + rise <= 125},
                       {"columns", {"seconds", "junctionC"}},
                       {"samples", curve}};
}
}  // namespace scadagent::eda::power::revb
