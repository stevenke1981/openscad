#include "../eda/project.h"
#include "../precision/precision.h"
#include "agent.h"

#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <numbers>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool ok, const char *message)
{
  if (!ok) throw std::runtime_error(message);
}

scadagent::Json chipProject(double x = 10, double y = 10)
{
  using scadagent::Json;
  const Json design{
    {"sheets", Json::array({{{"id", "main"}}})},
    {"parts",
     Json::array({{{"id", "r1"}, {"sheet", "main"}, {"name", "R1"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({{{"id", "n1"}, {"sheet", "main"}, {"name", "n1"}},
                               {{"id", "gnd"}, {"sheet", "main"}, {"name", "0"}}})},
    {"wires",
     Json::array({{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:r1.1"}, {"to", "junction:n1"}},
                  {{"id", "w2"}, {"sheet", "main"}, {"from", "pin:r1.2"}, {"to", "junction:gnd"}}})},
    {"board",
     {{"width", 40},
      {"height", 30},
      {"thickness", 1.6},
      {"placements",
       Json::array({{{"id", "p0"}, {"part", "r1"}, {"footprint", "CHIP_0805"}, {"x", x}, {"y", y}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "precision"}, {"design", design}})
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
    const auto listed = scadagent::eda::precision({{"action", "list"}});
    require(listed.at("packages").size() == 4,
            "precision catalog must list four sourced package models");
    const auto& packages = listed.at("packages");
    require(
      std::ranges::any_of(packages, [](const auto& p) { return p.at("packageId") == "TO92_2N3904"; }),
      "TO-92 package must be listed");
    require(
      std::ranges::any_of(packages, [](const auto& p) { return p.at("packageId") == "SOT23_PMBT3904"; }),
      "SOT-23 package must be listed");
    require(
      std::ranges::any_of(packages, [](const auto& p) { return p.at("packageId") == "DIP8_LM358P"; }),
      "DIP-8 package must be listed");
    require(std::ranges::any_of(
              packages, [](const auto& p) { return p.at("packageId") == "CHIP0805_RC0805FR_07100KL"; }),
            "0805 package must be listed");

    const auto minimum = scadagent::eda::precision(
      {{"action", "inspect"}, {"packageId", "CHIP0805_RC0805FR_07100KL"}, {"variant", "minimum"}});
    const auto maximum = scadagent::eda::precision(
      {{"action", "inspect"}, {"packageId", "CHIP0805_RC0805FR_07100KL"}, {"variant", "maximum"}});
    require(minimum.at("dimensions").at("bodyX").at("selected").get<double>() == 1.9,
            "minimum package variant must use the published lower body length");
    require(maximum.at("dimensions").at("bodyX").at("selected").get<double>() == 2.1,
            "maximum package variant must use the published upper body length");
    require(minimum.at("source").is_string() &&
              minimum.at("source").get<std::string>().starts_with("https://"),
            "package inspection must name its measured source");

    if (listed.at("backendAvailable").get<bool>()) {
      for (const auto *id :
           {"TO92_2N3904", "SOT23_PMBT3904", "DIP8_LM358P", "CHIP0805_RC0805FR_07100KL"}) {
        double previous = 0;
        for (const auto *variant : {"minimum", "nominal", "maximum"}) {
          const auto exported =
            scadagent::eda::precision({{"action", "step"}, {"packageId", id}, {"variant", variant}});
          require(exported.at("valid").get<bool>(), "package variant must pass BRep and STEP roundtrip");
          require(
            exported.at("step").get_ref<const std::string&>().find("ISO-10303-21") != std::string::npos,
            "step action must return the STEP text");
          require(exported.at("step_roundtrip").at("solid_count").get<int>() > 0,
                  "STEP reimport must find solids");
          const double volume = exported.at("step_roundtrip").at("volume_mm3").get<double>();
          require(volume > previous, "package volume must increase across variants");
          previous = volume;
        }
      }
      // A mechanical mounting coupon exercises the actual cut volume independently of the reader.
      auto coupon = chipProject();
      auto& placement = coupon["origin"]["board"]["placements"][0];
      placement["footprint"] = "TO_92";
      placement["rotation"] = 90;
      const auto component =
        scadagent::eda::precision({{"action", "step"}, {"packageId", "TO92_2N3904"}});
      const auto fitted = scadagent::eda::precision(
        {{"action", "step"}, {"packageId", "TO92_2N3904"}, {"project", coupon}, {"placementId", "p0"}});
      const auto& drills = fitted.at("drills_mm");
      require(drills.size() == 3, "rotated TO-92 requires three drills");
      for (int i = 0; i < 3; ++i)
        require(std::abs(drills[i].at("x").get<double>() - 10) < 1e-9 &&
                  std::abs(drills[i].at("y").get<double>() - (10 + (i - 1) * 1.27)) < 1e-9,
                "90 degree rotation must turn the pin row onto Y in pin order");
      const double expected = (40.0 * 30.0 - 3 * std::numbers::pi * 0.35 * 0.35) * 1.6;
      require(
        fitted.at("valid") == true &&
          std::abs(fitted.at("step_roundtrip").at("volume_mm3").get<double>() -
                   component.at("step_roundtrip").at("volume_mm3").get<double>() - expected) < 1e-5,
        "rotated three-pin footprint should remove exactly three 0.70 mm drills");
      // Check a surface-mounted part separately.
      const auto mounted = scadagent::eda::precision({{"action", "step"},
                                                      {"packageId", "CHIP0805_RC0805FR_07100KL"},
                                                      {"project", chipProject()},
                                                      {"placementId", "p0"}});
      require(mounted.at("valid").get<bool>() && mounted.at("mounted").get<bool>(),
              "0805 package must validate at its matching board placement");
      const auto mismatch = scadagent::eda::precision({{"action", "step"},
                                                       {"packageId", "DIP8_LM358P"},
                                                       {"project", chipProject()},
                                                       {"placementId", "p0"}});
      require(!mismatch.at("valid").get<bool>() && !mismatch.contains("step") &&
                hasType(mismatch.at("violations"), "footprint_mismatch"),
              "mounting must require the matching footprint ID");
      const auto outside = scadagent::eda::precision({{"action", "step"},
                                                      {"packageId", "CHIP0805_RC0805FR_07100KL"},
                                                      {"project", chipProject(0.5, 0.5)},
                                                      {"placementId", "p0"}});
      require(
        !outside.at("valid").get<bool>() && hasType(outside.at("violations"), "component_outside_board"),
        "mounting outside the board must be rejected");
    } else {
      const auto unavailable =
        scadagent::eda::precision({{"action", "step"}, {"packageId", "CHIP0805_RC0805FR_07100KL"}});
      require(!unavailable.at("available").get<bool>() && !unavailable.at("valid").get<bool>(),
              "STEP must report unavailable without the full OCCT SDK");
    }
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
