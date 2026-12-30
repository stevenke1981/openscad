#include "../multilayer/factory.h"

#include <cassert>
#include <stdexcept>
#include <string>
#include "agent.h"

int main()
{
  using scadagent::Json;
  const Json board = {
    {"width", 20.0},
    {"height", 12.0},
    {"layers", 4},
    {"clearance", 0.3},
    {"pads",
     Json::array(
       {Json{{"name", "P1.1"}, {"net", "top"}, {"x", 2.0}, {"y", 2.0}, {"diameter", 1.0}},
        Json{{"name", "P2.1"},
             {"net", "gnd"},
             {"x", 5.0},
             {"y", 5.0},
             {"diameter", 1.6},
             {"drill", 0.8},
             {"layer", 1}},
        Json{
          {"name", "P3.1"}, {"net", "bot"}, {"x", 14.0}, {"y", 9.0}, {"diameter", 1.0}, {"layer", 4}}})},
    {"traces",
     Json::array(
       {Json{{"net", "top"}, {"width", 0.3}, {"layer", 1}, {"points", {{2.0, 2.0}, {4.0, 2.0}}}},
        Json{{"net", "mid"}, {"width", 0.25}, {"layer", 2}, {"points", {{6.0, 5.0}, {8.0, 5.0}}}},
        Json{{"net", "bot"}, {"width", 0.3}, {"layer", 4}, {"points", {{14.0, 9.0}, {16.0, 9.0}}}}})},
    {"vias",
     Json::array({Json{{"net", "mid"}, {"x", 8.0}, {"y", 5.0}, {"diameter", 1.2}, {"drill", 0.6}}})},
    {"planes", Json::array({Json{{"net", "gnd"}, {"layer", 3}, {"clearance", 0.3}}})}};

  const Json files = scadagent::multilayerFiles(board);
  assert(files.at("copperLayers").size() == 4);
  assert(files.at("outline").get<std::string>().find("X20000000Y12000000D01*") != std::string::npos);
  const std::string top = files.at("copperLayers")[0].get<std::string>();
  const std::string inner = files.at("copperLayers")[1].get<std::string>();
  const std::string plane = files.at("copperLayers")[2].get<std::string>();
  const std::string bottom = files.at("copperLayers")[3].get<std::string>();
  assert(top.find("%FSLAX46Y46*%") != std::string::npos);
  assert(top.find("X2000000Y2000000D03*") != std::string::npos);
  assert(top.find("X4000000Y2000000D01*") != std::string::npos);
  assert(inner.find("X6000000Y5000000D02*") != std::string::npos);
  assert(inner.find("X8000000Y5000000D03*") != std::string::npos);
  assert(plane.contains("G01*\nG36*\nX300000Y300000D02*"));
  assert(plane.find("%LPC*%") != std::string::npos);
  assert(plane.find("X8000000Y5000000D03*") != std::string::npos);
  assert(bottom.find("X14000000Y9000000D02*") != std::string::npos);
  const std::string drill = files.at("drill").get<std::string>();
  assert(drill.find("T01C0.6000") != std::string::npos);
  assert(drill.find("T02C0.8000") != std::string::npos);
  assert(drill.find("X8.0000Y5.0000") != std::string::npos);
  assert(drill.ends_with("M30\n"));

  bool rejected = false;
  try {
    auto invalid = board;
    invalid["layers"] = 3;
    (void)scadagent::multilayerFiles(invalid);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  assert(rejected);

  rejected = false;
  try {
    auto invalid = board;
    invalid["pads"][1]["drill"] = 0.80001;
    (void)scadagent::multilayerFiles(invalid);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  assert(rejected);

  rejected = false;
  try {
    auto invalid = board;
    invalid["vias"][0]["x"] = 8.00001;
    (void)scadagent::multilayerFiles(invalid);
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  assert(rejected);
  return 0;
}
