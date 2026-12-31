#include "../boardroute/boardroute.h"
#include "../eda/project.h"
#include "agent.h"
#include "../dense/dense.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <ratio>

namespace {
scadagent::Json fixture()
{
  const auto path =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "dense.json";
  std::ifstream input(path);
  assert(input.good());
  return scadagent::Json::parse(input);
}

scadagent::Json spanFixture()
{
  using scadagent::Json;
  const Json design{
    {"sheets", Json::array({Json{{"id", "main"}}})},
    {"parts", Json::array(
                {Json{{"id", "a"}, {"name", "R1"}, {"sheet", "main"}, {"type", "R"}, {"value", 1000}},
                 Json{{"id", "b"}, {"name", "R2"}, {"sheet", "main"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({Json{{"id", "signal"}, {"name", "N0"}, {"sheet", "main"}},
                               Json{{"id", "ground"}, {"name", "0"}, {"sheet", "main"}}})},
    {"wires",
     Json::array(
       {Json{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:a.1"}, {"to", "junction:signal"}},
        Json{{"id", "w2"}, {"sheet", "main"}, {"from", "pin:b.1"}, {"to", "junction:signal"}},
        Json{{"id", "w3"}, {"sheet", "main"}, {"from", "pin:a.2"}, {"to", "junction:ground"}},
        Json{{"id", "w4"}, {"sheet", "main"}, {"from", "pin:b.2"}, {"to", "junction:ground"}}})},
    {"board",
     {{"width", 40},
      {"height", 20},
      {"thickness", 1.6},
      {"clearance", 0.4},
      {"layers", 4},
      {"placements",
       Json::array(
         {Json{{"id", "pa"}, {"part", "a"}, {"footprint", "CHIP_0805"}, {"x", 6}, {"y", 10}},
          Json{{"id", "pb"}, {"part", "b"}, {"footprint", "CHIP_0805"}, {"x", 20}, {"y", 10}}})},
      {"vias", Json::array({Json{{"id", "blind"},
                                 {"net", "N0"},
                                 {"x", 5},
                                 {"y", 10},
                                 {"diameter", 1.2},
                                 {"drill", 0.6},
                                 {"kind", "blind"},
                                 {"fromLayer", 1},
                                 {"toLayer", 2}},
                            Json{{"id", "buried"},
                                 {"net", "N0"},
                                 {"x", 5.9},
                                 {"y", 10},
                                 {"diameter", 1.2},
                                 {"drill", 0.6},
                                 {"kind", "buried"},
                                 {"fromLayer", 2},
                                 {"toLayer", 3}},
                            Json{{"id", "through"},
                                 {"net", "N0"},
                                 {"x", 19},
                                 {"y", 10},
                                 {"diameter", 1.2},
                                 {"drill", 0.6},
                                 {"kind", "through"},
                                 {"fromLayer", 1},
                                 {"toLayer", 4}}})},
      {"traces", Json::array({Json{{"id", "l2stub"},
                                   {"net", "N0"},
                                   {"width", 0.3},
                                   {"layer", 2},
                                   {"points", Json::array({{5, 10}, {5.9, 10}})}},
                              Json{{"id", "inner"},
                                   {"net", "N0"},
                                   {"width", 0.3},
                                   {"layer", 4},
                                   {"points", Json::array({{5, 10}, {19, 10}})}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "dense-via-span"}, {"design", design}})
    .at("project");
}
}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::boardroute;
  using scadagent::eda::dense;
  const auto request = fixture();
  const auto& project = request.at("project");
  Json options{
    {"grid", request.at("grid")}, {"width", request.at("width")}, {"viaCost", request.at("viaCost")}};
  const auto boardrouteRequest = Json{
    {"action", "preview"},        {"project", project},           {"expectedRevision", 0},
    {"grid", options.at("grid")}, {"width", options.at("width")}, {"viaCost", options.at("viaCost")}};
  const auto beginBoardroute = std::chrono::steady_clock::now();
  const auto baseline = boardroute(boardrouteRequest);
  const auto boardrouteMs =
    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - beginBoardroute)
      .count();
  assert(baseline.at("valid") == true);

  auto denseRequest = boardrouteRequest;
  const auto beginDense = std::chrono::steady_clock::now();
  const auto preview = dense(denseRequest);
  const auto denseMs =
    std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - beginDense).count();
  assert(preview.at("valid") == true);
  assert(preview.at("project") == project);
  assert(preview.at("metadata").at("nets").size() == 101);
  assert(preview.at("metadata").at("cells") <= 1'000'000);
  assert(preview.at("metadata").at("spatialChecks") > 0);
  assert(preview.at("traces").size() >= 150);
  assert(preview.at("changes").size() == preview.at("traces").size() + preview.at("vias").size());

  denseRequest["action"] = "apply";
  const auto applied = dense(denseRequest);
  assert(applied.at("revision") == 1);
  assert(applied.at("valid") == true);
  assert(applied.at("design").at("board").at("traces").size() == preview.at("traces").size());

  const auto spanProject = spanFixture();
  auto spanRequest = boardrouteRequest;
  spanRequest["project"] = spanProject;
  const auto spanResult = dense(spanRequest);
  assert(spanResult.at("valid") == true);
  const auto n0 = std::ranges::find_if(spanResult.at("metadata").at("nets"),
                                       [](const Json& item) { return item.at("net") == "N0"; });
  assert(n0 != spanResult.at("metadata").at("nets").end());
  assert(n0->at("componentsBefore") == 2);
  assert(n0->at("componentsAfter") == 1);

  std::cout << "dense benchmark: pads=400 nets=101 boardroute_ms=" << boardrouteMs
            << " dense_ms=" << denseMs << " boardroute_traces=" << baseline.at("traces").size()
            << " dense_traces=" << preview.at("traces").size()
            << " cells=" << preview.at("metadata").at("cells")
            << " expanded=" << preview.at("metadata").at("expanded")
            << " spatial_checks=" << preview.at("metadata").at("spatialChecks") << '\n';
  return 0;
}
