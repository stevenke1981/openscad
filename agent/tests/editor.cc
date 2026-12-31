#include "../editor/editor.h"
#include "../eda/project.h"
#include "agent.h"

#include <cassert>
#include <cmath>
#include <exception>

namespace {
scadagent::Json makeProject()
{
  using scadagent::Json;
  const Json design = {
    {"sheets", Json::array({Json{{"id", "main"}}})},
    {"parts",
     Json::array(
       {Json{{"id", "source"}, {"sheet", "main"}, {"name", "V1"}, {"type", "V"}, {"value", 5}},
        Json{{"id", "upper"}, {"sheet", "main"}, {"name", "R1"}, {"type", "R"}, {"value", 1000}},
        Json{{"id", "lower"}, {"sheet", "main"}, {"name", "R2"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({Json{{"id", "input"}, {"sheet", "main"}, {"name", "vin"}},
                               Json{{"id", "tap"}, {"sheet", "main"}, {"name", "mid"}},
                               Json{{"id", "gnd"}, {"sheet", "main"}, {"name", "0"}}})},
    {"wires",
     Json::array(
       {Json{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:source.1"}, {"to", "junction:input"}},
        Json{{"id", "w2"}, {"sheet", "main"}, {"from", "pin:source.2"}, {"to", "junction:gnd"}},
        Json{{"id", "w3"}, {"sheet", "main"}, {"from", "pin:upper.1"}, {"to", "junction:input"}},
        Json{{"id", "w4"}, {"sheet", "main"}, {"from", "pin:upper.2"}, {"to", "junction:tap"}},
        Json{{"id", "w5"}, {"sheet", "main"}, {"from", "pin:lower.1"}, {"to", "junction:tap"}},
        Json{{"id", "w6"}, {"sheet", "main"}, {"from", "pin:lower.2"}, {"to", "junction:gnd"}}})},
    {"board",
     {{"width", 48},
      {"height", 36},
      {"thickness", 1.6},
      {"clearance", 0.4},
      {"placements",
       Json::array(
         {Json{{"id", "p0"}, {"part", "source"}, {"footprint", "HEADER_2"}, {"x", 5}, {"y", 15}},
          Json{{"id", "p1"}, {"part", "upper"}, {"footprint", "AXIAL_10"}, {"x", 17}, {"y", 15}},
          Json{{"id", "p2"}, {"part", "lower"}, {"footprint", "AXIAL_10"}, {"x", 32}, {"y", 15}}})},
      {"traces",
       Json::array({Json{{"id", "t1"},
                         {"net", "vin"},
                         {"width", 0.6},
                         {"points", {{3.73, 15}, {3.73, 10}, {12, 10}, {12, 15}}}},
                    Json{{"id", "t2"}, {"net", "mid"}, {"width", 0.6}, {"points", {{22, 15}, {27, 15}}}},
                    Json{{"id", "t3"},
                         {"net", "0"},
                         {"width", 0.6},
                         {"points", {{37, 15}, {37, 29}, {6.27, 29}, {6.27, 15}}}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "editor-test"}, {"design", design}})
    .at("project");
}

bool throws(const auto& fn)
{
  try {
    fn();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}
}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::editor;
  const auto project = makeProject();
  const auto view = editor(Json{{"action", "view"}, {"project", project}});
  assert(view.at("project") == project);
  assert(view.at("changes").empty());
  assert(view.at("layout").at("parts")[0].at("x") == 80);
  assert(view.at("layout").at("parts")[0].at("y") == 120);
  assert(view.at("layout").at("parts")[1].at("x") == 280);
  assert(view.at("layout").at("parts")[1].at("y") == 70);
  assert(view.at("layout").at("parts")[2].at("y") == 170);
  assert(view.at("layout").at("junctions")[0].at("y") == 30);
  assert(view.at("layout").at("junctions")[1].at("y") == 120);
  assert(view.at("layout").at("junctions")[2].at("y") == 210);
  assert(view.at("layout").at("parts")[0].at("positionGenerated") == true);

  const auto moved =
    editor(Json{{"action", "preview"},
                {"project", project},
                {"expectedRevision", 0},
                {"operations",
                 Json::array({Json{
                   {"op", "move"}, {"collection", "parts"}, {"id", "upper"}, {"x", 310}, {"y", 80}}})}});
  assert(moved.at("revision") == 0);
  assert(moved.at("project") == project);
  assert(moved.at("changes").size() == 1);
  assert(moved.at("design").at("parts")[1].at("x") == 310);
  assert(moved.at("layout").at("parts")[1].at("positionGenerated") == false);

  const auto connected = editor(Json{{"action", "preview"},
                                     {"project", project},
                                     {"expectedRevision", 0},
                                     {"operations", Json::array({Json{{"op", "connect"},
                                                                      {"id", "w7"},
                                                                      {"sheet", "main"},
                                                                      {"from", "pin:upper.1"},
                                                                      {"to", "junction:input"}}})}});
  assert(connected.at("changes")[0].at("collection") == "wires");
  assert(connected.at("design").at("wires").size() == 7);

  const auto applied = editor(Json{
    {"action", "apply"},
    {"project", project},
    {"expectedRevision", 0},
    {"operations",
     Json::array(
       {Json{{"op", "move"}, {"collection", "junctions"}, {"id", "tap"}, {"x", 205}, {"y", 125}}})}});
  assert(applied.at("revision") == 1);
  assert(applied.at("project").at("revision") == 1);
  assert(applied.at("design").at("junctions")[1].at("x") == 205);
  assert(throws([&] {
    (void)editor(Json{
      {"action", "preview"},
      {"project", applied.at("project")},
      {"expectedRevision", 0},
      {"operations", Json::array({Json{{"op", "delete"}, {"collection", "wires"}, {"id", "w1"}}})}});
  }));

  const auto incomplete = editor(
    Json{{"action", "preview"},
         {"project", project},
         {"expectedRevision", 0},
         {"operations", Json::array({Json{{"op", "delete"}, {"collection", "wires"}, {"id", "w4"}}})}});
  assert(incomplete.at("valid") == false);
  assert(incomplete.at("project") == project);
  assert(throws([&] {
    (void)editor(Json{
      {"action", "apply"},
      {"project", project},
      {"expectedRevision", 0},
      {"operations", Json::array({Json{{"op", "delete"}, {"collection", "wires"}, {"id", "w4"}}})}});
  }));

  Json replacement = view.at("layout").at("parts")[1];
  replacement["value"] = 2200;
  const auto edited = editor(Json{
    {"action", "preview"},
    {"project", project},
    {"expectedRevision", 0},
    {"operations", Json::array({Json{{"op", "put"}, {"collection", "parts"}, {"item", replacement}}})}});
  assert(edited.at("changes").size() == 1);
  assert(edited.at("design").at("parts")[1].at("value") == 2200);
  assert(!edited.at("design").at("parts")[1].contains("positionGenerated"));
  assert(throws([&] {
    (void)editor(Json{
      {"action", "preview"},
      {"project", project},
      {"expectedRevision", 0},
      {"operations",
       Json::array({Json{
         {"op", "move"}, {"collection", "parts"}, {"id", "upper"}, {"x", std::nan("")}, {"y", 1}}})}});
  }));

  auto badPosition = project;
  badPosition["origin"]["parts"][0]["x"] = 20;
  assert(throws(
    [&] { (void)scadagent::eda::project(Json{{"action", "inspect"}, {"project", badPosition}}); }));
  badPosition = project;
  badPosition["origin"]["junctions"][0]["x"] = 1'000'001;
  badPosition["origin"]["junctions"][0]["y"] = 0;
  assert(throws(
    [&] { (void)scadagent::eda::project(Json{{"action", "inspect"}, {"project", badPosition}}); }));
  return 0;
}
