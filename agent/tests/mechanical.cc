#include "../mechanical/mechanical.h"
#include "../eda/project.h"
#include "agent.h"

#include <algorithm>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok, const char *message)
{
  if (!ok) throw std::runtime_error(message);
}

scadagent::Json dividerProject()
{
  using scadagent::Json;
  const Json design{
    {"sheets", Json::array({{{"id", "main"}}})},
    {"parts",
     Json::array({{{"id", "r1"}, {"sheet", "main"}, {"name", "R1"}, {"type", "R"}, {"value", 1000}},
                  {{"id", "r2"}, {"sheet", "main"}, {"name", "R2"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({{{"id", "n1"}, {"sheet", "main"}, {"name", "N1"}},
                               {{"id", "n2"}, {"sheet", "main"}, {"name", "N2"}},
                               {{"id", "gnd"}, {"sheet", "main"}, {"name", "0"}}})},
    {"wires",
     Json::array({{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:r1.1"}, {"to", "junction:n1"}},
                  {{"id", "w2"}, {"sheet", "main"}, {"from", "pin:r1.2"}, {"to", "junction:gnd"}},
                  {{"id", "w3"}, {"sheet", "main"}, {"from", "pin:r2.1"}, {"to", "junction:n2"}},
                  {{"id", "w4"}, {"sheet", "main"}, {"from", "pin:r2.2"}, {"to", "junction:gnd"}}})},
    {"board",
     {{"width", 30},
      {"height", 20},
      {"thickness", 1.6},
      {"layers", 2},
      {"placements",
       Json::array({{{"id", "p1"}, {"part", "r1"}, {"footprint", "AXIAL_10"}, {"x", 10}, {"y", 10}},
                    {{"id", "p2"},
                     {"part", "r2"},
                     {"footprint", "AXIAL_10"},
                     {"x", 10},
                     {"y", 10},
                     {"rotation", 90}}})},
      {"vias",
       Json::array(
         {{{"id", "via1"}, {"net", "N1"}, {"diameter", 1.8}, {"drill", 1.0}, {"x", 10}, {"y", 10}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "mech"}, {"design", design}})
    .at("project");
}

bool hasType(const scadagent::Json& values, const std::string& type)
{
  return std::ranges::any_of(values, [&](const auto& item) { return item.value("type", "") == type; });
}
}  // namespace

int main()
{
  try {
    const auto status = scadagent::eda::mechanical({{"action", "status"}});
    require(status.contains("available") && status.at("available").is_boolean(),
            "status must report availability");
    require(status.contains("valid") && status.at("valid").is_boolean(),
            "status must report valid state");
    const auto project = dividerProject();
    const auto result = scadagent::eda::mechanical({{"project", project}});
    if (!status.at("available").get<bool>()) {
      require(result.contains("valid") && !result.at("valid").get<bool>(),
              "missing backend must not report a valid check");
      require(!result.at("available").get<bool>(), "missing backend must be explicit");
    } else {
      require(hasType(result.at("violations"), "component_interference"),
              "rotated overlapping bodies must be reported");
      require(hasType(result.at("violations"), "drill_component_interference"),
              "via drill keepout must be checked against bodies");
      const auto stepped = scadagent::eda::mechanical({{"project", project}, {"stepRoundtrip", true}});
      require(stepped.at("step").is_string() && stepped.at("step").get_ref<const std::string&>().find(
                                                  "ISO-10303-21") != std::string::npos,
              "STEP roundtrip must return actual STEP text");
      require(stepped.at("step_roundtrip").at("imported_valid").get<bool>(),
              "STEP import must preserve a valid solid model");
      require(stepped.at("step_roundtrip").at("solid_count").get<int>() >= 3,
              "STEP import must retain board and component solids");
    }
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
