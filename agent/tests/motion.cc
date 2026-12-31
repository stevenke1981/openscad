#include "agent.h"
#include "../eda/project.h"
#include "../motion/motion.h"

#include <cstdlib>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace {
void require(bool condition, const char *message)
{
  if (!condition) throw std::runtime_error(message);
}

scadagent::Json projectFile()
{
  using scadagent::Json;
  const Json design{{"sheets", Json::array({{{"id", "main"}}})},
                    {"parts", Json::array()},
                    {"junctions", Json::array()},
                    {"wires", Json::array()},
                    {"board",
                     {{"width", 20},
                      {"height", 20},
                      {"layers", 2},
                      {"placements", Json::array()},
                      {"vias", Json::array()},
                      {"traces", Json::array()},
                      {"planes", Json::array()}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "motion-test"}, {"design", design}})
    .at("project");
}

scadagent::Json layers()
{
  using scadagent::Json;
  return Json::array({{{"name", "bottom-mask"}, {"kind", "soldermask"}, {"thicknessMm", 0.01}},
                      {{"name", "L2"}, {"kind", "copper"}, {"thicknessMm", 0.035}},
                      {{"name", "core"}, {"kind", "dielectric"}, {"thicknessMm", 1.6}},
                      {{"name", "L1"}, {"kind", "copper"}, {"thicknessMm", 0.035}},
                      {{"name", "top-mask"}, {"kind", "soldermask"}, {"thicknessMm", 0.01}}});
}

scadagent::Json request(const scadagent::Json& project, scadagent::Json frames, double tolerance = 0)
{
  using scadagent::Json;
  return {{"action", "step"},
          {"project", project},
          {"layers", layers()},
          {"parts", Json::array({{{"id", "moving"}, {"box", {1, 1, 1}}}})},
          {"motion",
           {{"partId", "moving"},
            {"samples", std::move(frames)},
            {"subdivisions", 4},
            {"toleranceMm", tolerance}}}};
}
}  // namespace

int main()
{
  try {
    using scadagent::Json;
    const auto project = projectFile();
    const auto safe = scadagent::eda::motion(request(
      project, Json::array({{{"id", "clear-a"}, {"transform", {{"x", 30}, {"y", 30}, {"z", 10}}}},
                            {{"id", "clear-b"},
                             {"transform", {{"x", 31}, {"y", 30}, {"z", 10}, {"rotationZ", 20}}}}})));
    if (!safe.at("backendAvailable").get<bool>()) {
      require(!safe.at("valid").get<bool>() && !safe.at("checksPerformed").get<bool>() &&
                !safe.contains("step") && !safe.at("continuousMotionProven").get<bool>(),
              "backend-off motion cannot claim checked geometry or a STEP result");
      return EXIT_SUCCESS;
    }
    require(safe.at("valid").get<bool>() && safe.contains("step") &&
              safe.at("stepRoundtrip").at("imported").get<bool>(),
            "sampled non-interfering motion must export a verified assembly STEP");
    require(safe.at("sampleCount").get<std::size_t>() == 5 &&
              safe.at("samples").at(1).at("interpolated").get<bool>() &&
              safe.at("samples").at(4).at("id") == "clear-b",
            "motion must check interpolated samples and explicit endpoints");
    require(!safe.at("continuousMotionProven").get<bool>() &&
              safe.at("minimumDistanceMm").get<double>() > 0 &&
              safe.at("samples").at(0).at("clearanceLowerBoundMm").get<double>() > 0,
            "clearance report must retain a conservative lower bound without claiming continuity");

    const auto hit = scadagent::eda::motion(request(
      project, Json::array({{{"id", "approach"}, {"transform", {{"x", 30}, {"y", 10}, {"z", 10}}}},
                            {{"id", "contact"}, {"transform", {{"x", 10}, {"y", 10}, {"z", 0.8}}}}})));
    if (hit.at("valid").get<bool>() || hit.contains("step") ||
        hit.at("samples").back().at("interferences").empty())
      std::cerr << "Motion board-hit result: " << hit.dump(2) << '\n';
    require(!hit.at("valid").get<bool>() && !hit.contains("step") &&
              hit.at("samples").back().at("interferences").size() == 1 &&
              hit.at("samples").back().at("interferences").at(0).at("commonVolumeMm3").get<double>() > 0,
            "sampled board collision must report exact positive common volume and suppress STEP");
    require(hit.at("sampleCount").get<std::size_t>() == 5 &&
              hit.at("samples").at(2).at("minimumDistanceMm").get<double>() > 0,
            "intermediate translation and rotation samples must be evaluated");

    const auto uncertain = scadagent::eda::motion(request(
      project, Json::array({{{"id", "near"}, {"transform", {{"x", 10}, {"y", 10}, {"z", 2.4}}}}}), 1.0));
    require(!uncertain.at("valid").get<bool>() &&
              uncertain.at("samples").at(0).at("interferences").empty() &&
              uncertain.at("samples").at(0).at("clearanceLowerBoundMm").get<double>() < 0 &&
              !uncertain.at("samples").at(0).at("uncertainPairs").empty(),
            "tolerance uncertainty must reject a nominally clear pose with non-positive lower bound");
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
