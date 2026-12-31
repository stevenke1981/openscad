#include "../eda/enclosure.h"

#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {
void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}
}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::enclosure;
  const Json board{
    {"width", 40.0},
    {"height", 30.0},
    {"thickness", 1.6},
    {"clearance", 0.2},
    {"placements",
     Json::array({
       Json{{"name", "Q1"}, {"footprint", "TO_92"}, {"x", 10.0}, {"y", 10.0}},
       Json{{"name", "J1"}, {"footprint", "DIP_8"}, {"x", 25.0}, {"y", 15.0}, {"rotation", 90}},
     })},
    {"holes", Json::array({Json{{"x", 5.0}, {"y", 5.0}, {"diameter", 3.2}}})}};

  const Json result = enclosure(Json{{"board", board}, {"housing", Json::object()}});
  require(result["valid"] == true, "derived enclosure should fit");
  require(std::abs(result["constraint_preview"]["max_component_body_z"].get<double>() - 6.44) < 1e-9,
          "TO-92 controls body height");
  require(result["board_offset"]["z"] == 5.0, "board sits on base plus standoff");
  require(std::abs(result["constraint_preview"]["minimum_outer"]["depth"].get<double>() - 17.04) < 1e-9,
          "depth accounts for tallest body");
  require(std::abs(result["constraint_preview"]["max_board"]["width"].get<double>() - 40.0) < 1e-9 &&
            std::abs(result["constraint_preview"]["max_board"]["height"].get<double>() - 30.0) < 1e-9 &&
            std::abs(result["constraint_preview"]["max_board"]["thickness"].get<double>() - 1.6) < 1e-9,
          "maximum board preview dimensions");
  require(result["scad"].get<std::string>().find("_agent_case_tray") != std::string::npos,
          "case preview SCAD");
  require(result["scad"].get<std::string>().find("assert(case_depth") != std::string::npos &&
            result["scad"].get<std::string>().find("max_board_width") != std::string::npos,
          "parametric SCAD constraints");
  require(result["constraint_preview"]["placements"].size() == 2, "placement preview count");

  const Json conflict = enclosure(
    Json{{"board", board}, {"housing", Json{{"width", 42.0}, {"height", 40.0}, {"depth", 10.0}}}});
  require(conflict["valid"] == false, "undersized housing must be reported");
  bool width_conflict = false, depth_conflict = false;
  for (const auto& item : conflict["violations"]) {
    width_conflict = width_conflict || item.value("type", "") == "housing_width_too_small";
    depth_conflict = depth_conflict || item.value("type", "") == "housing_z_too_small";
  }
  require(width_conflict && depth_conflict, "explicit dimension conflicts");

  const Json outside = enclosure(Json{
    {"board", Json{{"width", 10.0},
                   {"height", 10.0},
                   {"placements", Json::array({Json{
                                    {"name", "QX"}, {"footprint", "TO_92"}, {"x", 1.0}, {"y", 1.0}}})}}},
    {"housing", Json::object()}});
  require(outside["valid"] == false, "out-of-board component must be reported");
  bool component_conflict = false;
  for (const auto& item : outside["violations"])
    component_conflict = component_conflict || item.value("type", "") == "component_outside_board";
  require(component_conflict, "placement constraint report");

  const Json assembled = enclosure(
    Json{{"board", Json{{"width", 20.0},
                        {"height", 20.0},
                        {"bom", Json::array({Json{
                                  {"name", "R1"}, {"footprint", "CHIP_0805"}, {"x", 10}, {"y", 10}}})}}},
         {"housing", Json{{"width", 26.0}, {"height", 26.0}}}});
  require(assembled["valid"] == true, "legacy BOM placements accepted");

  bool bad_footprint = false;
  try {
    enclosure(Json{
      {"board", Json{{"width", 10},
                     {"height", 10},
                     {"placements",
                      Json::array({Json{{"name", "X"}, {"footprint", "NOPE"}, {"x", 5}, {"y", 5}}})}}},
      {"housing", Json::object()}});
  } catch (const std::invalid_argument& error) {
    bad_footprint = std::string(error.what()).find("unknown footprint") != std::string::npos;
  }
  require(bad_footprint, "unknown footprint rejected");
  std::cout << "enclosure tests passed\n";
  return 0;
}
