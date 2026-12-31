#include "../eda/readback.h"
#include "../multilayer/factory.h"
#include "agent.h"

#include <cassert>
#include <iostream>
#include <string>

namespace {

void replaceOnce(std::string& text, const std::string& before, const std::string& after)
{
  const auto position = text.find(before);
  assert(position != std::string::npos);
  text.replace(position, before.size(), after);
}

scadagent::Json makeArgs()
{
  using scadagent::Json;
  const Json board = {
    {"width", 10.0},
    {"height", 8.0},
    {"layers", 2},
    {"pads",
     Json::array({Json{{"name", "P1.1"}, {"net", "top"}, {"x", 2.0}, {"y", 2.0}, {"diameter", 1.0}},
                  Json{{"name", "P2.1"},
                       {"net", "gnd"},
                       {"x", 5.0},
                       {"y", 5.0},
                       {"diameter", 1.6},
                       {"drill", 0.8}}})},
    {"traces",
     Json::array({Json{{"net", "top"}, {"width", 0.3}, {"points", {{2.0, 2.0}, {4.0, 2.0}}}}})},
    {"vias",
     Json::array({Json{{"net", "gnd"}, {"x", 7.0}, {"y", 5.0}, {"diameter", 1.2}, {"drill", 0.6}}})}};
  const Json placements = Json::array({Json{{"name", "R1"},
                                            {"footprint", "AXIAL_10"},
                                            {"value", "1k"},
                                            {"x", 5.0},
                                            {"y", 5.0},
                                            {"rotation", 90}}});
  const Json bom = Json::array({Json{{"name", "R1"}, {"footprint", "AXIAL_10"}, {"value", "1k"}}});
  const auto files = scadagent::multilayerFiles(board);
  std::string bomCsv = "Reference,Footprint,Value\r\n\"R1\",\"AXIAL_10\",\"1k\"\r\n";
  return {{"board", board},
          {"expected", {{"bom", bom}, {"pnp", placements}}},
          {"artifacts",
           {{"copperLayers", files.at("copperLayers")},
            {"outline", files.at("outline")},
            {"drill", files.at("drill")},
            {"bom", bomCsv},
            {"pnp", scadagent::eda::pnpCsv(placements)}}}};
}

bool artifactValid(const scadagent::Json& result, const std::string& name)
{
  for (const auto& item : result.at("checks"))
    if (item.at("artifact") == name) return item.at("valid").get<bool>();
  return false;
}

}  // namespace

int main()
{
  using scadagent::Json;
  const Json singleBoard = {
    {"width", 10.0},
    {"height", 8.0},
    {"pads",
     Json::array({Json{{"name", "P1"}, {"net", "top"}, {"x", 2.0}, {"y", 2.0}, {"diameter", 1.0}}})},
    {"traces",
     Json::array({Json{{"net", "top"}, {"width", 0.3}, {"points", {{2.0, 2.0}, {4.0, 2.0}}}}})}};
  const std::string singleCopper =
    "%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\n%ADD10C,1.000000*%\n%ADD11C,0.300000*%\n"
    "D10*\nX2000000Y2000000D03*\nD11*\nX2000000Y2000000D02*\nX4000000Y2000000D01*\nM02*\n";
  const std::string singleOutline =
    "%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\n%ADD10C,0.100000*%\nD10*\n"
    "X0Y0D02*\nX10000000Y0D01*\nX10000000Y8000000D01*\nX0Y8000000D01*\nX0Y0D01*\nM02*\n";
  const std::string noDrills = "M48\nMETRIC,TZ\n%\nG90\nG05\nM30\n";
  const auto single = scadagent::eda::readback(
    Json{{"board", singleBoard},
         {"artifacts", {{"copper", singleCopper}, {"outline", singleOutline}, {"drill", noDrills}}}});
  assert(single.at("valid").get<bool>());

  const auto args = makeArgs();
  const auto result = scadagent::eda::readback(args);
  if (!result.at("valid").get<bool>()) std::cerr << result.dump(2) << '\n';
  assert(result.at("valid").get<bool>());
  assert(artifactValid(result, "copperLayer1"));
  assert(artifactValid(result, "copperLayer2"));
  assert(artifactValid(result, "outline"));
  assert(artifactValid(result, "drill"));
  assert(artifactValid(result, "bom"));
  assert(artifactValid(result, "pnp"));

  auto tampered = args;
  std::string gerber = tampered["artifacts"]["copperLayers"][0].get<std::string>();
  replaceOnce(gerber, "X2000000Y2000000D03*", "X3000000Y2000000D03*");
  tampered["artifacts"]["copperLayers"][0] = gerber;
  const auto gerberResult = scadagent::eda::readback(tampered);
  assert(!gerberResult.at("valid").get<bool>());
  assert(!artifactValid(gerberResult, "copperLayer1"));

  tampered = args;
  std::string drill = tampered["artifacts"]["drill"].get<std::string>();
  replaceOnce(drill, "X5.0000Y5.0000", "X5.0100Y5.0000");
  tampered["artifacts"]["drill"] = drill;
  assert(!scadagent::eda::readback(tampered).at("valid").get<bool>());

  tampered = args;
  std::string bom = tampered["artifacts"]["bom"].get<std::string>();
  replaceOnce(bom, "AXIAL_10", "HEADER_2");
  tampered["artifacts"]["bom"] = bom;
  assert(!scadagent::eda::readback(tampered).at("valid").get<bool>());

  tampered = args;
  std::string pnp = tampered["artifacts"]["pnp"].get<std::string>();
  replaceOnce(pnp, "5.000000", "6.000000");
  tampered["artifacts"]["pnp"] = pnp;
  assert(!scadagent::eda::readback(tampered).at("valid").get<bool>());

  tampered = args;
  std::string unsupported = tampered["artifacts"]["outline"].get<std::string>();
  replaceOnce(unsupported, "%MOMM*%", "%MOMM*%\nG02*");
  tampered["artifacts"]["outline"] = unsupported;
  const auto unsupportedResult = scadagent::eda::readback(tampered);
  assert(!unsupportedResult.at("valid").get<bool>());
  assert(!artifactValid(unsupportedResult, "outline"));
  return 0;
}
