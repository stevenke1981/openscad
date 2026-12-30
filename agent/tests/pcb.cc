#include "agent.h"

#include <cassert>
#include <stdexcept>
#include <string>

int main()
{
  const scadagent::Json good = {
    {"width", 30},
    {"height", 20},
    {"clearance", 0.5},
    {"pads", scadagent::Json::array(
               {{{"name", "A"}, {"net", "VIN"}, {"x", 3}, {"y", 10}, {"diameter", 2}, {"drill", 0.8}},
                {{"name", "B"}, {"net", "VIN"}, {"x", 10}, {"y", 10}, {"diameter", 2}},
                {{"name", "C"}, {"net", "GND"}, {"x", 25}, {"y", 10}, {"diameter", 2}}})},
    {"traces",
     scadagent::Json::array({{{"net", "VIN"}, {"width", 0.6}, {"points", {{3, 10}, {10, 10}}}}})}};
  const auto result = scadagent::pcb(good);
  assert(result.at("valid").get<bool>());
  const std::string scad = result.at("scad").get<std::string>();
  assert(scad.find("linear_extrude") != std::string::npos);
  assert(scad.find("cylinder(h=board_thickness+copper_thickness+0.2,d=0.800000)") != std::string::npos);

  auto clearance = good;
  clearance["pads"][2]["x"] = 11.4;
  const auto clearance_result = scadagent::pcb(clearance);
  assert(!clearance_result.at("valid").get<bool>());
  bool found_clearance = false;
  for (const auto& violation : clearance_result.at("violations"))
    found_clearance |= violation.at("type") == "clearance";
  assert(found_clearance);

  auto disconnected = good;
  disconnected["pads"][1]["x"] = 15;
  const auto disconnected_result = scadagent::pcb(disconnected);
  bool found_disconnected = false;
  for (const auto& violation : disconnected_result.at("violations"))
    found_disconnected |= violation.at("type") == "disconnected_net";
  assert(found_disconnected);

  auto outside = good;
  outside["pads"][2]["x"] = 29.5;
  bool found_bounds = false;
  const auto outside_result = scadagent::pcb(outside);
  for (const auto& violation : outside_result.at("violations"))
    found_bounds |= violation.at("type") == "out_of_bounds";
  assert(found_bounds);

  auto touching_with_zero_clearance = good;
  touching_with_zero_clearance["clearance"] = 0;
  touching_with_zero_clearance["pads"][2]["x"] = 5;
  bool found_touching = false;
  const auto touching_result = scadagent::pcb(touching_with_zero_clearance);
  for (const auto& violation : touching_result.at("violations"))
    found_touching |= violation.at("type") == "clearance";
  assert(found_touching);

  auto overloaded = good;
  overloaded["pads"] = scadagent::Json::array();
  overloaded["traces"] = scadagent::Json::array();
  for (int i = 0; i < 8; ++i) {
    scadagent::Json points = scadagent::Json::array();
    for (int j = 0; j < 2049; ++j) points.push_back({j % 30, i});
    overloaded["traces"].push_back(
      {{"net", "N" + std::to_string(i)}, {"width", 0.1}, {"points", points}});
  }
  bool rejected_overload = false;
  try {
    (void)scadagent::pcb(overloaded);
  } catch (const std::invalid_argument&) {
    rejected_overload = true;
  }
  assert(rejected_overload);

  auto malformed = good;
  malformed["traces"][0]["points"] = scadagent::Json::array({{0, 0}});
  bool rejected = false;
  try {
    (void)scadagent::pcb(malformed);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  assert(rejected);
}
