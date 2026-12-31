#include "planes/planes.h"
#include <cassert>
#include <stdexcept>
#include <string>
#include <utility>
#include "agent.h"
int main()
{
  using scadagent::Json;
  using scadagent::eda::planes;
  auto a = Json::parse(
    R"({"board":{"width":10,"height":10,"layers":4,"pads":[{"name":"P","net":"GND","x":2,"y":4,"layer":1,"diameter":1}],"vias":[{"id":"v1","net":"GND","x":6,"y":4,"fromLayer":1,"toLayer":2,"diameter":0.6,"drill":0.3,"kind":"blind"}]},"layer":1,"zones":[{"id":"L1","layer":1,"net":"GND","points":[[0,0],[10,0],[10,10],[0,10]],"thermalGap":0},{"id":"L2","layer":2,"net":"GND","points":[[0,0],[10,0],[10,10],[0,10]],"thermalGap":0},{"id":"L3","layer":3,"net":"GND","points":[[0,0],[10,0],[10,10],[0,10]],"thermalGap":0}]})");
  const auto result = planes(a);
  assert(result.at("removedCount") == 1 && result.at("areaMm2") == 200);
  assert(result.at("fills").at(1).at("areaMm2") == 100);
  assert(result.at("fills").at(2).at("areaMm2") == 0);
  assert(result.at("gerber").get<std::string>().ends_with("G37*\nM02*\n"));
  auto orphan = a;
  orphan["board"].erase("pads");
  assert(planes(orphan).at("areaMm2") == 0);
  a["board"].erase("vias");
  assert(planes(a).at("areaMm2") == 100);
  a["board"].erase("pads");
  auto& zones = a["zones"];
  zones.erase(2);
  zones[1]["layer"] = 1;
  zones[1]["net"] = "PWR";
  zones[1]["points"] = {{6, 0}, {10, 0}, {10, 10}, {6, 10}};
  zones[1]["priority"] = 2;
  for (auto& spec : zones) {
    spec["clearance"] = 0;
    spec["removeIslands"] = false;
  }
  const auto priority = planes(a);
  assert(priority.at("areaMm2") == 100 && priority.at("fills").at(0).at("areaMm2") == 40);
  std::swap(zones[0], zones[1]);
  assert(planes(a) == priority);
  zones[0]["clearance"] = 0.3;
  assert(planes(a).at("areaMm2") < 100);
  zones[1]["id"] = zones[0]["id"];
  try {
    (void)planes(a);
  } catch (const std::invalid_argument&) {
    return 0;
  }
  return 1;
}
