#include "agent.h"
#include "powerboard.h"
#include "eda/mna.h"

#include <cmath>
#include <format>
#include <stdexcept>
#include <string>

namespace scadagent::eda::power {
Json simulate(const Json& design, double input, double loadMa)
{
  // DC equivalent only. Re-evaluate the pass-element drop for every supply point.
  // The load, LED and bias all draw through the one VBUS source.
  const auto& parts = design.at("parts");
  const auto part = [&](const std::string& id) -> const Json& {
    for (const auto& item : parts)
      if (item.at("ref") == id) return item;
    throw std::logic_error("unknown power component " + id);
  };
  const auto pin = [&](const std::string& id, int n) {
    const auto net = part(id).at("nets").at(n - 1).get<std::string>();
    return net == "GND" ? std::string("0") : net;
  };
  const double ohms = part("R1").at("ohms");
  constexpr double nominal = 3.3, vf = 1.9, iq = 1.6e-6, rout = .15;
  Json components = Json::array();
  std::string deck = "USB-C carrier DC equivalent, pass drop fixed at selected VBUS\n";
  const auto add = [&](const std::string& name, const std::string& a, const std::string& b, double v) {
    components.push_back(
      {{"type", name.substr(0, 1)}, {"name", name}, {"a", a}, {"b", b}, {"value", v}});
    deck += std::format("{} {} {} {}\n", name, a, b, v);
  };
  const bool b = design.contains("revision");
  const double bias = b ? .0001 : 0, diode = b ? .30 : 0, fuse = b ? 1.5 : 0;
  const double expected = (nominal - rout * loadMa / 1000 + rout * vf / ohms) / (1 + rout / ohms);
  const double vin = input - diode - fuse * (loadMa / 1000 + (expected - vf) / ohms + iq + bias);
  if (b) {
    add("VbusIn", pin("J1", 2), pin("J1", 1), input);
    add("Rfuse", pin("F1", 1), pin("F1", 2), fuse);
    add("Itvs", pin("D3", 1), pin("D3", 2), bias);
    add("Vschottky", pin("D2", 1), pin("D2", 2), diode);
    for (const auto *id : {"R2", "R3"}) add(id, pin(id, 1), pin(id, 2), 5100);
  } else add("VbusIn", pin("J1", 7), pin("J1", 8), input);
  add("Vdrop", pin("U1", 2), "REF", vin - nominal);
  add("Rout", "REF", pin("U1", 3), rout);
  add("Iq", pin("U1", 2), pin("U1", 1), iq);
  add("C1", pin("C1", 2), pin("C1", 1), 2.2e-6);
  add("C2", pin("C2", 1), pin("C2", 2), 2.2e-6);
  add("R1", pin("R1", 1), pin("R1", 2), ohms);
  add("Vled", pin("D1", 1), pin("D1", 2), vf);
  add("Iload", pin("J2", 1), pin("J2", 2), loadMa / 1000);
  const auto result = mna({{"components", components}});
  const auto& sample = result.at("samples")[0];
  const double v = sample.at("voltages").at("v33"), led = sample.at("currents").at("r1");
  const double current = -sample.at("currents").at("vbusin").get<double>();
  if (std::abs(v - expected) > 1e-8 || std::abs(current - bias - led - iq - loadMa / 1000) > 1e-9 ||
      led <= 0)
    throw std::runtime_error("Inconsistent rail operating point");
  return {
    {"backend", "mna"},
    {"inputV", input},
    {"loadMa", loadMa},
    {"outputV", v},
    {"ledMa", led * 1000},
    {"inputMa", current * 1000},
    {"ldoLossMw", 1000 * (vin * (current - bias) - v * (current - bias - iq))},
    {"assumptions", {{"passDropV", vin - nominal}, {"outputOhm", rout}, {"ledVf", vf}, {"biasA", iq}}},
    {"components", components},
    {"residuals", result.at("residuals")},
    {"netlist", deck + ".save v(vbus) v(v33) i(VbusIn) i(Vled)\n.op\n.end\n"}};
}
}  // namespace scadagent::eda::power
