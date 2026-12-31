#include "agent.h"
#include "../ecadfit/ecadfit.h"
#include "../eda/project.h"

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
  return scadagent::eda::project({{"action", "create"}, {"id", "ecadfit-test"}, {"design", design}})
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
}  // namespace

int main()
{
  try {
    const auto project = projectFile();
    const auto base = scadagent::Json{{"project", project}, {"layers", layers()}};
    auto remoteArgs = base;
    remoteArgs["action"] = "step";
    remoteArgs["parts"] =
      scadagent::Json::array({{{"id", "remote"},
                               {"box", {1, 2, 3}},
                               {"transform", {{"x", 30}, {"y", 30}, {"z", 10}, {"rotationY", 35}}}}});
    const auto remote = scadagent::eda::ecadfit(remoteArgs);
    if (!remote.at("backendAvailable").get<bool>()) {
      require(!remote.at("valid").get<bool>() && !remote.contains("step") &&
                !remote.at("checksPerformed").get<bool>(),
              "backend-off ecadfit must not claim geometric checks or STEP output");
      return EXIT_SUCCESS;
    }
    require(remote.at("valid").get<bool>() && remote.contains("step") &&
              remote.at("stepRoundtrip").at("imported").get<bool>(),
            "non-overlapping transformed part assembly must pass STEP roundtrip");
    require(remote.at("parts").at(0).at("boundsMm").contains("size"),
            "transformed part bounds must be reported");

    const auto boardCollision = scadagent::eda::ecadfit(
      {{"action", "inspect"},
       {"project", project},
       {"layers", layers()},
       {"parts", scadagent::Json::array({{{"id", "board-hit"},
                                          {"box", {2, 2, 2}},
                                          {"transform", {{"x", 10}, {"y", 10}, {"z", 0.8}}}}})}});
    require(!boardCollision.at("valid").get<bool>() && !boardCollision.contains("step") &&
              boardCollision.at("interferences").size() == 1 &&
              boardCollision.at("interferences").at(0).at("first") == "finished_board",
            "part overlapping finished PCB must report exact common volume");

    const auto pairCollision = scadagent::eda::ecadfit(
      {{"action", "inspect"},
       {"project", project},
       {"layers", layers()},
       {"parts",
        scadagent::Json::array(
          {{{"id", "first"}, {"box", {2, 2, 2}}, {"transform", {{"x", 30}, {"y", 30}, {"z", 10}}}},
           {{"id", "second"}, {"box", {2, 2, 2}}, {"transform", {{"x", 31}, {"y", 30}, {"z", 10}}}}})}});
    require(!pairCollision.at("valid").get<bool>() && pairCollision.at("interferences").size() == 1 &&
              pairCollision.at("interferences").at(0).at("first") == "first" &&
              pairCollision.at("interferences").at(0).at("second") == "second",
            "custom parts must be checked against each other");

    const auto imported = scadagent::eda::ecadfit(
      {{"action", "inspect"},
       {"project", project},
       {"layers", layers()},
       {"parts", scadagent::Json::array({{{"id", "inline-step"},
                                          {"step", remote.at("step")},
                                          {"transform", {{"x", 60}, {"y", 30}, {"z", 10}}}}})}});
    require(imported.at("valid").get<bool>() && imported.at("parts").at(0).at("source") == "step",
            "inline STEP parts must import and transform successfully");

    bool rejectedAmbiguousSource = false;
    try {
      (void)scadagent::eda::ecadfit(
        {{"project", project},
         {"layers", layers()},
         {"parts", scadagent::Json::array({{{"id", "bad"}, {"box", {1, 1, 1}}, {"step", "bad"}}})}});
    } catch (const std::exception&) {
      rejectedAmbiguousSource = true;
    }
    require(rejectedAmbiguousSource, "part must have exactly one geometry source");
    return EXIT_SUCCESS;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
