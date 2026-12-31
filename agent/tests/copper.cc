#include "../copper/copper.h"
#include "../eda/project.h"
#include "agent.h"

#include <cmath>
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

scadagent::Json fixture(bool closeTraces = false, bool badVia = false)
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
      {"thickness", 1.6},
      {"layers", 4},
      {"clearance", 0.2},
      {"placements",
       Json::array({{{"id", "p1"}, {"part", "r1"}, {"footprint", "CHIP_0805"}, {"x", 10}, {"y", 10}}})},
      {"traces", Json::array({{{"id", "t1"},
                               {"net", "sense"},
                               {"width", 0.25},
                               {"layer", 1},
                               {"points", Json::array({Json::array({8, 10}), Json::array({3, 10})})}},
                              {{"id", "t2"},
                               {"net", "0"},
                               {"width", 0.25},
                               {"layer", 1},
                               {"points", Json::array({Json::array({3, closeTraces ? 10.3 : 14}),
                                                       Json::array({8, closeTraces ? 10.3 : 14})})}}})},
      {"vias", Json::array({{{"id", "v1"},
                             {"net", "sense"},
                             {"x", 20},
                             {"y", 20},
                             {"diameter", 1.0},
                             {"drill", 0.4},
                             {"kind", badVia ? "blind" : "through"},
                             {"fromLayer", 1},
                             {"toLayer", 4}}})},
      {"planes",
       Json::array({{{"id", "gnd-plane"}, {"net", "0"}, {"layer", 2}, {"clearance", 0.25}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "copper-test"}, {"design", design}})
    .at("project");
}

bool conflictType(const scadagent::Json& values, const std::string& type)
{
  for (const auto& value : values)
    if (value.value("type", "") == type) return true;
  return false;
}
}  // namespace

