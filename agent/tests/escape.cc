#include "escape/escape.h"

#include <cassert>
#include <cstdint>
#include <stdexcept>
#include "agent.h"

namespace {
using scadagent::Json;

Json request()
{
  return {{"board",
           {{"width", 20},
            {"height", 20},
            {"thickness", 1.6},
            {"clearance", 0.2},
            {"layers", 4},
            {"pads", Json::array()},
            {"traces", Json::array()},
            {"vias", Json::array()}}},
          {"bga",
           {{"name", "U1"},
            {"origin", {7, 7}},
            {"rows", 2},
            {"cols", 2},
            {"pitch", 3},
            {"padDiameter", 0.8},
            {"nets", Json::array({{{"row", 0}, {"col", 0}, {"net", "N1"}},
                                  {{"row", 0}, {"col", 1}, {"net", "N2"}},
                                  {{"row", 1}, {"col", 0}, {"net", "N3"}},
                                  {{"row", 1}, {"col", 1}, {"net", "N4"}}})}}},
          {"via", {{"diameter", 0.4}, {"drill", 0.2}, {"layer", 2}}},
          {"traceWidth", 0.25},
          {"escapeLength", 1.0}};
}

void mustThrow(const Json& args)
{
  bool thrown = false;
  try {
    (void)scadagent::eda::escape(args);
  } catch (const std::invalid_argument&) {
    thrown = true;
  }
  assert(thrown);
}
}  // namespace

int main()
{
  using scadagent::Json;
  const Json result = scadagent::eda::escape(request());
  assert(result.at("valid").get<bool>());
  assert(result.at("pads").size() == 4);
  assert(result.at("traces").size() == 4);
  assert(result.at("vias").size() == 4);
  assert(result.at("pads")[0].at("name") == "U1.A1");
  assert(result.at("vias")[0].at("kind") == "blind");
  assert(result.at("vias")[0].at("fromLayer") == 1);
  assert(result.at("vias")[0].at("toLayer") == 2);
  assert(result.at("board").at("pads").size() == 4);

  Json bad = request();
  bad["bga"]["nets"].push_back({{"row", 0}, {"col", 0}, {"net", "SHORT"}});
  mustThrow(bad);
  bad = request();
  bad["bga"]["nets"][0]["side"] = "diagonal";
  mustThrow(bad);
  bad = request();
  bad["via"]["layer"] = 4;
  mustThrow(bad);
  bad = request();
  bad["bga"]["rows"] = std::uint64_t{1} << 40u;
  mustThrow(bad);

  bad = request();
  bad["escapeLength"] = 14.0;
  const Json collision = scadagent::eda::escape(bad);
  assert(!collision.at("valid").get<bool>());
  bool hasBounds = false;
  for (const auto& violation : collision.at("violations"))
    hasBounds = hasBounds || violation.at("type") == "out_of_bounds";
  assert(hasBounds);
}
