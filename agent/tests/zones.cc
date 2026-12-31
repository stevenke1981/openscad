#include "zones/zones.h"
#include <cassert>
#include <cmath>
#include <stdexcept>
#include <string>
#include "agent.h"
int main()
{
  using scadagent::Json;
  using scadagent::eda::zones;
  auto a = Json::parse(
    R"({"board":{"width":10,"height":10,"layers":2},"net":"GND","layer":1,"points":[[0,0],[10,0],[10,10],[0,10]],"keepouts":[[[4.9,0],[5.1,0],[5.1,10],[4.9,10]]]})");
  auto r = zones(a);
  assert(r.at("valid") == true && r.at("islandCount") == 2 &&
         std::abs(r.at("areaMm2").get<double>() - 98) < 1e-8);
  assert(r.at("gerber").get<std::string>().ends_with("G37*\nM02*\n"));
  a["removeIslands"] = true;
  assert(!zones(a).contains("gerber"));
  a["board"]["pads"] = Json::parse(R"([{"name":"A","x":2,"y":2,"net":"GND","diameter":1}])");
  r = zones(a);
  assert(r.at("thermalCount") == 1 && r.at("removedCount") == 1 && r.at("areaMm2") < 49 &&
         r.at("areaMm2") > 46);
  a["thermalGap"] = 0;
  assert(std::abs(zones(a).at("areaMm2").get<double>() - 49) < 1e-8);
  a["keepouts"] = Json::parse("[[[0,4.9],[10,4.9],[10,5.1],[0,5.1]]]");
  r = zones(a);
  assert(r.at("removedCount") == 1 && std::abs(r.at("areaMm2").get<double>() - 49) < 1e-8);
  a["keepouts"] = Json::parse("[[[4,4],[4,6],[6,6],[6,4]]]");
  assert(zones(a).at("areaMm2") == 96);
  a["points"] = Json::parse("[[0,0],[8,8],[0,8],[8,0]]");
  try {
    (void)zones(a);
  } catch (const std::invalid_argument&) {
    return 0;
  }
  return 1;
}
