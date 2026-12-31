#include "agent.h"
#include <exception>
#include "../autoroute/autoroute.h"
#include "../eda/project.h"

#include <cassert>
#include <cmath>

namespace {
scadagent::Json makeProject()
{
  using scadagent::Json;
  const Json design = {
    {"sheets", Json::array({Json{{"id", "main"}}})},
    {"parts", Json::array(
                {Json{{"id", "v"}, {"name", "V1"}, {"sheet", "main"}, {"type", "V"}, {"value", 5}},
                 Json{{"id", "r"}, {"name", "R1"}, {"sheet", "main"}, {"type", "R"}, {"value", 1000}}})},
    {"junctions", Json::array({Json{{"id", "vin"}, {"sheet", "main"}, {"name", "vin"}},
                               Json{{"id", "gnd"}, {"sheet", "main"}, {"name", "0"}}})},
    {"wires",
     Json::array({Json{{"id", "w1"}, {"sheet", "main"}, {"from", "pin:v.1"}, {"to", "junction:vin"}},
                  Json{{"id", "w2"}, {"sheet", "main"}, {"from", "pin:v.2"}, {"to", "junction:gnd"}},
                  Json{{"id", "w3"}, {"sheet", "main"}, {"from", "pin:r.1"}, {"to", "junction:vin"}},
                  Json{{"id", "w4"}, {"sheet", "main"}, {"from", "pin:r.2"}, {"to", "junction:gnd"}}})},
    {"board",
     {{"width", 30},
      {"height", 20},
      {"thickness", 1.6},
      {"clearance", 0.4},
      {"placements",
       Json::array({Json{{"id", "pv"}, {"part", "v"}, {"footprint", "HEADER_2"}, {"x", 5}, {"y", 5}},
                    Json{{"id", "pr"}, {"part", "r"}, {"footprint", "AXIAL_10"}, {"x", 15}, {"y", 5}}})},
      {"traces", Json::array({Json{{"id", "tg"},
                                   {"net", "0"},
                                   {"width", 0.6},
                                   {"points", {{6.27, 5}, {6.27, 10}, {20, 10}, {20, 5}}}}})}}}};
  return scadagent::eda::project({{"action", "create"}, {"id", "auto-test"}, {"design", design}})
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
  using scadagent::eda::autoroute;
  const auto project = makeProject();
  const Json request{
    {"action", "preview"}, {"project", project}, {"expectedRevision", 0}, {"net", "vin"}, {"id", "tv"},
    {"from", {3.73, 5}},   {"to", {10, 5}},      {"width", 0.6},          {"grid", 1.0},  {"layer", 1}};
  const auto preview = autoroute(request);
  assert(preview.at("revision") == 0);
  assert(preview.at("project") == project);
  assert(preview.at("valid") == true);
  assert(preview.at("trace").at("id") == "tv");
  assert(preview.at("changes").size() == 1);
  assert(preview.at("changes")[0].at("collection") == "traces");
  assert(preview.at("changes")[0].at("id") == "tv");
  assert(preview.at("changes")[0].at("after") == preview.at("trace"));
  const auto& points = preview.at("trace").at("points");
  assert(points.size() >= 3);
  assert(std::abs(points[0][0].get<double>() - 3.73) < 1e-12);
  assert(std::abs(points[0][1].get<double>() - 5.0) < 1e-12);
  assert(std::abs(points.back()[0].get<double>() - 10.0) < 1e-12);
  assert(std::abs(points.back()[1].get<double>() - 5.0) < 1e-12);
  bool detoured = false;
  for (const auto& p : points) detoured = detoured || std::abs(p[1].get<double>() - 5.0) > 0.01;
  assert(detoured);

  auto applyRequest = request;
  applyRequest["action"] = "apply";
  const auto applied = autoroute(applyRequest);
  assert(applied.at("revision") == 1);
  assert(applied.at("valid") == true);
  assert(applied.at("design").at("board").at("traces").size() == 2);
  assert(applied.at("changes")[0].at("after") == applied.at("trace"));
  const Json stale{{"action", "apply"}, {"project", project}, {"expectedRevision", 1}, {"net", "vin"},
                   {"id", "bad"},       {"from", {3.73, 5}},  {"to", {10, 5}}};
  assert(throws([&] { (void)autoroute(stale); }));
  const Json blocked{{"action", "apply"}, {"project", project}, {"expectedRevision", 0}, {"net", "vin"},
                     {"id", "too-wide"},  {"from", {3.73, 5}},  {"to", {10, 5}},         {"width", 3.0}};
  assert(throws([&] { (void)autoroute(blocked); }));

  auto reroute = request;
  reroute["id"] = "tg";
  reroute["net"] = "0";
  reroute["from"] = Json::array({6.27, 5});
  reroute["to"] = Json::array({20, 5});
  const auto changed = autoroute(reroute);
  assert(changed.at("trace").at("id") == "tg");
  assert(changed.at("design").at("board").at("traces").size() == 1);
  return 0;
}
