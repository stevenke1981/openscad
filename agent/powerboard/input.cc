#include "agent.h"
#include <cstddef>
#include "revb.h"
#include "powerboard.h"

#include <string>
#include <vector>

namespace scadagent::eda::power::revb {
Json populate(double ohms)
{
  auto d = power::populate(ohms);
  d["revision"] = "B";
  auto& board = d.at("board");
  board["width"] = 80;
  board["thickness"] = 1.0;
  board["clearance"] = .19;
  auto& parts = d.at("parts");
  auto& pads = board.at("pads");
  // Retain the Rev A output stage, translating its package and drill origins together.
  parts.erase(parts.begin());
  pads.erase(pads.begin(), pads.begin() + 8);
  const auto shift = [](Json& x) { x = x.get<double>() + 24; };
  for (auto& part : parts) {
    shift(part.at("x"));
    shift(part.at("box")[0]);
    if (part.at("ref") == "TP1") {
      part["x"] = 19;
      part["y"] = 27;
      part["box"][0] = 19;
      part["box"][1] = 27;
    } else
      for (auto& net : part.at("nets"))
        if (net == "VBUS") net = "VIN";
  }
  for (auto& p : pads) {
    shift(p.at("x"));
    if (p.at("name") == "TP1.1") {
      p["x"] = 19;
      p["y"] = 27;
    } else if (p.at("net") == "VBUS") p["net"] = "VIN";
  }
  for (auto& hole : d.at("mounts"))
    if (hole.at("x") > 40) shift(hole.at("x"));

  // Kycon KUSBV67X-TH-CS-6-BTR, drawing A2, top view. The last two
  // stakes bond the shell to ground. slot = [X length, Y length] including end caps.
  const std::vector<std::string> names{"A1", "B9", "A5", "B5", "A9", "A12", "S1", "S2"};
  const std::vector<std::string> nets{"GND", "VBUS", "CC1", "CC2", "VBUS", "GND", "GND", "GND"};
  const double xs[] = {8, 9.2, 10.4, 11.6, 12.8, 14, 6.68, 15.32};
  parts.push_back({{"ref", "J1"},
                   {"value", "KUSBV67X-TH-CS-6-BTR"},
                   {"footprint", "KYCON_6P_VERTICAL"},
                   {"x", 11},
                   {"y", 18},
                   {"rotation", 0},
                   {"box", {11, 18, 11.4, 5.6, 6.85}},
                   {"nets", nets},
                   {"pins", names}});
  for (std::size_t i = 0; i < nets.size(); ++i) {
    const bool stake = i >= 6;
    pads.push_back({{"name", "J1." + names[i]},
                    {"net", nets[i]},
                    {"x", xs[i]},
                    {"y", 18},
                    {"diameter", stake ? 1.1 : 1.0},
                    {"drill", stake ? .6 : .5},
                    {"slot", stake ? Json{.6, 1.6} : Json{.8, .5}},
                    {"landHeight", stake ? 2.1 : 1.0}});
  }
  const auto add = [&](const std::string& ref, const std::string& value, const std::string& footprint,
                       const std::string& a, const std::string& b, double x, double y, double pitch,
                       double hole, double w, double h, double z) {
    const bool vertical = pitch < 0;
    const double dx = vertical ? 0 : pitch, dy = vertical ? pitch : 0;
    const double cx = x + dx / 2, cy = y + dy / 2;
    parts.push_back({{"ref", ref},
                     {"value", value},
                     {"footprint", footprint},
                     {"nets", {a, b}},
                     {"x", cx},
                     {"y", cy},
                     {"rotation", vertical ? 270 : 0},
                     {"box", {cx, cy, w, h, z}}});
    for (int i = 0; i < 2; ++i)
      pads.push_back({{"name", ref + (i ? ".2" : ".1")},
                      {"net", i ? b : a},
                      {"x", x + i * dx},
                      {"y", y + i * dy},
                      {"diameter", hole + .9},
                      {"drill", hole}});
  };
  add("R2", "5100 ohm 1%", "AXIAL_10", "CC1", "GND", 10, 13, -10, .8, 2.6, 6.5, 3);
  add("R3", "5100 ohm 1%", "AXIAL_10", "CC2", "GND", 14, 13, -10, .8, 2.6, 6.5, 3);
  add("F1", "MF-R025", "PPTC_P5.1", "VBUS", "FUSED", 20, 16, 5.1, .9, 7.4, 3.1, 12.7);
  // D2.1 is the anode. D3.1 is the banded cathode of the unidirectional TVS.
  add("D2", "1N5817", "DO41_P10_AK", "FUSED", "VIN", 29, 16, 10, 1.1, 5.2, 2.8, 3.3);
  add("D3", "P6KE6.8A", "DO15_P12_KA", "FUSED", "GND", 25.1, 23, 12, 1.1, 7.6, 3.6, 4);
  return d;
}
}  // namespace scadagent::eda::power::revb
