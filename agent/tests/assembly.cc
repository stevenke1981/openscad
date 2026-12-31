#include "../assembly/assembly.h"
#include "../eda/project.h"
#include "agent.h"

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

scadagent::Json fixture(double secondX = 25, double viaX = 20,
                        const std::string& footprint = "CHIP_0805")
{
  using scadagent::Json;
  const Json design{
    {"sheets", Json::array({{{"id", "main"}}})},
    {"parts",
     Json::array({{{"id", "r1"}, {"sheet", "main"}, {"name", "R1"}, {"type", "R"}, {"value", 1000}},
                  {{"id", "r2"}, {"sheet", "main"}, {"name", "R2"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({{{"id", "n1"}, {"sheet", "main"}, {"name", "n1"}},
                               {{"id", "gnd"}, {"sheet", "main"}, {"name", "0"}}})},
    {"wires",
     Json::array({{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:r1.1"}, {"to", "junction:n1"}},
                  {{"id", "w2"}, {"sheet", "main"}, {"from", "pin:r1.2"}, {"to", "junction:gnd"}},
                  {{"id", "w3"}, {"sheet", "main"}, {"from", "pin:r2.1"}, {"to", "junction:n1"}},
                  {{"id", "w4"}, {"sheet", "main"}, {"from", "pin:r2.2"}, {"to", "junction:gnd"}}})},
    {"board",
     {{"width", 40},
      {"height", 30},
      {"thickness", 1.6},
      {"placements",
       Json::array(
         {{{"id", "p1"}, {"part", "r1"}, {"footprint", "CHIP_0805"}, {"x", 10}, {"y", 10}},
          {{"id", "p2"}, {"part", "r2"}, {"footprint", footprint}, {"x", secondX}, {"y", 10}}})},
      {"vias",
       Json::array({{{"id", "v1"}, {"x", viaX}, {"y", 20}, {"diameter", 0.8}, {"drill", 0.35}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "assembly-test"}, {"design", design}})
    .at("project");
}

bool hasType(const scadagent::Json& array, const std::string& type)
{
  for (const auto& item : array)
    if (item.value("type", "") == type) return true;
  return false;
}
}  // namespace

int main()
{
  try {
    const auto project = fixture();
    const auto inspected = scadagent::eda::assembly({{"action", "inspect"}, {"project", project}});
    require(inspected.at("placements").size() == 2, "every board placement must be resolved");
    require(inspected.at("placements").at(0).at("packageId") == "CHIP0805_RC0805FR_07100KL",
            "compatible precise package must be selected by default");
    if (inspected.at("backendAvailable").get<bool>()) {
      require(
        inspected.at("backendAvailable").get<bool>() && inspected.at("checksPerformed").get<bool>(),
        "OCCT inspection must perform geometric checks");
      require(inspected.at("valid").get<bool>(), "separated assembly with via must be valid");
      const auto nameMapped =
        scadagent::eda::assembly({{"action", "inspect"},
                                  {"project", project},
                                  {"packages", {{"R1", "CHIP0805_RC0805FR_07100KL"}}}});
      require(nameMapped.at("valid").get<bool>(), "package mappings by component name must be accepted");
      const auto ambiguous = scadagent::eda::assembly(
        {{"action", "step"},
         {"project", project},
         {"packages", {{"p1", "CHIP0805_RC0805FR_07100KL"}, {"R1", "TO92_2N3904"}}}});
      require(!ambiguous.at("valid").get<bool>() &&
                hasType(ambiguous.at("violations"), "ambiguous_package_mapping"),
              "conflicting ID and name mappings must be rejected");
      const auto exported = scadagent::eda::assembly({{"action", "step"}, {"project", project}});
      require(exported.at("valid").get<bool>(), "valid assembly must pass STEP roundtrip");
      require(
        exported.at("step").get_ref<const std::string&>().find("ISO-10303-21") != std::string::npos,
        "assembly STEP output must contain a STEP header");
      require(exported.at("stepRoundtrip").at("solid_count").get<int>() >= 3,
              "roundtrip must retain board and all component solids");
      const auto collision = scadagent::eda::assembly({{"action", "step"}, {"project", fixture(10)}});
      require(!collision.at("valid").get<bool>() &&
                hasType(collision.at("conflicts"), "component_interference"),
              "overlapping components must report named interference and reject STEP");
      require(!collision.contains("step"), "invalid assembly must not contain STEP text");
      const auto outside =
        scadagent::eda::assembly({{"action", "inspect"}, {"project", fixture(25, 39.9)}});
      require(
        !outside.at("valid").get<bool>() && hasType(outside.at("violations"), "drill_outside_board"),
        "out-of-board via drill must reject geometry");
      const auto unsupported =
        scadagent::eda::assembly({{"action", "step"}, {"project", fixture(25, 20, "HEADER_2")}});
      require(!unsupported.at("valid").get<bool>() &&
                hasType(unsupported.at("violations"), "unsupported_footprint") &&
                !unsupported.contains("step"),
              "unmodeled placement must be reported and must not produce partial STEP");
    } else {
      require(!inspected.at("available").get<bool>() && !inspected.at("valid").get<bool>() &&
                !inspected.at("checksPerformed").get<bool>(),
              "backend-off inspection must report unavailability without claiming collision freedom");
      const auto step = scadagent::eda::assembly({{"action", "step"}, {"project", project}});
      require(!step.at("available").get<bool>() && !step.at("valid").get<bool>(),
              "backend-off STEP must report unavailable");
    }
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
