#include "../subckt/subckt.h"

#include <cmath>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include "agent.h"
#include <string>

namespace {
void require(bool condition, const char *message)
{
  if (!condition) throw std::runtime_error(message);
}

template <class F>
void rejects(F&& action, const char *message)
{
  try {
    action();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error(message);
}
}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::subckt;
  const std::string deck = R"SPICE(* RC subcircuit with continuation and local model
.SUBCKT RCELL IN OUT PARAMS: R=1k C=1u
R1 IN OUT {R}
C1 OUT 0 {C}
.ENDS RCELL
.SUBCKT WRAP IN OUT PARAMS: RV=2k C=2p CN=1n
XCORE IN OUT RCELL PARAMS: R={RV} C={C}
XCORE2 IN OUT RCELL PARAMS: R={RV} C={CN}
.ENDS WRAP
)SPICE";

  const Json inspected = subckt({{"action", "inspect"}, {"text", deck}});
  require(inspected.at("subcircuits").size() == 2, "inspect must list both definitions");
  require(inspected.at("subcircuits")[0].at("pins") == Json::array({"in", "out"}),
          "ports preserve declaration order");
  require(inspected.at("subcircuits")[0].at("params").size() == 2, "defaults are exposed");

  const Json expanded = subckt({{"action", "expand"},
                                {"text", deck},
                                {"name", "WRAP"},
                                {"pins", Json::array({"vin", "vout"})},
                                {"instance", "U1"},
                                {"params", {{"RV", 3300.0}, {"C", 3e-12}}}});
  require(expanded.at("components").size() == 4, "nested X must recursively flatten");
  require(expanded.at("components")[0].at("name") == "u1__xcore__r1", "element names must be scoped");
  require(
    expanded.at("components")[0].at("a") == "vin" && expanded.at("components")[0].at("b") == "vout",
    "ordered ports must bind to caller nets");
  require(std::abs(expanded.at("components")[0].at("value").get<double>() - 3300.0) < 1e-9,
          "nested parameter override must propagate");
  require(std::abs(expanded.at("components")[1].at("value").get<double>() - 3e-12) < 1e-25,
          "pF values must survive nested parameter substitution without rounding to zero");
  require(std::abs(expanded.at("components")[3].at("value").get<double>() - 1e-9) < 1e-21,
          "nF defaults must survive nested parameter substitution");

  const Json diode = subckt(
    {{"action", "expand"},
     {"text", ".SUBCKT CLAMP IN OUT\nD1 IN OUT DIODE\n.MODEL DIODE D(IS=2e-14\n+ N=1.1)\n.ENDS CLAMP"},
     {"name", "CLAMP"},
     {"pins", Json::array({"a", "b"})}});
  require(diode.at("components").size() == 1 && diode.at("components")[0].at("type") == "D",
          "local diode model must be recognized");
  require(std::abs(diode.at("components")[0].at("is").get<double>() - 2e-14) < 1e-25 &&
            std::abs(diode.at("components")[0].at("n").get<double>() - 1.1) < 1e-12,
          "continued .MODEL values must be preserved");

  const Json mos = subckt({{"action", "expand"},
                           {"text",
                            ".SUBCKT FET D G S\nM1 D G S S NDEV W=20u L=1u\n.MODEL NDEV NMOS (LEVEL=1 "
                            "KP=2m VTO=0.8 RD=2)\n.ENDS FET"},
                           {"name", "FET"},
                           {"pins", Json::array({"d", "g", "s"})}});
  require(mos.at("components").size() == 2 && mos.at("components")[0].at("type") == "R" &&
            mos.at("components")[1].at("type") == "M",
          "LEVEL=1 model and series resistance must expand");
  require(std::abs(mos.at("components")[1].at("w").get<double>() - 20e-6) < 1e-18 &&
            std::abs(mos.at("components")[1].at("l").get<double>() - 1e-6) < 1e-18,
          "MOS instance W/L must be preserved");

  const Json simulated =
    subckt({{"action", "simulate"},
            {"text", deck},
            {"step", 0.0001},
            {"steps", 10},
            {"uic", true},
            {"components", Json::array({Json{{"name", "VIN"},
                                             {"type", "V"},
                                             {"a", "vin"},
                                             {"b", "0"},
                                             {"value", 0.0},
                                             {"waveform",
                                              {{"type", "pulse"},
                                               {"low", 0.0},
                                               {"high", 5.0},
                                               {"delay", 0.0},
                                               {"rise", 0.0},
                                               {"fall", 0.0},
                                               {"width", 0.01},
                                               {"period", 0.02}}}},
                                        Json{{"name", "U1"},
                                             {"type", "X"},
                                             {"subckt", "RCELL"},
                                             {"pins", Json::array({"vin", "out"})}}})}});
  require(simulated.at("analysis") == "tran" && simulated.at("samples").size() == 10,
          "simulate returns transient samples");
  require(simulated.at("subcircuits").size() == 1 && simulated.at("assumptions").is_array(),
          "simulate reports expansion context");
  require(std::isfinite(simulated.at("samples").back().at("voltages").at("out").get<double>()),
          "output is finite");

  rejects([&] { subckt({{"action", "inspect"}, {"text", ".SUBCKT A IN OUT\nR1 IN OUT 1k"}}); },
          "unterminated definition must fail");
  rejects([&] { subckt({{"action", "inspect"}, {"text", ".include secret.lib\n"}}); },
          "include must be rejected");
  rejects(
    [&] {
      subckt({{"action", "expand"}, {"text", deck}, {"name", "RCELL"}, {"pins", Json::array({"x"})}});
    },
    "wrong pin count must fail");
  rejects(
    [&] {
      subckt({{"action", "expand"},
              {"text", deck},
              {"name", "RCELL"},
              {"pins", Json::array({"x", "y"})},
              {"params", {{"UNKNOWN", 1.0}}}});
    },
    "unknown parameter override must fail");
  rejects(
    [&] {
      subckt({{"action", "expand"},
              {"text",
               ".SUBCKT CHILD A B PARAMS: C=1p\nC1 A B {C}\n.ENDS CHILD\n.SUBCKT PARENT A B\nX1 A B "
               "CHILD PARAMS: WRONG=2p\n.ENDS PARENT"},
              {"name", "PARENT"},
              {"pins", Json::array({"a", "b"})}});
    },
    "unknown nested parameter override must fail");
  rejects(
    [&] {
      subckt(
        {{"action", "expand"},
         {"text", ".SUBCKT FET D G S\nM1 D G S S NDEV\n.MODEL NDEV NMOS (LEVEL=2 KP=1m)\n.ENDS FET"},
         {"name", "FET"},
         {"pins", Json::array({"d", "g", "s"})}});
    },
    "unsupported MOS model level must fail");
  rejects(
    [&] {
      subckt(
        {{"action", "expand"},
         {"text", ".SUBCKT FET D G S\nM1 D G S S NDEV\n.MODEL NDEV NMOS (LEVEL=1 RD=-1)\n.ENDS FET"},
         {"name", "FET"},
         {"pins", Json::array({"d", "g", "s"})}});
    },
    "negative MOS resistance must fail");
  rejects(
    [&] {
      subckt({{"action", "expand"},
              {"text", ".SUBCKT A IN OUT\nX1 IN OUT A\n.ENDS A"},
              {"name", "A"},
              {"pins", Json::array({"x", "y"})}});
    },
    "recursive expansion must fail");

  Json arithmetic{{"action", "expand"},
                  {"name", "stage"},
                  {"pins", {"in", "out"}},
                  {"params", {{"gain", 3}}},
                  {"text", R"(.param unit=1k
.subckt stage a b params: gain=1
.param rx={unit * (gain + 1) / 2}
R1 a b {rx - 1e-3 * 1k}
C1 b 0 {2p * gain}
.ends)"}};
  const auto expandedCell = subckt(arithmetic).at("components");
  require(expandedCell.at(0).at("value") == 1999, "local parameter substitution");
  require(std::abs(expandedCell.at(1).at("value").get<double>() - 6e-12) < 1e-24, "scaled parameter");
  for (const auto *bad : {"{1 / 0}", "{1e300 * 1e300}", "{gain()}", "{unknown}", "{1 2}", "{(3 * 4}",
                          "{----------------------------------1}"}) {
    arithmetic["text"] = std::string(".subckt stage a b params: gain=1\nR1 a b ") + bad + "\n.ends";
    rejects([&] { subckt(arithmetic); }, "invalid expression must fail");
  }
  std::cout << "subckt tests passed\n";
  return EXIT_SUCCESS;
}
