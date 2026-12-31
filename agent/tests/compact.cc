#include "../compact/compact.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include "agent.h"
#include <string>

namespace {

using scadagent::Json;

void require(bool condition, const char *message)
{
  if (!condition) throw std::runtime_error(message);
}

Json model(std::string type = "nmos")
{
  const double polarity = type == "pmos" ? -1.0 : 1.0;
  return {{"name", type == "pmos" ? "P_SYNTH" : "N_SYNTH"},
          {"type", type},
          {"level", 49},
          {"version", "3.3.0"},
          {"parameters",
           {{"level", 49},
            {"version", "3.3.0"},
            {"vth0", polarity * 0.5},
            {"u0", 600.0},
            {"tox", 2e-9},
            {"k1", 0.5},
            {"phi", 0.7},
            {"ua", 1e-9},
            {"ub", 1e-18},
            {"vsat", 1e5},
            {"lambda", 0.02}}}};
}

Json nmosCircuit()
{
  return {
    {"components",
     Json::array({Json{{"name", "VDD"}, {"type", "V"}, {"a", "vdd"}, {"b", "0"}, {"value", 3.3}},
                  Json{{"name", "VG"}, {"type", "V"}, {"a", "gate"}, {"b", "0"}, {"value", 0.0}},
                  Json{{"name", "RD"}, {"type", "R"}, {"a", "vdd"}, {"b", "drain"}, {"value", 1000.0}},
                  Json{{"name", "M1"},
                       {"type", "M"},
                       {"d", "drain"},
                       {"g", "gate"},
                       {"s", "0"},
                       {"bulk", "0"},
                       {"w", 10e-6},
                       {"l", 1e-6},
                       {"model", model()}}})},
    {"sweep", {{"source", "VG"}, {"start", 0.0}, {"stop", 1.5}, {"step", 0.1}}}};
}

double get(const Json& object, const char *key)
{
  const double result = object.at(key).get<double>();
  require(std::isfinite(result), "result is finite");
  return result;
}

template <typename F>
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
  using scadagent::eda::compact;
  const Json nmos = compact(nmosCircuit());
  require(nmos.at("analysis") == "dc" && nmos.at("backend") == "native-bsim-subset",
          "analysis result contract");
  const auto& samples = nmos.at("samples");
  require(samples.size() == 16, "inclusive DC grid count");
  require(get(samples.front().at("voltages"), "drain") > 3.29, "NMOS cutoff drain voltage");
  require(get(samples.back().at("currents"), "m1") > 1e-3, "NMOS channel current rises above threshold");
  require(get(samples.back().at("voltages"), "drain") < get(samples.front().at("voltages"), "drain"),
          "NMOS loaded drain voltage falls with gate drive");
  require(nmos.at("residuals").at("maxKcl").get<double>() < 1e-8, "KCL residual");
  require(nmos.at("residuals").at("maxKvl").get<double>() < 1e-8, "KVL residual");
  require(nmos.at("models")[0].at("equation").get<std::string>().find("BSIM3") != std::string::npos,
          "equation subset is identified");

  Json engineCircuit = nmosCircuit();
  engineCircuit["components"][3]["modelEngine"] = "mos";
  engineCircuit["components"][3]["tempC"] = 27.0;
  const Json engineResult = compact(engineCircuit);
  require(engineResult.at("samples").size() == 16, "MOS engine loaded sweep grid");
  require(get(engineResult.at("samples").back().at("currents"), "m1") > 1e-3,
          "MOS engine drain current is stamped into loaded circuit");
  require(get(engineResult.at("samples").back().at("voltages"), "drain") < 3.3,
          "MOS engine current produces loaded drain drop");
  require(engineResult.at("residuals").at("maxKcl").get<double>() < 1e-8,
          "MOS engine loaded circuit KCL residual");
  require(engineResult.at("models")[0].at("modelEngine") == "mos", "MOS engine provenance is reported");

