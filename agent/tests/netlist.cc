#include "agent.h"
#include <cstddef>
#include "../spice/spice.h"

#include <cassert>
#include <exception>
#include <string>
#include <utility>

namespace {
using scadagent::Json;

Json resistor(std::string name, std::string a, std::string b)
{
  return {{"name", std::move(name)},
          {"type", "R"},
          {"a", std::move(a)},
          {"b", std::move(b)},
          {"value", 1000.0}};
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
}  // namespace

int main()
{
  using scadagent::Json;
  const Json dc = scadagent::netlist(
    {{"components",
      Json::array({{{"name", "V1"}, {"type", "V"}, {"a", "vin"}, {"b", "0"}, {"value", 1.0}},
                   resistor("R1", "vin", "out"),
                   {{"name", "C1"}, {"type", "C"}, {"a", "out"}, {"b", "0"}, {"value", 1e-6}}})}});
  assert(dc.at("analysis") == "op");
  assert(dc.at("nodes") == Json::array({"0", "OUT", "VIN"}));
  assert(dc.at("netlist").get<std::string>() ==
         ".title OpenSCAD circuit\n.option filetype=ascii\nV1 VIN 0 DC 1\nR1 VIN OUT 1000\n"
         "C1 OUT 0 9.9999999999999995E-07\n.op\n.end\n");

  const Json tran = scadagent::netlist(
    {{"components", Json::array({resistor("R1", "IN", "0")})}, {"step", 0.001}, {"steps", 5}});
  assert(tran.at("analysis") == "tran");
  assert(tran.at("netlist").get<std::string>().find(".tran 0.001 0.005 uic\n") != std::string::npos);
  const Json imported = scadagent::netlist({{"components", Json::array({resistor("R1", "IN", "0")})},
                                            {"step", 0.001},
                                            {"steps", 5},
                                            {"uic", false}});
  assert(imported.at("netlist").get<std::string>().find(".tran 0.001 0.005\n") != std::string::npos);
  assert(imported.at("netlist").get<std::string>().find(".tran 0.001 0.005 uic\n") == std::string::npos);

  const Json diodes = scadagent::netlist(
    {{"components",
      Json::array({{{"name", "D1"}, {"type", "D"}, {"a", "A"}, {"b", "0"}, {"model", "diode"}},
                   {{"name", "D2"}, {"type", "D"}, {"a", "B"}, {"b", "0"}, {"model", "DIODE"}}})}});
  const std::string deck = diodes.at("netlist").get<std::string>();
  const std::size_t first_model = deck.find(".model DIODE D(Is=1e-14 N=1)\n");
  assert(first_model != std::string::npos);
  assert(deck.find(".model DIODE D(Is=1e-14 N=1)\n", first_model + 1) == std::string::npos);
  const Json opamp = scadagent::netlist({{"components", Json::array({{{"name", "X1"},
                                                                      {"type", "X"},
                                                                      {"plus", "P"},
                                                                      {"minus", "N"},
                                                                      {"out", "O"},
                                                                      {"model", "opamp"}},
                                                                     resistor("R1", "O", "0")})}});
  assert(opamp.at("netlist").get<std::string>().find(
           ".subckt OPAMP plus minus out\nEGAIN out 0 plus minus 100000\n") != std::string::npos);
  assert(opamp.at("netlist").get<std::string>().find("X1 P N O OPAMP\n") != std::string::npos);

  rejects(Json::array());
  rejects(Json{{"components", Json::array({resistor("R1", "IN", "0")})}, {"uic", true}});
  rejects(Json{{"components", Json::array({resistor("R1", "GND", "0")})}});
  rejects(Json{{"components", Json::array()}});
  rejects(Json{{"components", Json::array({resistor("R1", "A", "B")})}});
  rejects(Json{{"components", Json::array({resistor("R1", "0", "A"), resistor("r1", "B", "0")})}});
  rejects(Json{{"components", Json::array({resistor("R1", "vin", "0"), resistor("R2", "VIN", "0")})}});
  rejects(Json{
    {"components",
     Json::array({{{"name", "DIODE"}, {"type", "D"}, {"a", "IN"}, {"b", "0"}, {"model", "DIODE"}}})}});
  rejects(Json{{"components", Json::array({resistor("bad;id", "IN", "0")})}});
  rejects(Json{{"components", Json::array({resistor("R1", "IN", "0")})}, {"step", 0.1}});
  rejects(Json{{"components", Json::array({resistor("R1", "IN", "0")})}, {"steps", 1}});
  rejects(Json{{"components", Json::array({resistor("R1", "IN", "0")})}, {"step", -0.1}, {"steps", 2}});
  rejects(
    Json{{"components", Json::array({resistor("R1", "IN", "0")})}, {"step", 0.1}, {"steps", 100001}});
  rejects(Json{
    {"components", Json::array({resistor("R1", "IN", "0")})}, {"step", 0.1}, {"steps", 1}, {"uic", 1}});

  Json too_many = Json::array();
  for (std::size_t i = 0; i < 2049; ++i)
    too_many.push_back(resistor("R" + std::to_string(i), "N" + std::to_string(i), "0"));
  rejects(Json{{"components", std::move(too_many)}});
  Json too_many_nodes = Json::array();
  for (std::size_t i = 0; i < 257; ++i)
    too_many_nodes.push_back(resistor("R" + std::to_string(i), i == 0 ? "0" : "N" + std::to_string(i),
                                      "N" + std::to_string(i + 257)));
  rejects(Json{{"components", std::move(too_many_nodes)}});
  return 0;
}
