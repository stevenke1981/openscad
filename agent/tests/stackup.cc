#include "../eda/project.h"
#include "../stackup/stackup.h"
#include "agent.h"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char *message)
{
  if (!condition) throw std::runtime_error(message);
}

scadagent::Json projectFile()
{
  using scadagent::Json;
  const Json design{
    {"sheets", Json::array({{{"id", "main"}}})},
    {"parts",
     Json::array({{{"id", "r1"}, {"sheet", "main"}, {"name", "R1"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({{{"id", "n1"}, {"sheet", "main"}, {"name", "sense"}},
                               {{"id", "gnd"}, {"sheet", "main"}, {"name", "0"}}})},
    {"wires",
     Json::array({{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:r1.1"}, {"to", "junction:n1"}},
                  {{"id", "w2"}, {"sheet", "main"}, {"from", "pin:r1.2"}, {"to", "junction:gnd"}}})},
    {"board",
     {{"width", 40},
      {"height", 30},
      {"layers", 2},
      {"placements", Json::array({{{"id", "p1"},
                                   {"part", "r1"},
                                   {"footprint", "CHIP_0805"},
                                   {"x", 10},
                                   {"y", 10},
                                   {"rotation", 90}}})},
      {"vias", Json::array({{{"id", "v1"},
                             {"net", "sense"},
                             {"x", 20},
                             {"y", 20},
                             {"diameter", 1.0},
                             {"drill", 0.4}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "stackup-test"}, {"design", design}})
    .at("project");
}

scadagent::Json layers()
{
  using scadagent::Json;
  return Json::array(
    {{{"name", "bottom-mask"}, {"kind", "soldermask"}, {"material", "LPI"}, {"thicknessMm", 0.01}},
     {{"name", "L2"}, {"kind", "copper"}, {"material", "copper"}, {"thicknessMm", 0.035}},
     {{"name", "core"}, {"kind", "dielectric"}, {"material", "FR4"}, {"thicknessMm", 0.8}},
     {{"name", "prepreg"}, {"kind", "dielectric"}, {"material", "FR4"}, {"thicknessMm", 0.8}},
     {{"name", "L1"}, {"kind", "copper"}, {"material", "copper"}, {"thicknessMm", 0.035}},
     {{"name", "top-mask"}, {"kind", "soldermask"}, {"material", "LPI"}, {"thicknessMm", 0.01}}});
}
}  // namespace

int main()
{
  try {
    const auto project = projectFile();
    const auto request = scadagent::Json{{"action", "step"}, {"project", project}, {"layers", layers()}};
    const auto built = scadagent::eda::stackup(request);
    if (!built.at("backendAvailable").get<bool>()) {
      require(!built.at("available").get<bool>() && !built.at("valid").get<bool>() &&
                !built.at("checksPerformed").get<bool>() && !built.contains("step"),
              "backend-off stackup must not claim exported geometry");
      return EXIT_SUCCESS;
    }
    require(built.at("valid").get<bool>() && built.contains("step"),
            "nominal stackup and package solids must pass STEP roundtrip");
    require(built.at("layers").size() == 6 && built.at("copperLayerCount") == 2,
            "arbitrary stack sequence and copper index must be preserved");
    require(std::abs(built.at("boardThicknessMm").get<double>() - 1.69) < 1e-9,
            "board thickness must sum all requested material layers");
    require(built.at("drillCount").get<int>() == 1 && built.at("componentCount").get<int>() == 1,
            "via drill and precision package must be included");

    const auto colliding = scadagent::eda::stackup({{"action", "inspect"},
                                                    {"project", project},
                                                    {"layers", layers()},
                                                    {"housingStep", built.at("step")}});
    require(!colliding.at("valid").get<bool>() && !colliding.contains("step") &&
              !colliding.at("interferences").empty(),
            "housing STEP overlapping board must report common-volume interference");
    const auto remote =
      scadagent::eda::stackup({{"action", "step"},
                               {"project", project},
                               {"layers", layers()},
                               {"housingStep", built.at("step")},
                               {"housingTransform", {{"x", 100}, {"y", 0}, {"z", 0}}}});
    require(remote.at("valid").get<bool>() && remote.at("step").is_string(),
            "translated housing STEP should form a valid non-overlapping assembly");
    bool badCopperCount = false;
    try {
      (void)scadagent::eda::stackup({{"project", project}, {"layers", scadagent::Json::array()}});
    } catch (const std::invalid_argument&) {
      badCopperCount = true;
    }
    require(badCopperCount, "empty/incorrect physical layer sequences must be rejected");
    bool malformedHousing = false;
    try {
      (void)scadagent::eda::stackup(
        {{"project", project}, {"layers", layers()}, {"housingStep", "not STEP"}});
    } catch (const std::invalid_argument&) {
      malformedHousing = true;
    }
    require(malformedHousing, "malformed inline housing STEP must be rejected");
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
