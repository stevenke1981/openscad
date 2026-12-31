#include "agent.h"
#include "powerboard/powerboard.h"
#include <cassert>
#include <cmath>
#include <stdexcept>
#include <string>
int main()
{
  using scadagent::Json;
  using scadagent::eda::powerboard;
  const auto d = powerboard({{"fabrication", true}});
  assert(d.at("valid") == true && d.at("board").at("layers") == 4);
  assert(d.at("mounts").size() == 4 && d.at("board").at("pads").size() == 24);
  assert(d.at("routing").at("unrouted") == 0 && d.at("routing").at("drc") == true);
  assert(d.at("board").at("traces").size() == 14);
  assert(d.at("board").at("traces")[0].at("points").size() <= 3);
  for (const auto& t : d.at("board").at("traces"))
    assert(t.at("layer") == (t.at("net") == "GND" ? 4 : 1));
  for (const auto& net : d.at("routing").at("nets")) assert(net.at("components") == 1);
  const auto& fab = d.at("manufacturing");
  assert(fab.at("files").size() == 10 && fab.at("drills") == 24);
  assert(fab.at("planes")[0].at("thermals") == 7 && fab.at("planes")[1].at("thermals") == 5);
  assert(fab.at("files").at("In1_GND.gbr").get<std::string>().contains("G36*"));
  assert(fab.at("files").at("In2_3V3.gbr").get<std::string>().contains("G36*"));
  const auto& p = d.at("power");
  assert(std::abs(p.at("outputV").get<double>() - 3.29229) < .0001);
  assert(std::abs(p.at("ledMa").get<double>() - 1.39229) < .0001);
  assert(p.at("residuals").at("maxKcl") < 1e-9);
  const auto standby = powerboard({{"loadMa", 0}, {"ledOhm", 2200}, {"inputV", 4.75}});
  assert(standby.at("power").at("ledMa") < .7 && standby.at("power").at("outputV") > p.at("outputV"));
  const auto blocked = powerboard({{"lidHeightMm", 7}, {"requireOcct", true}, {"fabrication", true}});
  assert(blocked.at("valid") == false && !blocked.at("manufacturing").contains("files"));
  if (d.at("caseFit").at("checksPerformed") == true) {
    assert(d.at("caseFit").at("holes") == 28 && d.at("caseFit").at("valid") == true);
    assert(!blocked.at("caseFit").at("conflicts").empty());
  } else assert(d.at("caseFit").at("valid") == false);
  for (const Json& bad : Json::array(
         {{{"inputV", 9}}, {{"loadMa", 81}}, {{"ledOhm", 0}}, {{"requireOcct", 1}}, {{"badKey", 1}}})) {
    try {
      (void)powerboard(bad);
      assert(false);
    } catch (const std::invalid_argument& error) {
      assert(*error.what());
    }
  }
}
