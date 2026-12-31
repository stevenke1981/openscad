#include "multilayer/multilayer.h"
#include "multilayer/factory.h"
#include "eda/readback.h"

#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {
using scadagent::Json;

bool hasType(const Json& result, const char *type)
{
  for (const auto& violation : result.at("violations"))
    if (violation.at("type") == type) return true;
  return false;
}

void mustThrow(const Json& board)
{
  bool thrown = false;
  try {
    (void)scadagent::multilayer(board);
  } catch (const std::invalid_argument&) {
    thrown = true;
  }
  assert(thrown);
}
}  // namespace

int main()
{
  using scadagent::Json;
  const Json blind = {
    {"width", 20},
    {"height", 20},
    {"thickness", 1.6},
    {"clearance", 0.2},
    {"layers", 4},
    {"vias", Json::array({{{"id", "VBL1"},
                           {"net", "SIG"},
                           {"x", 10},
                           {"y", 10},
                           {"diameter", 1.0},
                           {"drill", 0.4},
                           {"kind", "blind"},
                           {"fromLayer", 1},
                           {"toLayer", 2}}})},
    {"traces",
     Json::array({{{"net", "SIG"}, {"layer", 1}, {"width", 0.5}, {"points", {{5, 10}, {10, 10}}}},
                  {{"net", "SIG"}, {"layer", 2}, {"width", 0.5}, {"points", {{10, 10}, {15, 10}}}}})}};
  const Json validBlind = scadagent::multilayer(blind);
  assert(validBlind.at("valid").get<bool>());
  const std::string blindScad = validBlind.at("scad").get<std::string>();
  assert(blindScad.find("cylinder(h=abs((1.600000+4*explode_layers)-(") != std::string::npos);
  assert(blindScad.find("circle(d=1.000000)") != std::string::npos);
  const Json gerber = scadagent::multilayerFiles(blind);
  assert(gerber.at("drillLayers").size() == 1);
  assert(gerber.at("drillLayers")[0].at("fromLayer") == 1);
  assert(gerber.at("drillLayers")[0].at("toLayer") == 2);
  assert(gerber.at("drill").get<std::string>().find("X10.0000Y10.0000") == std::string::npos);
  const auto& copper = gerber.at("copperLayers");
  assert(copper[0].get<std::string>().find("X10000000Y10000000D03*") != std::string::npos);
  assert(copper[1].get<std::string>().find("X10000000Y10000000D03*") != std::string::npos);
  assert(copper[2].get<std::string>().find("X10000000Y10000000D03*") == std::string::npos);
  const Json verified = scadagent::eda::readback({{"board", blind}, {"artifacts", gerber}});
  assert(verified.at("valid").get<bool>());

  Json disconnected = blind;
  disconnected["traces"].push_back(
    {{"net", "SIG"}, {"layer", 3}, {"width", 0.5}, {"points", {{2, 2}, {4, 2}}}});
  assert(hasType(scadagent::multilayer(disconnected), "disconnected_net"));

  Json outsideSpan = blind;
  outsideSpan["vias"][0]["net"] = "A";
  outsideSpan["traces"][0]["net"] = "A";
  outsideSpan["traces"][1]["net"] = "A";
  outsideSpan["traces"].push_back(
    {{"net", "B"}, {"layer", 3}, {"width", 0.4}, {"points", {{9.8, 10}, {10.2, 10}}}});
  const Json noOutsideDrillConflict = scadagent::multilayer(outsideSpan);
  assert(!hasType(noOutsideDrillConflict, "drill_clearance"));
  assert(!hasType(noOutsideDrillConflict, "clearance"));

  Json insideSpan = outsideSpan;
  insideSpan["traces"][2]["layer"] = 2;
  assert(hasType(scadagent::multilayer(insideSpan), "drill_clearance"));

  Json buried = blind;
  buried["vias"][0]["kind"] = "buried";
  buried["vias"][0]["fromLayer"] = 2;
  buried["vias"][0]["toLayer"] = 3;
  buried["traces"][0]["layer"] = 2;
  buried["traces"][1]["layer"] = 3;
  assert(scadagent::multilayer(buried).at("valid").get<bool>());

  Json legacy = blind;
  legacy["vias"][0].erase("kind");
  legacy["vias"][0].erase("fromLayer");
  legacy["vias"][0].erase("toLayer");
  assert(scadagent::multilayer(legacy).at("valid").get<bool>());

  mustThrow({{"width", 20},
             {"height", 20},
             {"layers", 4},
             {"vias", Json::array({{{"id", "V"},
                                    {"net", "N"},
                                    {"x", 5},
                                    {"y", 5},
                                    {"diameter", 1},
                                    {"drill", 0.4},
                                    {"kind", "blind"},
                                    {"fromLayer", 1},
                                    {"toLayer", 4}}})}});
  mustThrow({{"width", 20},
             {"height", 20},
             {"layers", 4},
             {"vias", Json::array({{{"id", "V"},
                                    {"net", "N"},
                                    {"x", 5},
                                    {"y", 5},
                                    {"diameter", 1},
                                    {"drill", 0.4},
                                    {"kind", "buried"},
                                    {"fromLayer", 1},
                                    {"toLayer", 2}}})}});
  mustThrow({{"width", 20},
             {"height", 20},
             {"layers", 4},
             {"vias", Json::array({{{"id", "V"},
                                    {"net", "N"},
                                    {"x", 5},
                                    {"y", 5},
                                    {"diameter", 1},
                                    {"drill", 0.4},
                                    {"kind", "blind"},
                                    {"fromLayer", std::uint64_t{1} << 40u},
                                    {"toLayer", 2}}})}});
  mustThrow({{"width", 20},
             {"height", 20},
             {"layers", 4},
             {"vias", Json::array({{{"id", "V"},
                                    {"net", "N"},
                                    {"x", 5},
                                    {"y", 5},
                                    {"diameter", 1},
                                    {"drill", 0.4},
                                    {"kind", "blind"},
                                    {"fromLayer", 1}}})}});
}
