#include "agent.h"
#include "../spice/spice.h"
#include "../vendor/vendor.h"

#include <cassert>
#include <exception>
#include <string>
#include <utility>

namespace {
using scadagent::Json;

Json source(Json extra = Json::object())
{
  Json result{{"name", "V1"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", 1.0}};
  for (const auto& [key, value] : extra.items()) result[key] = value;
  return result;
}

Json makeCircuit(Json sourceItem, Json fields = Json::object())
{
  Json result{
    {"components",
     Json::array({std::move(sourceItem),
                  {{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "0"}, {"value", 1000.0}}})}};
  for (const auto& [key, value] : fields.items()) result[key] = value;
  return result;
}

void rejects(const Json& input)
{
  bool failed = false;
  try {
    (void)scadagent::netlist(input);
  } catch (const std::exception&) {
    failed = true;
  }
  assert(failed);
}

void roundTrip(const Json& exported)
{
  const Json imported = scadagent::importSpice(exported.at("netlist").get<std::string>());
  const Json again = scadagent::netlist(imported);
  assert(again.at("analysis") == exported.at("analysis"));
  assert(again.at("netlist") == exported.at("netlist"));
}
}  // namespace

int main()
{
  using scadagent::Json;
  const Json ac = scadagent::netlist(makeCircuit(
    source({{"ac", 0.25}, {"phase", -30.0}}),
    {{"sweep", {{"type", "ac"}, {"scale", "dec"}, {"points", 20}, {"start", 1.0}, {"stop", 1e6}}}}));
  roundTrip(ac);
  assert(ac.at("analysis") == "ac" && ac.at("sweep").at("scale") == "dec");
  assert(ac.at("netlist").get<std::string>().find(".save all\n") != std::string::npos);
  assert(ac.at("netlist").get<std::string>().find("V1 IN 0 DC 1 AC 0.25 -30\n") != std::string::npos);

  const Json linear = scadagent::netlist(makeCircuit(
    source(),
    {{"sweep", {{"type", "ac"}, {"scale", "lin"}, {"points", 9}, {"start", 10.0}, {"stop", 10.0}}}}));
  roundTrip(linear);
  assert(linear.at("netlist").get<std::string>().find(".ac lin 9 10 10\n") != std::string::npos);
  const Json dc = scadagent::netlist(makeCircuit(
    source(),
    {{"sweep", {{"type", "dc"}, {"source", "V1"}, {"start", 5.0}, {"stop", 0.0}, {"step", -0.5}}}}));
  roundTrip(dc);
  assert(dc.at("sweep").at("source") == "V1");
  assert(dc.at("netlist").get<std::string>().find(".dc V1 5 0 -0.5\n") != std::string::npos);

  const Json pulse = scadagent::netlist(makeCircuit(source({{"waveform",
                                                             {{"type", "pulse"},
                                                              {"low", 0.0},
                                                              {"high", 5.0},
                                                              {"delay", 0.0},
                                                              {"rise", 1e-6},
                                                              {"fall", 1e-6},
                                                              {"width", 0.002},
                                                              {"period", 0.005}}}}),
                                                    {{"step", 0.0001}, {"steps", 50}}));
  roundTrip(pulse);
  assert(pulse.at("netlist").get<std::string>().find("PULSE(0 5 0 1E-06 1E-06 0.002 0.005)") !=
         std::string::npos);
  const Json sine = scadagent::netlist(makeCircuit(source({{"waveform",
                                                            {{"type", "sin"},
                                                             {"offset", 0.0},
                                                             {"amplitude", 1.0},
                                                             {"frequency", 1000.0},
                                                             {"delay", 0.0},
                                                             {"damping", 0.0},
                                                             {"phase", 90.0}}}}),
                                                   {{"step", 1e-5}, {"steps", 100}}));
  roundTrip(sine);
  assert(sine.at("netlist").get<std::string>().find("SIN(0 1 1000 0 0 90)") != std::string::npos);

  const std::string custom_card =
    scadagent::parseVendor(".model CUSTOMD D(Is=2e-14 N=1)").at("definition").get<std::string>();
  const Json custom =
    scadagent::importSpice(".title custom\n" + custom_card + "\nD1 IN 0 CUSTOMD\n.op\n.end\n");
  assert(custom.at("components").at(0).at("modelCard") == custom_card);
  roundTrip(scadagent::netlist(custom));

  rejects(makeCircuit(source({{"phase", 90.0}})));
  rejects(makeCircuit(source({{"ac", -1.0}})));
  rejects(makeCircuit(source({{"value", 1e13}})));
  rejects(makeCircuit(Json{{"name", "R1"},
                           {"type", "R"},
                           {"a", "IN"},
                           {"b", "0"},
                           {"value", 1000.0},
                           {"waveform",
                            {{"type", "pulse"},
                             {"low", 0.0},
                             {"high", 1.0},
                             {"delay", 0.0},
                             {"rise", 0.0},
                             {"fall", 0.0},
                             {"width", 1.0},
                             {"period", 2.0}}}}));
  rejects(makeCircuit(source({{"waveform",
                               {{"type", "pulse"},
                                {"low", 0.0},
                                {"high", 1.0},
                                {"delay", 0.0},
                                {"rise", 2.0},
                                {"fall", 2.0},
                                {"width", 2.0},
                                {"period", 5.0}}}})));
  rejects(makeCircuit(
    source(),
    {{"sweep",
      {{"type", "ac"}, {"scale", "dec"}, {"points", 10001}, {"start", 1.0}, {"stop", 100.0}}}}));
  rejects(makeCircuit(
    source(),
    {{"sweep", {{"type", "ac"}, {"scale", "log"}, {"points", 10}, {"start", 1.0}, {"stop", 10.0}}}}));
  rejects(makeCircuit(
    source(),
    {{"sweep", {{"type", "dc"}, {"source", "R1"}, {"start", 0.0}, {"stop", 5.0}, {"step", 1.0}}}}));
  rejects(makeCircuit(
    source(),
    {{"sweep", {{"type", "dc"}, {"source", "V1"}, {"start", 0.0}, {"stop", 5.0}, {"step", -1.0}}}}));
  rejects(makeCircuit(
    source(),
    {{"step", 0.1},
     {"steps", 2},
     {"sweep", {{"type", "ac"}, {"scale", "lin"}, {"points", 2}, {"start", 1.0}, {"stop", 2.0}}}}));
  rejects(makeCircuit(source({{"waveform",
                               {{"type", "sin"},
                                {"offset", 0.0},
                                {"amplitude", 1.0},
                                {"frequency", 0.0},
                                {"delay", 0.0},
                                {"damping", 0.0},
                                {"phase", 0.0}}}})));
  return 0;
}
