#include "routing/routing.h"
#include "eda/project.h"

#include <cassert>
#include <exception>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {
using scadagent::Json;
Json inspectState;
Json lastExecution;
}  // namespace

namespace scadagent {
Json pcb(const Json& board)
{
  Json expanded = board;
  expanded["pads"] =
    Json::array({{{"name", "R1.1"}, {"net", "vin"}, {"x", 1}, {"y", 2}, {"diameter", 1.8}},
                 {{"name", "R1.2"}, {"net", "0"}, {"x", 9}, {"y", 2}, {"diameter", 1.8}}});
  return {{"expanded", expanded}};
}
}  // namespace scadagent

namespace scadagent::eda {
Json execute(const Json& request)
{
  lastExecution = request;
  if (request.at("action") == "inspect") return inspectState;
  if (request.at("expectedRevision") != 3) throw std::invalid_argument("stale revision");
  return {{"action", request.at("action")},
          {"project", request.at("project")},
          {"revision", 4},
          {"valid", true},
          {"report", Json::object()}};
}
}  // namespace scadagent::eda

int main()
{
  using scadagent::Json;
  using scadagent::eda::routing;
  const Json project{{"id", "test"}};
  inspectState = {{"project", project},
                  {"revision", 3},
                  {"valid", true},
                  {"design", {{"board", {{"traces", Json::array({{{"id", "t1"}, {"layer", 3}}})}}}}},
                  {"report", Json::object()}};
  const auto base = [&](const std::string& action) {
    return Json{{"action", action}, {"project", project}, {"expectedRevision", 3},     {"id", "t1"},
                {"net", "vin"},     {"width", 0.6},       {"points", {{1, 2}, {8, 9}}}};
  };
  auto keepLayer = base("preview");
  keepLayer.erase("layer");
  assert(routing(keepLayer).at("trace").at("layer") == 3);

  auto direct = base("preview");
  const auto directResult = routing(direct);
  assert(directResult.at("valid") == true);
  assert(directResult.at("trace").at("points") == direct.at("points"));
  assert(directResult.at("changes").at(0).at("collection") == "traces");
  assert(directResult.at("changes").at(0).at("id") == "t1");
  assert(lastExecution.at("action") == "preview");
  assert(lastExecution.at("expectedRevision") == 3);

  auto orthogonal = base("preview");
  orthogonal["mode"] = "orthogonal";
  assert(routing(orthogonal).at("trace").at("points") == Json({{1, 2}, {8, 2}, {8, 9}}));
  orthogonal["grid"] = 1;
  assert(routing(orthogonal).at("trace").at("points") == Json({{1, 2}, {5, 2}, {5, 6}, {8, 6}, {8, 9}}));

  auto diagonal = base("preview");
  diagonal["points"] = {{0, 0}, {6, 2}};
  diagonal["mode"] = "45";
  assert(routing(diagonal).at("trace").at("points") == Json({{0, 0}, {2, 2}, {6, 2}}));

  diagonal["grid"] = 5;
  diagonal["points"] = {{0, 0}, {10, 3}};
  assert(routing(diagonal).at("trace").at("points") == Json({{0, 0}, {3, 3}, {10, 3}}));
  diagonal["grid"] = 1;
  diagonal["points"] = {{10, 10}, {14.6, 15.4}, {25, 15}, {30, 20}};
  assert(routing(diagonal).at("trace").at("points") == Json({{10, 10}, {15, 15}, {25, 15}, {30, 20}}));
  auto apply = base("apply");
  apply["layer"] = 2;
  const auto applied = routing(apply);
  assert(applied.at("revision") == 4);
  assert(applied.at("trace").at("layer") == 2);
  assert(lastExecution.at("action") == "apply");

  inspectState = {{"project", project},
                  {"revision", 3},
                  {"valid", true},
                  {"design", {{"board", {{"width", 20}, {"height", 10}}}}},
                  {"report",
                   {{"assembly",
                     {{"width", 20},
                      {"height", 10},
                      {"placements", Json::array({{{"id", "p1"}}})},
                      {"vias", Json::array({{{"id", "v1"}, {"net", "vin"}}})},
                      {"traces", Json::array()}}}}}};
  const auto viewed = routing({{"action", "view"}, {"project", project}});
  assert(viewed.at("revision") == 3);
  assert(viewed.at("board").at("pads").size() == 2);
  assert(viewed.at("board").at("placements").size() == 1);
  assert(viewed.at("board").at("vias").size() == 1);
  assert(viewed.at("nets") == Json({"0", "vin"}));

  const auto rejects = [](const Json& args) {
    try {
      (void)routing(args);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  auto bad = base("preview");
  bad["grid"] = 0;
  assert(rejects(bad));
  bad = base("preview");
  bad["points"] = {{1, 1}, {1, 1}};
  assert(rejects(bad));
  bad = base("preview");
  bad["expectedRevision"] = 2;
  assert(rejects(bad));
}
