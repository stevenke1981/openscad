#include "agent.h"
#include "rules/rules.h"
#include <cassert>

int main()
{
  using scadagent::erc;
  using scadagent::Json;
  const auto circuit = Json::parse(R"({"components":[{"type":"V","name":"V1","a":"in","b":"0","value":5},
    {"type":"R","name":"R1","a":"in","b":"0","value":1000}]})");
  assert(erc(circuit).at("valid") == true);
  auto broken = circuit;
  auto& parts = broken["components"];
  parts[1]["type"] = "V";
  assert(erc(broken).at("violations")[0].at("type") == "conflicting_sources");
  parts[1]["value"] = 5;
  assert(erc(broken).at("violations")[0].at("type") == "ideal_source_loop");
  parts[1]["a"] = "out";
  parts[1]["b"] = "floating";
  assert(erc(broken).at("violations").size() == 2);
  parts[1]["type"] = "C";
  parts[1]["b"] = "0";
  assert(erc(broken).at("warnings").size() == 3);
  parts[1]["a"] = "IN";
  assert(erc(broken).at("violations")[0].at("type") == "ambiguous_net");
  parts[1]["a"] = "0";
  assert(erc(broken).at("violations")[0].at("type") == "shorted_terminals");
  parts[1]["name"] = "v1";
  assert(erc(broken).at("violations")[0].at("type") == "duplicate_reference");
  parts[0]["b"] = "bad";
  parts.erase(1);
  assert(erc(broken).at("violations")[0].at("type") == "missing_ground");
}
