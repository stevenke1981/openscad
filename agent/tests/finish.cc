#include "agent.h"
#include "../finish/finish.h"
#include "../eda/project.h"

#include <cstdlib>
#include <algorithm>
#include <exception>
#include <iostream>
#include <numbers>
#include <cmath>
#include <stdexcept>

namespace {
void require(bool condition, const char *message)
{
  if (!condition) throw std::runtime_error(message);
}

scadagent::Json makeProject()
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
  return scadagent::eda::project({{"action", "create"}, {"id", "finish-test"}, {"design", design}})
    .at("project");
}

scadagent::Json stackLayers()
{
  using scadagent::Json;
  return Json::array({{{"name", "bottom-silk"}, {"kind", "silkscreen"}, {"thicknessMm", 0.012}},
                      {{"name", "bottom-mask"}, {"kind", "soldermask"}, {"thicknessMm", 0.01}},
                      {{"name", "L2"}, {"kind", "copper"}, {"thicknessMm", 0.035}},
                      {{"name", "core"}, {"kind", "dielectric"}, {"thicknessMm", 1.6}},
                      {{"name", "L1"}, {"kind", "copper"}, {"thicknessMm", 0.035}},
                      {{"name", "top-mask"}, {"kind", "soldermask"}, {"thicknessMm", 0.01}},
                      {{"name", "top-silk"}, {"kind", "silkscreen"}, {"thicknessMm", 0.012}}});
}
}  // namespace

int main()
{
  try {
    const auto project = makeProject();
    const auto result = scadagent::eda::finish(
      {{"action", "step"},
       {"project", project},
       {"layers", stackLayers()},
       {"mask", {{"clearanceMm", 0.08}}},
       {"silk",
        {{"strokes", scadagent::Json::array(
                       {{{"layer", "top"}, {"widthMm", 0.2}, {"points", {{2, 2}, {6, 2}, {6, 5}}}},
                        {{"layer", "bottom"}, {"widthMm", 0.15}, {"points", {{3, 8}, {8, 8}}}}})}}},
       {"zones", scadagent::Json::array({{{"id", "sense-fill"},
                                          {"priority", 1},
                                          {"layer", 1},
                                          {"net", "sense"},
                                          {"points", {{1, 1}, {18, 1}, {18, 18}, {1, 18}}},
                                          {"thermalGap", 0.4},
                                          {"spokeWidth", 0.25},
                                          {"clearance", 0.25},
                                          {"removeIslands", false}}})}});
    if (!result.at("backendAvailable").get<bool>()) {
      require(!result.at("valid").get<bool>() && !result.contains("step"),
              "backend-off finish cannot claim STEP geometry");
      return EXIT_SUCCESS;
    }
    require(result.at("valid").get<bool>() && result.at("step").is_string(),
            "finished assembly must pass STEP roundtrip");
    require(result.at("maskOpeningCount").get<std::size_t>() >= 3,
            "top-side pads and via require actual solder mask openings");
    const auto& topMask =
      *std::find_if(result.at("layers").begin(), result.at("layers").end(),
                    [](const scadagent::Json& layer) { return layer.at("name") == "top-mask"; });
    double openingArea = 0;
    for (const auto& opening : result.at("maskOpenings"))
      if (opening.at("layer") == "top-mask") {
        const double diameter = opening.at("diameterMm").get<double>();
        openingArea += std::numbers::pi * diameter * diameter / 4;
      }
    const double topMaskExpected = 40 * 30 * 0.01 - openingArea * 0.01;
    require(std::abs(topMask.at("solidVolumeMm3").get<double>() - topMaskExpected) < 1e-6,
            "top mask B-Rep volume must match board area minus cylindrical pad/via openings");
    require(result.at("silkStrokeCount").get<std::size_t>() == 2,
            "top and bottom silk layers must include explicit strokes only");
    require(result.at("thermalReliefCount").get<std::size_t>() > 0,
            "plane fill thermal reliefs must be synchronized into stackup geometry");
    bool rejectedZeroWidth = false;
    try {
      (void)scadagent::eda::finish(
        {{"project", project},
         {"layers", stackLayers()},
         {"silk",
          {{"strokes", scadagent::Json::array(
                         {{{"layer", "top"}, {"widthMm", 0}, {"points", {{2, 2}, {3, 2}}}}})}}}});
    } catch (const std::exception&) {
      rejectedZeroWidth = true;
    }
    require(rejectedZeroWidth, "zero-width silk geometry must be rejected");
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
