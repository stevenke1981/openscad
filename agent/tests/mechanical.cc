#include "../mechanical/mechanical.h"
#include "../eda/project.h"
#include "agent.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <iostream>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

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

scadagent::Json detailProject()
{
  using scadagent::Json;
  const std::vector<std::pair<std::string, std::string>> footprints{
    {"AXIAL_10", "p0"}, {"HEADER_2", "p1"}, {"DO_35", "p2"}, {"CHIP_0805", "p3"}};
  Json parts = Json::array(), junctions = Json::array(), wires = Json::array(),
       placements = Json::array();
  for (std::size_t i = 0; i < footprints.size(); ++i) {
    const auto name = "R" + std::to_string(i + 1);
    const auto first = "n" + std::to_string(i + 1);
    const auto partId = "r" + std::to_string(i + 1);
    parts.push_back({{"id", partId}, {"sheet", "main"}, {"name", name}, {"type", "R"}, {"value", 1000}});
    junctions.push_back({{"id", first}, {"sheet", "main"}, {"name", first}});
    junctions.push_back(
      {{"id", "gnd" + std::to_string(i)}, {"sheet", "main"}, {"name", "0" + std::to_string(i)}});
    wires.push_back({{"id", "w" + std::to_string(i) + "a"},
                     {"sheet", "main"},
                     {"from", "pin:" + partId + ".1"},
                     {"to", "junction:" + first}});
    wires.push_back({{"id", "w" + std::to_string(i) + "b"},
                     {"sheet", "main"},
                     {"from", "pin:" + partId + ".2"},
                     {"to", "junction:gnd" + std::to_string(i)}});
    Json placement{{"id", footprints[i].second},
                   {"part", partId},
                   {"footprint", footprints[i].first},
                   {"x", 12.0 + 23.0 * static_cast<double>(i)},
                   {"y", 20}};
    if (i % 2 == 1) placement["rotation"] = 90;
    placements.push_back(std::move(placement));
  }
  const Json design{
    {"sheets", Json::array({{{"id", "main"}}})},
    {"parts", std::move(parts)},
    {"junctions", std::move(junctions)},
    {"wires", std::move(wires)},
    {"board",
     {{"width", 100}, {"height", 50}, {"thickness", 1.6}, {"placements", std::move(placements)}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "detail"}, {"design", design}})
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
    const auto result = scadagent::eda::mechanical({{"project", project}, {"stepRoundtrip", true}});
    if (!status.at("available").get<bool>()) {
      require(result.contains("valid") && !result.at("valid").get<bool>(),
              "missing backend must not report a valid check");
      require(!result.at("available").get<bool>(), "missing backend must be explicit");
    } else {
      require(hasType(result.at("violations"), "component_interference"),
              "rotated overlapping bodies must be reported");
      require(hasType(result.at("violations"), "drill_component_interference"),
              "via drill keepout must be checked against bodies");
      require(!result.at("detailed").get<bool>(),
              "default mode must remain the footprint envelope mode");
      require(result.at("drills").size() == 5, "default mode must cut via and footprint pad bores");
      require(result.at("drills").back().at("diameter") == 1.0,
              "via bore must use drill, not 1.8 mm land");
      const auto& stepped = result;
      require(stepped.at("step").is_string() && stepped.at("step").get_ref<const std::string&>().find(
                                                  "ISO-10303-21") != std::string::npos,
              "STEP roundtrip must return actual STEP text");
      require(stepped.at("step_roundtrip").at("imported_valid").get<bool>(),
              "STEP import must preserve a valid solid model");
      require(stepped.at("step_roundtrip").at("solid_count").get<int>() >= 3,
              "STEP import must retain board and component solids");
      const auto detailProjectFile = detailProject();
      const auto withoutMounting = scadagent::eda::mechanical(
        {{"project", detailProjectFile}, {"detailed", true}, {"stepRoundtrip", true}});
      const auto detailed = scadagent::eda::mechanical(
        {{"project", detailProjectFile},
         {"detailed", true},
         {"stepRoundtrip", true},
         {"mountingHoles", scadagent::Json::array({{{"x", 70}, {"y", 40}, {"diameter", 3.2}}})}});
      require(detailed.at("detailed").get<bool>(), "detailed mode must be reported");
      require(detailed.at("drills").size() == 7, "pad and mounting bores must be returned");
      require(detailed.at("valid").get<bool>(), "separated detailed catalog models must be valid");
      require(detailed.at("step_roundtrip").at("imported_valid").get<bool>(),
              "detailed STEP import must preserve shape count and volume");
      require(detailed.at("step_roundtrip").at("solid_count").get<int>() > 10,
              "detailed STEP must contain package and lead solids");
      const double removed = withoutMounting.at("step_roundtrip").at("volume_mm3").get<double>() -
                             detailed.at("step_roundtrip").at("volume_mm3").get<double>();
      const double expected = std::numbers::pi * 1.6 * 1.6 * 1.6;
      require(std::abs(removed - expected) < 1e-5,
              "mounting hole must remove its full cylinder from the PCB solid");
    }
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
