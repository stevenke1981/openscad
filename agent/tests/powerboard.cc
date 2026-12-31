#include "agent.h"
#include "powerboard/powerboard.h"
#include "powerboard/revb.h"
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
  const auto b = powerboard({{"revision", "B"}, {"fabrication", true}});
  assert(b.at("valid") == true && b.at("routing").at("unrouted") == 0);
  const auto& m = b.at("manufacturing");
  const auto& files = m.at("files");
  assert(b.at("board").at("thickness") == 1.0 && b.at("board").at("pads").size() == 34);
  assert(b.at("board").at("traces").size() == 26 && m.at("independentCam").at("valid") == true);
  const auto net = [&](const std::string& id) {
    for (const auto& pad : b.at("board").at("pads"))
      if (pad.at("name") == id) return pad.at("net").get<std::string>();
    throw std::runtime_error("missing pad " + id);
  };
  assert(net("J1.A5") == "CC1" && net("J1.B5") == "CC2" && net("R2.1") == "CC1" && net("R3.1") == "CC2");
  assert(net("R2.2") == "GND" && net("R3.2") == "GND" && net("J1.A1") == "GND" &&
         net("J1.A12") == "GND");
  assert(net("J1.A9") == "VBUS" && net("J1.B9") == "VBUS" && net("F1.1") == "VBUS");
  assert(net("F1.2") == "FUSED" && net("D3.1") == "FUSED" && net("D3.2") == "GND");
  assert(net("D2.1") == "FUSED" && net("D2.2") == "VIN" && net("U1.2") == "VIN");
  assert(b.at("protection").at("surgeQualified") == false);
  const auto& t = b.at("transient");
  assert(t.at("stepMinimumV") < t.at("finalV") && t.at("peakV") > t.at("finalV"));
  assert(std::abs(t.at("finalV").get<double>() - b.at("power").at("outputV").get<double>()) < 1e-6);
  assert(std::abs(b.at("thermal").at("steadyJunctionC").get<double>() - 31.291254) < 1e-5);
  const auto idle = powerboard({{"revision", "B"}, {"loadMa", 0}, {"inputV", 4.75}, {"ledOhm", 3300}});
  assert(idle.at("transient").at("finalV") > 3.299);
  const auto hot = powerboard({{"revision", "B"}, {"loadMa", 80}, {"inputV", 5.25}, {"ambientC", 65}});
  assert(hot.at("thermal").at("riseC") > b.at("thermal").at("riseC"));
  if (b.at("caseFit").at("checksPerformed") == true) {
    assert(b.at("caseFit").at("holes") == 38 && b.at("caseFit").at("socketFit").at("residualMm") > 0);
    assert(b.at("caseFit").at("componentPairs").at("count") == 105);
    assert(std::abs(b.at("caseFit").at("componentPairs").at("worstGapMm").get<double>() - .23) < 1e-6);
    const auto tooLow = powerboard({{"revision", "B"}, {"lidHeightMm", 12}, {"fabrication", true}});
    assert(tooLow.at("valid") == false && !tooLow.at("manufacturing").contains("files"));
    const auto stack = powerboard({{"revision", "B"}, {"assemblyToleranceMm", .85}});
    assert(stack.at("valid") == false && stack.at("caseFit").at("worstGapMm") < .2);
    const auto step = powerboard({{"revision", "B"}, {"step", true}});
    assert(step.at("caseFit").at("roundtrip").at("imported") == true);
  } else assert(powerboard({{"revision", "B"}, {"step", true}}).at("valid") == false);
  const auto corrupt = [&](const std::string& name, const std::string& from, const std::string& to) {
    auto changed = files;
    auto& text = changed.at(name).get_ref<std::string&>();
    text.replace(text.find(from), from.size(), to);
    const auto report = scadagent::eda::power::revb::audit(b, m, changed);
    assert(report.at("valid") == false && report.at("file") == name &&
           report.at("reason") != "artwork differs from current design");
  };
  corrupt("F_Cu.gbr", "X8000000Y18000000D03", "X8000100Y18000000D03");
  corrupt("In1_GND.gbr", "O,1.100000X2.100000", "O,1.100000X2.000000");
  corrupt("F_Mask.gbr", "Negative", "Positive");
  corrupt("PTH.drl", "G85", "G84");
  corrupt("NPTH.drl", "C3.2000", "C3.1000");
  auto missing = files;
  missing.erase("Edge.gbr");
  const auto denied = powerboard({{"revision", "B"}, {"auditFiles", missing}, {"fabrication", true}});
  assert(denied.at("valid") == false && !denied.at("manufacturing").contains("files"));
  for (const Json& bad : Json::array({{{"revision", "B"}, {"assemblyToleranceMm", -1}},
                                      {{"revision", "B"}, {"ambientC", 86}},
                                      {{"revision", "C"}},
                                      {{"inputV", 9}},
                                      {{"loadMa", 81}},
                                      {{"ledOhm", 0}},
                                      {{"requireOcct", 1}},
                                      {{"badKey", 1}}})) {
    try {
      (void)powerboard(bad);
      assert(false);
    } catch (const std::invalid_argument& error) {
      assert(*error.what());
    }
  }
}
