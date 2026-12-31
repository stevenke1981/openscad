#include "../eda/project.h"
#include "../hdi/hdi.h"
#include "agent.h"

#include <cassert>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
using scadagent::Json;

Json fixture()
{
  const Json design{
    {"sheets", Json::array({Json{{"id", "main"}}})},
    {"parts",
     Json::array(
       {Json{{"id", "ra"}, {"sheet", "main"}, {"name", "R1"}, {"type", "R"}, {"value", 1000}},
        Json{{"id", "rb"}, {"sheet", "main"}, {"name", "R2"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({Json{{"id", "signal"}, {"sheet", "main"}, {"name", "signal"}},
                               Json{{"id", "ground"}, {"sheet", "main"}, {"name", "0"}}})},
    {"wires",
     Json::array(
       {Json{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:ra.1"}, {"to", "junction:signal"}},
        Json{{"id", "w2"}, {"sheet", "main"}, {"from", "pin:rb.1"}, {"to", "junction:signal"}},
        Json{{"id", "w3"}, {"sheet", "main"}, {"from", "pin:ra.2"}, {"to", "junction:ground"}},
        Json{{"id", "w4"}, {"sheet", "main"}, {"from", "pin:rb.2"}, {"to", "junction:ground"}}})},
    {"board",
     {{"width", 30},
      {"height", 24},
      {"thickness", 1.6},
      {"clearance", 0.3},
      {"layers", 4},
      {"placements",
       Json::array(
         {Json{{"id", "pa"}, {"part", "ra"}, {"footprint", "CHIP_0805"}, {"x", 6}, {"y", 12}},
          Json{{"id", "pb"}, {"part", "rb"}, {"footprint", "CHIP_0805"}, {"x", 24}, {"y", 12}}})},
      {"traces", Json::array({Json{{"id", "wall_top"},
                                   {"net", "0"},
                                   {"width", 0.3},
                                   {"layer", 1},
                                   {"points", Json::array({{15, 0.7}, {15, 23.3}})}},
                              Json{{"id", "wall_inner"},
                                   {"net", "0"},
                                   {"width", 0.3},
                                   {"layer", 2},
                                   {"points", Json::array({{15, 0.7}, {15, 23.3}})}}})},
      {"vias", Json::array({Json{{"id", "wall_join"},
                                 {"net", "0"},
                                 {"x", 15},
                                 {"y", 0.7},
                                 {"diameter", 0.6},
                                 {"drill", 0.3}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "hdi-test"}, {"design", design}})
    .at("project");
}

Json example()
{
  const auto path =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "hdi.json";
  std::ifstream input(path);
  assert(input.good());
  return Json::parse(input);
}

Json request(const Json& project, const std::string& action = "preview")
{
  return {{"action", action}, {"project", project}, {"expectedRevision", 0},
          {"grid", 1.0},      {"width", 0.3},       {"layers", Json::array({1, 2, 3, 4})},
          {"diameter", 0.6},  {"drill", 0.3}};
}

Json escape()
{
  // R1.1 is at (5,12); this is the equivalent of one BGA pin's top-layer
  // dogbone and blind fanout via from L1 to inner layer L2.
  return {{"traces", Json::array({Json{{"id", "bga_escape_0"},
                                       {"net", "signal"},
                                       {"width", 0.3},
                                       {"layer", 1},
                                       {"points", Json::array({{5, 12}, {5, 10}})}}})},
          {"vias", Json::array({Json{{"id", "bga_fanout_0"},
                                     {"net", "signal"},
                                     {"x", 5},
                                     {"y", 10},
                                     {"diameter", 0.6},
                                     {"drill", 0.3},
                                     {"kind", "blind"},
                                     {"fromLayer", 1},
                                     {"toLayer", 2}}})}};
}

template <typename Function>
bool rejects(Function&& function)
{
  try {
    function();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}
}  // namespace

int main()
{
  using scadagent::eda::hdi;
  const auto project = fixture();
  auto input = request(project);
  input["escape"] = escape();
  const auto preview = hdi(input);
  assert(preview.at("valid") == true);
  assert(preview.at("project") == project);
  assert(preview.at("metadata").at("hdi") == true);
  assert(preview.at("metadata").at("escapeViaCount") == 1);
  assert(preview.at("changes").size() == preview.at("traces").size() + preview.at("vias").size());
  bool hasBlind = false, hasBuried = false;
  for (const auto& via : preview.at("vias")) {
    if (via.value("kind", "through") == "blind") hasBlind = true;
    if (via.value("kind", "through") == "buried") hasBuried = true;
    assert(via.contains("fromLayer") && via.contains("toLayer"));
  }
  assert(hasBlind);
  assert(hasBuried);
  assert(preview.at("metadata").at("routingViaCount") >= 2);
  const auto sample = hdi(example());
  assert(sample.at("valid") == true);
  assert(sample.at("metadata").at("viaKinds").size() == 2);
  auto apply = input;
  apply["action"] = "apply";
  const auto applied = hdi(apply);
  assert(applied.at("valid") == true);
  assert(applied.at("revision") == 1);
  assert(applied.at("design").at("board").at("traces").size() == preview.at("traces").size() + 2);

  auto stale = input;
  stale["expectedRevision"] = 1;
  assert(rejects([&] { (void)hdi(stale); }));
  auto invalid = input;
  invalid["viaCost"] = -1;
  assert(rejects([&] { (void)hdi(invalid); }));
  return 0;
}
