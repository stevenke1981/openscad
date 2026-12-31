#include "../diffpair/diffpair.h"
#include "../eda/project.h"
#include "agent.h"

#include <cassert>
#include <exception>

int main()
{
  using scadagent::Json;
  using scadagent::eda::diffpair;

  const Json create = Json::parse(R"json({
    "action":"create","id":"diffpair_fixture","design":{
      "sheets":[{"id":"main"}],
      "parts":[
        {"id":"src","sheet":"main","name":"V1","type":"V","value":5},
        {"id":"load","sheet":"main","name":"R1","type":"R","value":1000}],
      "junctions":[
        {"id":"positive","sheet":"main","name":"pos"},
        {"id":"negative","sheet":"main","name":"0"}],
      "wires":[
        {"id":"w1","sheet":"main","from":"pin:src.1","to":"junction:positive"},
        {"id":"w2","sheet":"main","from":"pin:src.2","to":"junction:negative"},
        {"id":"w3","sheet":"main","from":"pin:load.1","to":"junction:positive"},
        {"id":"w4","sheet":"main","from":"pin:load.2","to":"junction:negative"}],
      "board":{
        "width":30,"height":30,"thickness":1.6,"clearance":0.2,
        "placements":[
          {"id":"p1","part":"src","footprint":"HEADER_2","x":15,"y":5,"rotation":0},
          {"id":"p2","part":"load","footprint":"HEADER_2","x":15,"y":25,"rotation":0}],
        "traces":[]}}
  })json");

  const auto initial = scadagent::eda::execute(create);
  const auto& project = initial.at("project");
  assert(initial.at("revision") == 0);

  Json request = Json::parse(R"json({
    "action":"preview","expectedRevision":0,
    "positive":{"id":"dp_p","net":"pos"},
    "negative":{"id":"dp_n","net":"0"},
    "centerline":[[15,5],[15,10],[18,13],[18,17],[15,20],[15,25]],
    "width":0.4,"gap":2.14,"layer":1,"maxSkew":0.001
  })json");
  request["project"] = project;

  const auto preview = diffpair(request);
  assert(preview.at("valid") == true);
  assert(preview.at("revision") == 0);
  assert(preview.at("changes").size() == 2);
  assert(preview.at("positive").at("points").front() == Json({13.73, 5}));
  assert(preview.at("negative").at("points").front() == Json({16.27, 5}));
  assert(preview.at("positive").at("points").back() == Json({13.73, 25}));
  assert(preview.at("negative").at("points").back() == Json({16.27, 25}));
  assert(preview.at("metrics").at("skew").get<double>() <= 0.001);
  assert(preview.at("metrics").at("gap").get<double>() + 1e-6 >= 2.14);

  request["action"] = "apply";
  const auto applied = diffpair(request);
  assert(applied.at("valid") == true);
  assert(applied.at("revision") == 1);
  assert(applied.at("report").at("drc").at("valid") == true);
  assert(applied.at("design").at("board").at("traces").size() == 2);

  const auto rejects = [](const Json& input) {
    try {
      (void)diffpair(input);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  auto bad = request;
  bad["expectedRevision"] = 1;
  assert(rejects(bad));
  bad = request;
  bad["negative"]["net"] = "pos";
  assert(rejects(bad));
  bad = request;
  bad["maxSkew"] = -0.1;
  assert(rejects(bad));
  bad = request;
  bad["gap"] = 1.0;
  assert(rejects(bad));
  bad = request;
  bad["centerline"] = {{15, 5}, {15, 10}, {15, 5}};
  assert(rejects(bad));
}
