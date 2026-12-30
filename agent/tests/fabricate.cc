#include "../agent.h"

#include <cassert>
#include <stdexcept>
#include <string>

int main()
{
  using scadagent::Json;

  const Json board = {
    {"width", 20.0},
    {"height", 10.0},
    {"pads",
     Json::array(
       {{{"name", "J1.1"}, {"net", "GND"}, {"x", 2.0}, {"y", 3.0}, {"diameter", 1.8}, {"drill", 0.8}},
        {{"name", "J1.2"}, {"net", "SIG"}, {"x", 7.5}, {"y", 3.0}, {"diameter", 1.4}}})},
    {"traces", Json::array({{{"net", "SIG"}, {"width", 0.3}, {"points", {{7.5, 3.0}, {11.0, 6.0}}}}})}};

  const Json files = scadagent::fabricate(board);
  assert(files.is_object());
  assert(files.size() == 3);
  assert(files.at("copper").is_string());
  assert(files.at("outline").is_string());
  assert(files.at("drill").is_string());

  const std::string copper = files.at("copper").get<std::string>();
  assert(copper.find("%FSLAX46Y46*%") != std::string::npos);
  assert(copper.find("%MOMM*%") != std::string::npos);
  assert(copper.find("X2000000Y3000000D03*") != std::string::npos);
  assert(copper.find("X7500000Y3000000D02*") != std::string::npos);
  assert(copper.find("X11000000Y6000000D01*") != std::string::npos);
  assert(copper.ends_with("M02*\n"));

  const std::string outline = files.at("outline").get<std::string>();
  assert(outline.find("X20000000Y10000000D01*") != std::string::npos);
  assert(outline.find("M02*\n") != std::string::npos);

  const std::string drill = files.at("drill").get<std::string>();
  assert(drill.find("M48\nMETRIC,TZ\n") == 0);
  assert(drill.find("T01C0.8000\n") != std::string::npos);
  assert(drill.find("X2.0000Y3.0000") != std::string::npos);
  assert(drill.ends_with("M30\n"));

  auto invalidBoard = board;
  invalidBoard["pads"][1]["x"] = 2.0;
  bool blocked = false;
  try {
    scadagent::fabricate(invalidBoard);
  } catch (const std::invalid_argument& e) {
    blocked = std::string(e.what()).contains("PCB validation failed");
  }
  assert(blocked);

  bool rejected = false;
  try {
    scadagent::fabricate(Json{{"width", -1}, {"height", 10}});
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  assert(rejected);

  rejected = false;
  try {
    scadagent::fabricate(Json{
      {"width", 10},
      {"height", 10},
      {"pads",
       Json::array(
         {{{"name", "J1.1"}, {"net", "0"}, {"x", 2}, {"y", 2}, {"diameter", 1}, {"drill", 1.2}}})}});
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  assert(rejected);

  rejected = false;
  try {
    scadagent::fabricate(Json{
      {"width", 10},
      {"height", 10},
      {"pads",
       Json::array(
         {{{"name", "J1.1"}, {"net", "0"}, {"x", 2}, {"y", 2}, {"diameter", 1}, {"drill", 0.00001}}})}});
  } catch (const std::invalid_argument&) {
    rejected = true;
  }
  assert(rejected);
  return 0;
}