  const Json fixedBias = compact(
    {{"components",
      Json::array({Json{{"name", "VDS"}, {"type", "V"}, {"a", "drain"}, {"b", "0"}, {"value", 1.0}},
                   Json{{"name", "VG"}, {"type", "V"}, {"a", "gate"}, {"b", "0"}, {"value", 1.5}},
                   Json{{"name", "M1"},
                        {"type", "M"},
                        {"d", "drain"},
                        {"g", "gate"},
                        {"s", "0"},
                        {"bulk", "0"},
                        {"w", 10e-6},
                        {"l", 1e-6},
                        {"model", model()}}})},
     {"sweep", {{"source", "VG"}, {"start", 1.5}, {"stop", 1.5}, {"step", 0.1}}}});
  const double id = get(fixedBias.at("samples")[0].at("currents"), "m1");
  require(id > 0.0015 && id < 0.0017, "fixed-bias intrinsic equation analytical range");
  require(std::abs(id + get(fixedBias.at("samples")[0].at("currents"), "vds")) < 1e-8,
          "fixed-bias MOS current balances VDS branch KCL");

  auto reversed = nmosCircuit();
  reversed["components"][3]["d"] = "0";
  reversed["components"][3]["s"] = "drain";
  const auto reverse = compact(reversed);
  require(std::abs(get(reverse.at("samples").back().at("currents"), "m1") +
                   get(samples.back().at("currents"), "m1")) < 1e-9,
          "Reverse channel sign");
  rejects(
    [&] {
      auto floating = nmosCircuit();
      floating["components"].push_back(
        {{"name", "RX"}, {"type", "R"}, {"a", "loose"}, {"b", "floating"}, {"value", 1000}});
      floating["components"][0]["value"] = 0;
      compact(floating);
    },
    "singular zero-bias circuit");
  Json pmosCircuit = nmosCircuit();
  pmosCircuit["components"][0]["value"] = 3.3;
  pmosCircuit["components"][1]["value"] = 3.3;
  pmosCircuit["components"][2]["a"] = "drain";
  pmosCircuit["components"][2]["b"] = "0";
  pmosCircuit["components"][3]["d"] = "drain";
  pmosCircuit["components"][3]["s"] = "vdd";
  pmosCircuit["components"][3]["bulk"] = "vdd";
  pmosCircuit["components"][3]["model"] = model("pmos");
  pmosCircuit["sweep"] = {{"source", "VG"}, {"start", 3.3}, {"stop", 1.8}, {"step", -0.1}};
  const Json pmos = compact(pmosCircuit);
  require(get(pmos.at("samples").back().at("currents"), "m1") < -1e-3,
          "PMOS drain current sign and conduction");
  require(get(pmos.at("samples").back().at("voltages"), "drain") > 0.1, "PMOS load voltage responds");

  rejects(
    [&] {
      Json bad = nmosCircuit();
      bad["components"][3]["model"]["parameters"]["rdsw"] = 1.0;
      compact(bad);
    },
    "unsupported model parameter must fail closed");
  rejects(
    [&] {
      Json bad = nmosCircuit();
      bad["components"][3]["tempC"] = 27.0;
      compact(bad);
    },
    "temperature requires explicit MOS engine selection");
  rejects(
    [&] {
      Json bad = nmosCircuit();
      bad["components"][3]["model"]["parameters"]["tox"] = -1.0;
      compact(bad);
    },
    "invalid oxide thickness must fail");
  rejects(
    [&] {
      Json bad = nmosCircuit();
      bad["sweep"]["step"] = 0;
      compact(bad);
    },
    "zero step must fail");
  rejects(
    [&] {
      Json bad = nmosCircuit();
      bad["components"][3]["w"] = 0;
      compact(bad);
    },
    "zero width must fail");
  rejects(
    [&] {
      Json bad = nmosCircuit();
      bad["components"][3]["model"]["level"] = 14;
      compact(bad);
    },
    "native model level outside subset must fail");
  rejects(
    [&] {
      Json bad = nmosCircuit();
      bad["components"].push_back(
        {{"name", "VDD2"}, {"type", "V"}, {"a", "vdd"}, {"b", "0"}, {"value", 4.0}});
      compact(bad);
    },
    "inconsistent parallel ideal sources must fail");
  std::cout << "compact BSIM tests passed\n";
  return 0;
}
