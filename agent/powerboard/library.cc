#include "agent.h"
#include <cstddef>
#include "powerboard.h"
#include "catalog/catalog.h"
#include "footprints/footprints.h"

#include <cmath>
#include <format>
#include <stdexcept>
#include <string>
#include <vector>

namespace scadagent::eda::power {
Json populate(double ledOhm)
{
  // Coordinates are from the lower left in top view. Pin order is physical,
  // including the six intentionally isolated signals on the Adafruit module.
  Json pads = Json::array(), parts = Json::array(), holes = Json::array();
  const auto add = [&](const std::string& ref, const std::string& value, const std::string& package,
                       double x, double y, double pitch, int rotation, double drill, double diameter,
                       const std::vector<std::string>& nets, double w, double h, double z,
                       double offsetX = 0.) {
    const auto count = nets.size();
    const double dx = rotation == 0 ? pitch : 0., dy = rotation == 90    ? pitch
                                                       : rotation == 270 ? -pitch
                                                                         : 0.;
    const auto mm = [](double q) { return std::round(q * 1e6) / 1e6; };
    const double cx = mm(x + dx * (count - 1) / 2), cy = mm(y + dy * (count - 1) / 2);
    for (std::size_t i = 0; i < count; ++i)
      pads.push_back({{"name", std::format("{}.{}", ref, i + 1)},
                      {"x", mm(x + dx * i)},
                      {"y", mm(y + dy * i)},
                      {"net", nets[i]},
                      {"diameter", diameter},
                      {"drill", drill}});
    parts.push_back({{"ref", ref},
                     {"value", value},
                     {"footprint", package},
                     {"nets", nets},
                     {"x", cx},
                     {"y", cy},
                     {"rotation", rotation},
                     {"box", {cx + offsetX, cy, w, h, z}}});
  };
  const auto entry = catalog({{"action", "search"}, {"query", "resistor_1k"}}).at("components").at(0);
  if (entry.at("id") != "resistor_1k")
    throw std::runtime_error("Missing axial resistor library reference");
  const auto axial = footprints({{"id", entry.at("footprint")}}).at("footprints").at(0);
  const auto header = footprints({{"id", "HEADER_2"}}).at("footprints").at(0);
  const auto pitch = [](const Json& f) {
    return f.at("pins")[1].at("x").get<double>() - f.at("pins")[0].at("x").get<double>();
  };
  add("J1", "Adafruit 4090 + 1x8 male header P2.54", "USB_C_4090_1x08", 10.5, 9.11, pitch(header), 90,
      header.at("drill"), header.at("pad_diameter"),
      {"NC1", "NC2", "NC3", "NC4", "NC5", "NC6", "VBUS", "GND"}, 14.2, 20.4, 8.0, -4.5);
  // TO-92 leads formed to 2.54 mm pitch, flat face towards the bottom edge.
  add("U1", "MCP1700-3302E/TO", "TO92_FORMED_P2.54", 20.92, 18, 2.54, 0, .9, 1.8, {"GND", "VBUS", "V33"},
      5.4, 4.4, 8.0);
  add("C1", "2.2 uF X7R 16V", "RADIAL_P2.54", 20.92, 23, 2.54, 0, .9, 1.8, {"GND", "VBUS"}, 4.5, 2.6, 6);
  add("C2", "2.2 uF X7R 16V", "RADIAL_P2.54", 26, 23, 2.54, 0, .9, 1.8, {"V33", "GND"}, 4.5, 2.6, 6);
  add("J2", "3V3 output", "HEADER_2", 49, 19.27, pitch(header), 270, header.at("drill"),
      header.at("pad_diameter"), {"V33", "GND"}, 2.54, 5.08, 10);
  add("R1", std::format("{} ohm", ledOhm), axial.at("id"), 31, 11, pitch(axial), 0, axial.at("drill"),
      axial.at("pad_diameter"), {"V33", "LED"}, 6.5, 2.6, 3);
  parts.back()["ohms"] = ledOhm;
  add("D1", "Red LED 3 mm", "LED_P2.54_AK", 41, 14.5, 2.54, 90, .9, 1.8, {"LED", "GND"}, 4, 4, 6);
  add("TP1", "5V", "PROBE_PTH", 17, 28, 0, 0, 1, 2.4, {"VBUS"}, 2.4, 2.4, .05);
  add("TP2", "3V3", "PROBE_PTH", 27, 28, 0, 0, 1, 2.4, {"V33"}, 2.4, 2.4, .05);
  add("TP3", "GND", "PROBE_PTH", 37, 28, 0, 0, 1, 2.4, {"GND"}, 2.4, 2.4, .05);
  for (double x : {4., 52.})
    for (double y : {4., 32.})
      holes.push_back({{"x", x}, {"y", y}, {"drill", 3.2}, {"keepoutRadius", 3.5}});
  return {{"parts", parts},
          {"mounts", holes},
          {"board",
           {{"width", 56},
            {"height", 36},
            {"layers", 4},
            {"thickness", 1.6},
            {"clearance", .22},
            {"pads", pads},
            {"traces", Json::array()},
            {"vias", Json::array()}}}};
}
}  // namespace scadagent::eda::power
