#include "../agent.h"
#include "../catalog/catalog.h"
#include "../eda/project.h"

#include <cassert>
#include <stdexcept>
#include <string>

namespace {

template <typename Function>
void mustThrow(Function&& function, const std::string& message)
{
  try {
    function();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error(message);
}

scadagent::Json emptyProject()
{
  return scadagent::eda::project(
           {{"action", "create"},
            {"id", "catalog_project"},
            {"design",
             {{"sheets", scadagent::Json::array({{{"id", "main"}, {"name", "Main"}}})},
              {"parts", scadagent::Json::array()},
              {"wires", scadagent::Json::array()},
              {"junctions", scadagent::Json::array()},
              {"board", {{"width", 50}, {"height", 30}, {"placements", scadagent::Json::array()}}}}}})
    .at("project");
}

}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::catalog;

  const Json initial = catalog(Json::object());
  assert(initial.at("library").at("format") == "openscad.components/1");
  assert(initial.at("library").at("revision") == 0);
  assert(initial.at("components").size() == 1);
  assert(initial.at("components")[0].at("id") == "resistor_1k");
  assert(initial.at("components")[0].at("type") == "R");
  assert(initial.at("components")[0].at("value") == 1000.0);
  assert(initial.at("components")[0].at("symbol") == "R");
  assert(initial.at("components")[0].at("footprint") == "AXIAL_10");

  const Json diode = catalog(
    {{"action", "upsert"},
     {"expectedRevision", 0},
     {"component",
      {{"id", "diode_small"}, {"name", "Small signal diode"}, {"type", "d"}, {"model", "diode"}}}});
  assert(diode.at("library").at("revision") == 1);
  assert(diode.at("component").at("symbol") == "D");
  assert(diode.at("component").at("model") == "DIODE");
  assert(diode.at("component").at("footprint") == "DO_35");
  const Json search = catalog({{"action", "search"},
                               {"library", diode.at("library")},
                               {"query", "signal"},
                               {"type", "D"},
                               {"footprint", "do_35"},
                               {"model", "DIODE"}});
  assert(search.at("components").size() == 1);
  assert(search.at("components")[0].at("id") == "diode_small");

  const Json updated = catalog({{"action", "upsert"},
                                {"library", initial.at("library")},
                                {"expectedRevision", 0},
                                {"component",
                                 {{"id", "resistor_1k"},
                                  {"name", "1 kΩ resistor"},
                                  {"type", "R"},
                                  {"value", 2200},
                                  {"symbol", "R"},
                                  {"footprint", "AXIAL_10"}}}});
  assert(updated.at("library").at("revision") == 1);
  assert(updated.at("library").at("components")[0].at("id") == "resistor_1k");
  assert(updated.at("component").at("value") == 2200);
  const Json removed = catalog({{"action", "remove"},
                                {"library", diode.at("library")},
                                {"expectedRevision", 1},
                                {"id", "diode_small"}});
  assert(removed.at("library").at("revision") == 2);
  assert(removed.at("library").at("components").size() == 1);

  const Json project = emptyProject();
  const Json instantiated = catalog({{"action", "instantiate"},
                                     {"id", "resistor_1k"},
                                     {"project", project},
                                     {"part", {{"id", "part_r1"}, {"sheet", "main"}, {"name", "R1"}}},
                                     {"placement", {{"id", "placement_r1"}, {"x", 12}, {"y", 10}}}});
  assert(instantiated.at("changes").size() == 2);
  assert(instantiated.at("preview").at("design").at("parts").size() == 1);
  assert(instantiated.at("preview").at("design").at("parts")[0].at("value") == 1000.0);
  assert(instantiated.at("preview").at("design").at("board").at("placements").size() == 1);
  assert(instantiated.at("preview").at("project").at("revision") == 0);

  Json existingPartProject = project;
  const Json withPart = scadagent::eda::project(
    {{"action", "apply"},
     {"project", existingPartProject},
     {"expectedRevision", 0},
     {"changes",
      Json::array(
        {{{"collection", "parts"},
          {"id", "already_here"},
          {"after",
           {{"id", "already_here"}, {"sheet", "main"}, {"name", "R1"}, {"type", "R"}, {"value", 1000}}}},
         {{"collection", "placements"},
          {"id", "used_placement"},
          {"after",
           {{"id", "used_placement"},
            {"part", "already_here"},
            {"footprint", "AXIAL_10"},
            {"x", 5},
            {"y", 5}}}}})}});
  mustThrow(
    [&] {
      (void)catalog({{"action", "instantiate"},
                     {"id", "resistor_1k"},
                     {"project", withPart.at("project")},
                     {"part", {{"id", "different_id"}, {"sheet", "main"}, {"name", "R1"}}}});
    },
    "reject duplicate part name rather than replacing it");
  mustThrow(
    [&] {
      (void)catalog({{"action", "instantiate"},
                     {"id", "resistor_1k"},
                     {"project", withPart.at("project")},
                     {"part", {{"id", "part_r2"}, {"sheet", "main"}, {"name", "R2"}}},
                     {"placement", {{"id", "used_placement"}, {"x", 12}, {"y", 10}}}});
    },
    "reject unsupported duplicate placement ID");

  mustThrow(
    [&] {
      (void)catalog({{"action", "upsert"},
                     {"expectedRevision", 1},
                     {"component", {{"id", "bad"}, {"type", "R"}, {"symbol", "C"}}}});
    },
    "reject stale library revision");
  mustThrow(
    [&] {
      (void)catalog({{"action", "upsert"},
                     {"expectedRevision", 0},
                     {"component", {{"id", "bad"}, {"type", "R"}, {"symbol", "C"}}}});
    },
    "reject symbol mismatch");
  mustThrow(
    [&] {
      (void)catalog({{"action", "upsert"},
                     {"expectedRevision", 0},
                     {"component", {{"id", "bad"}, {"type", "R"}, {"footprint", "UNKNOWN"}}}});
    },
    "reject unknown footprint");
  mustThrow(
    [&] {
      (void)catalog({{"action", "upsert"},
                     {"expectedRevision", 0},
                     {"component", {{"id", "bad"}, {"type", "D"}, {"model", "UNKNOWN"}}}});
    },
    "reject unknown model");
  mustThrow(
    [&] {
      (void)catalog({{"action", "instantiate"},
                     {"library", diode.at("library")},
                     {"id", "diode_small"},
                     {"project", project},
                     {"part", {{"id", "part_d1"}, {"sheet", "main"}, {"name", "D1"}}}});
    },
    "reject unsupported nonlinear EDA instantiation");
  return 0;
}