int main()
{
  try {
    const auto project = fixture();
    const auto inspected = scadagent::eda::copper({{"action", "inspect"}, {"project", project}});
    if (inspected.at("backendAvailable").get<bool>()) {
      require(inspected.at("checksPerformed").get<bool>(),
              "OCCT copper inspection must run geometry checks");
      require(inspected.at("valid").get<bool>(), "separated tracks and cleared plane should be valid");
      require(inspected.at("conductorsByLayer").size() > 0,
              "copper layer/net volumes should be reported");
      const auto stepped = scadagent::eda::copper({{"action", "step"}, {"project", project}});
      require(stepped.at("valid").get<bool>() && stepped.contains("step"),
              "full board copper STEP should roundtrip before returning text");
      require(stepped.at("stepRoundtrip").at("imported").get<bool>(), "STEP import must remain valid");
      const auto close = scadagent::eda::copper({{"action", "inspect"}, {"project", fixture(true)}});
      require(
        !close.at("valid").get<bool>() && conflictType(close.at("clearanceConflicts"), "clearance"),
        "different nets inside required clearance must conflict");
      require(!close.contains("step"), "inspection or invalid geometry must not expose STEP");
      const scadagent::Json pour{
        {"id", "island"},
        {"net", "0"},
        {"layer", 1},
        {"points",
         scadagent::Json::array({scadagent::Json::array({2, 8}), scadagent::Json::array({9, 8}),
                                 scadagent::Json::array({9, 12}), scadagent::Json::array({2, 12})})}};
      auto const volume = [&](double pourClearance) {
        auto request = scadagent::Json{
          {"action", "inspect"}, {"project", project}, {"pours", scadagent::Json::array({pour})}};
        request["pours"][0]["clearance"] = pourClearance;
        const auto response = scadagent::eda::copper(request);
        for (const auto& item : response.at("conductorsByLayer"))
          if (item.at("layer") == 1 && item.at("net") == "0") return item.at("volumeMm3").get<double>();
        return 0.0;
      };
      const double largePour = volume(1.0), smallPour = volume(0.2);
      require(largePour < smallPour,
              "larger pour clearance must remove more copper from an opposing net");
      const auto adjacentPours = scadagent::eda::copper(
        {{"action", "inspect"},
         {"project", project},
         {"pours",
          scadagent::Json::array(
            {{{"id", "left"},
              {"net", "sense"},
              {"layer", 4},
              {"clearance", 0.2},
              {"points", scadagent::Json::array(
                           {scadagent::Json::array({2, 20}), scadagent::Json::array({8, 20}),
                            scadagent::Json::array({8, 26}), scadagent::Json::array({2, 26})})}},
             {{"id", "right"},
              {"net", "0"},
              {"layer", 4},
              {"clearance", 0.2},
              {"points", scadagent::Json::array(
                           {scadagent::Json::array({8.1, 20}), scadagent::Json::array({15, 20}),
                            scadagent::Json::array({15, 26}), scadagent::Json::array({8.1, 26})})}}})}});
      require(adjacentPours.at("valid").get<bool>(),
              "foreign polygon pours must keep clearance from one another");
      const auto bottomSense = [](const scadagent::Json& response) {
        for (const auto& entry : response.at("conductorsByLayer"))
          if (entry.at("layer") == 4 && entry.at("net") == "sense")
            return entry.at("volumeMm3").get<double>();
        throw std::runtime_error("Missing bottom layer conductor");
      };
      // Both inspections have the same bottom via ring. Subtract that volume
      // to isolate the rectangle clipped from 6.0 to 5.9 mm by the keepout.
      const double remaining = bottomSense(adjacentPours) - bottomSense(inspected);
      require(std::abs(remaining - 5.9 * 6 * 0.035) < 1e-6,
              "0.1 mm pour gap must expand to meet clearance");
      auto buried = project;
      auto& via = buried["origin"]["board"]["vias"][0];
      via["kind"] = "buried";
      via["fromLayer"] = 2;
      via["toLayer"] = 3;
      const auto inner = scadagent::eda::copper({{"action", "inspect"}, {"project", buried}});
      require(
        inner.at("valid") == true && inner.at("platedBarrels")[0].at("volumeMm3").get<double>() <
                                       inspected.at("platedBarrels")[0].at("volumeMm3").get<double>(),
        "buried barrel must be shorter");
      for (const auto& entry : inner.at("conductorsByLayer"))
        require(entry.at("layer") != 4, "buried via leaked onto bottom layer");
      const auto narrow =
        scadagent::eda::copper({{"action", "step"}, {"project", project}, {"housing", {{"width", 43}}}});
      require(!narrow.contains("step") &&
                conflictType(narrow.at("housingConflicts"), "housing_board_interference"),
              "housing cuts PCB edge");
      const auto shell =
        scadagent::eda::copper({{"action", "inspect"},
                                {"project", project},
                                {"housing", {{"wall", 2}, {"base", 2}, {"lid", 0.4}, {"depth", 3.8}}}});
      require(!shell.at("valid").get<bool>() &&
                (conflictType(shell.at("housingConflicts"), "housing_copper_interference") ||
                 conflictType(shell.at("housingConflicts"), "housing_component_interference")),
              "housing shell common-volume collisions must be reported");
      bool rejectedBadSpan = false;
      try {
        (void)scadagent::eda::copper({{"action", "inspect"}, {"project", fixture(false, true)}});
      } catch (const std::invalid_argument&) {
        rejectedBadSpan = true;
      }
      require(rejectedBadSpan, "blind via spanning both outer layers must be rejected");
    } else {
      require(!inspected.at("valid").get<bool>() && !inspected.at("checksPerformed").get<bool>(),
              "backend-off copper must not claim successful geometry checks");
      const auto stepped = scadagent::eda::copper({{"action", "step"}, {"project", project}});
      require(!stepped.at("available").get<bool>() && !stepped.contains("step"),
              "backend-off copper must report unavailable without STEP");
    }
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
