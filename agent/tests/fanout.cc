#include "fanout/fanout.h"

#include <cassert>
#include <stdexcept>
#include <string>
#include <utility>
#include "agent.h"

namespace {
using scadagent::Json;

Json request()
{
  Json nets = Json::array();
  for (int row = 0; row < 8; ++row)
    for (int col = 0; col < 8; ++col)
      nets.push_back({{"row", row}, {"col", col}, {"net", "N" + std::to_string(row * 8 + col)}});
  return {{"board",
           {{"width", 16},
            {"height", 16},
            {"thickness", 1.6},
            {"clearance", 0.1},
            {"layers", 4},
            {"pads", Json::array()},
            {"traces", Json::array()},
            {"vias", Json::array()}}},
          {"bga",
           {{"name", "U1"},
            {"origin", {4, 4}},
            {"rows", 8},
            {"cols", 8},
            {"pitch", 0.8},
            {"padDiameter", 0.3},
            {"nets", std::move(nets)}}},
          {"via", {{"diameter", 0.2}, {"drill", 0.1}}},
          {"traceWidth", 0.12}};
}

bool rejects(const Json& args)
{
  try {
    (void)scadagent::eda::fanout(args);
    return false;
  } catch (const std::invalid_argument&) {
    return true;
  }
}
}  // namespace

int main()
{
  using scadagent::Json;
  const Json result = scadagent::eda::fanout(request());
  assert(result.at("valid").get<bool>());
  assert(result.at("pads").size() == 64);
  assert(result.at("traces").size() == 64);
  assert(result.at("vias").size() == 128);
  assert(result.at("vias")[0].at("kind") == "blind");
  assert(result.at("vias")[1].at("kind") == "buried");
  assert(result.at("vias")[0].at("x") == result.at("vias")[1].at("x"));
  assert(result.at("vias")[0].at("y") == result.at("vias")[1].at("y"));
  assert(result.at("vias")[0].at("fromLayer") == 1 && result.at("vias")[0].at("toLayer") == 2);
  assert(result.at("vias")[1].at("fromLayer") == 2 && result.at("vias")[1].at("toLayer") == 3);
  assert(result.at("summary").at("microviaPairs") == 64);

  Json bad = request();
  bad["bga"]["nets"].push_back({{"row", 0}, {"col", 0}, {"net", "DUP"}});
  assert(rejects(bad));
  bad = request();
  bad["board"]["layers"] = 2;
  assert(rejects(bad));
  bad = request();
  bad["maxCandidates"] = 0;
  assert(rejects(bad));
  bad = {{"board",
          {{"width", 12},
           {"height", 12},
           {"clearance", 0.1},
           {"layers", 4},
           {"pads", Json::array({{{"name", "BLOCK"},
                                  {"net", "OTHER"},
                                  {"x", 10.4},
                                  {"y", 10},
                                  {"diameter", 1.0},
                                  {"layer", 1}}})}}},
         {"bga",
          {{"name", "U2"},
           {"origin", {10, 10}},
           {"rows", 1},
           {"cols", 1},
           {"pitch", 0.8},
           {"padDiameter", 0.3},
           {"nets", Json::array({{{"row", 0}, {"col", 0}, {"net", "SIG"}}})}}},
         {"via", {{"diameter", 0.2}, {"drill", 0.1}}},
         {"traceWidth", 0.12},
         {"escapeRadius", 0.4},
         {"maxCandidates", 1}};
  assert(rejects(bad));
}
