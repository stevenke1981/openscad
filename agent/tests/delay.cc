#include "../delay/delay.h"
#include "../eda/project.h"
#include "../pairroute/pairroute.h"
#include "agent.h"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <exception>
#include <fstream>
#include <stdexcept>
#include <string>

namespace {

scadagent::Json fixture()
{
  const auto path =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "pairroute.json";
  std::ifstream input(path);
  assert(input.good());
  return scadagent::Json::parse(input);
}

scadagent::Json routed()
{
  auto request = fixture();
  request["action"] = "apply";
  const auto route = scadagent::eda::pairroute(request);
  assert(route.at("valid") == true);
  assert(route.at("revision") == 1);
  return route.at("project");
}

scadagent::Json delayRequest(const scadagent::Json& project)
{
  return {{"action", "preview"},
          {"project", project},
          {"expectedRevision", 1},
          {"positive", {{"id", "dp_p"}, {"net", "pos"}, {"packageDelayPs", 3.0}}},
          {"negative", {{"id", "dp_n"}, {"net", "0"}}},
          {"layerPropagation", scadagent::Json::array(
                                 {{{"layer", 1}, {"psPerMm", 6.0}}, {{"layer", 3}, {"psPerMm", 12.0}}})},
          {"viaDelayPs", 0.75},
          {"tolerancePs", 0.01},
          {"pitch", 2.0},
          {"maxAmplitude", 5.0}};
}

const scadagent::Json& traceById(const scadagent::Json& board, const std::string& id)
{
  for (const auto& trace : board.at("traces"))
    if (trace.at("id") == id) return trace;
  throw std::runtime_error("missing expected trace");
}

double length(const scadagent::Json& trace)
{
  double total = 0;
  for (std::size_t i = 1; i < trace.at("points").size(); ++i) {
    const double dx =
      trace.at("points")[i][0].get<double>() - trace.at("points")[i - 1][0].get<double>();
    const double dy =
      trace.at("points")[i][1].get<double>() - trace.at("points")[i - 1][1].get<double>();
    total += std::hypot(dx, dy);
  }
  return total;
}

bool rejects(const scadagent::Json& request)
{
  try {
    (void)scadagent::eda::delay(request);
  } catch (const std::exception&) {
    return true;
  }
  return false;
}

}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::delay;

  const Json project = routed();
  const auto examplePath =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "delay.json";
  std::ifstream exampleInput(examplePath);
  assert(exampleInput.good());
  const Json example = Json::parse(exampleInput);
  const Json exampleResult = delay(example);
  assert(exampleResult.at("valid") == true);
  assert(std::abs(exampleResult.at("delay").at("skewAfterPs").get<double>()) <=
         example.at("tolerancePs").get<double>());

  const Json before = scadagent::eda::execute({{"action", "inspect"}, {"project", project}});
  const auto& board = before.at("design").at("board");
  assert(board.at("traces").size() == 4);
  assert(board.at("vias").size() == 2);
  for (const auto& via : board.at("vias")) {
    assert(via.at("fromLayer") == 1);
    assert(via.at("kind") == "through" && via.at("toLayer") == 4);
  }

  Json request = delayRequest(project);
  const Json preview = delay(request);
  assert(preview.at("valid") == true);
  assert(preview.at("revision") == 1);
  assert(preview.at("changes").size() == 1);
  const auto& metrics = preview.at("delay");
  assert(metrics.at("adjustedSide") == "negative");
  assert(metrics.at("skewBeforePs").get<double>() > 2.9);
  assert(std::abs(metrics.at("skewAfterPs").get<double>()) <= 0.01);
  assert(metrics.at("positive").at("viaDelayPs") == 1.5);
  assert(metrics.at("negative").at("viaDelayPs") == 1.5);
  auto shifted = fixture();
  shifted["centerline"].insert(shifted["centerline"].begin() + 1, Json::array({15, 7}));
  shifted["transitions"][0]["index"] = 2;
  shifted["action"] = "apply";
  const auto routedAtSecond = scadagent::eda::pairroute(shifted);
  const auto shiftedResult = delay(delayRequest(routedAtSecond.at("project")));
  assert(shiftedResult.at("delay").at("positive").at("viaDelayPs") == 1.5);
  const auto& changed = preview.at("changes").at(0).at("after");
  const std::string changedId = changed.at("id").get<std::string>();
  const auto& original = traceById(board, changedId);
  assert(changed.at("points").front() == original.at("points").front());
  assert(changed.at("points").back() == original.at("points").back());
  const double added = length(changed) - length(original);
  assert(added > 0);
  const int changedLayer = changed.at("layer").get<int>();
  const double rate = changedLayer == 1 ? 6.0 : 12.0;
  assert(std::abs(added * rate - std::abs(metrics.at("skewBeforePs").get<double>())) <= 0.01);

  request["action"] = "apply";
  const Json applied = delay(request);
  assert(applied.at("valid") == true);
  assert(applied.at("revision") == 2);
  assert(applied.at("report").at("drc").at("valid") == true);
  assert(applied.at("changes").size() == 1);

  auto noChange = delayRequest(project);
  noChange["positive"]["packageDelayPs"] = 0.0;
  noChange["tolerancePs"] = 1000000.0;
  const Json balanced = delay(noChange);
  assert(balanced.at("revision") == 1);
  assert(balanced.at("changes").empty());
  assert(balanced.at("delay").at("adjustedSide") == "none");
  assert(balanced.at("delay").at("skewAfterPs") == balanced.at("delay").at("skewBeforePs"));

  auto stale = request;
  stale["expectedRevision"] = 2;
  assert(rejects(stale));
  auto sameNet = delayRequest(project);
  sameNet["negative"]["net"] = "pos";
  assert(rejects(sameNet));
  auto badLayer = delayRequest(project);
  badLayer["layerPropagation"][1]["psPerMm"] = 0;
  assert(rejects(badLayer));
}
