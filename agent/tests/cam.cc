#include "cam/cam.h"
#include "x2/x2.h"
#include "agent.h"
#include <algorithm>
#include <cassert>
#include <filesystem>
#include <fstream>
#include <string>
int main()
{
  using scadagent::Json;
  using scadagent::eda::cam;
  using scadagent::eda::x2;
  const auto root = std::filesystem::path(__FILE__).parent_path().parent_path() / "examples";
  std::ifstream fixture(root / "cam.json"), source(root / "x2.json");
  const auto example = Json::parse(fixture);
  const auto result = cam(example);
  assert(result.at("valid") == true && result.at("objectCount") == 3);
  assert(result.at("attributes")[1].at("pin") == "R1,1");
  auto input = Json::parse(source);
  for (const auto *kind : {"copper", "mask", "paste", "silk", "profile"}) {
    input["kind"] = kind;
    const auto exportLayer = x2(input);
    const auto layer = exportLayer.at("gerber").get<std::string>();
    const auto report = cam({{"gerber", layer}, {"reference", layer}});
    assert(report.at("valid") == true && report.at("compared") == true);
    assert(report.at("objectCount") == exportLayer.at("objectCount"));
    assert(report.at("fileFunction") == exportLayer.at("fileFunction"));
    assert(report.at("regions").size() == exportLayer.at("regions").size());
    if (input["kind"] == "copper") {
      auto open = layer;
      open.erase(open.find("G37*"), 4);
      assert(!cam({{"gerber", open}}).at("valid").get<bool>());
    }
  }
  const auto ref = example.at("gerber").get<std::string>();
  for (const auto *key : {"X2000000", "CLK", "1.200000", "R1,1"}) {
    auto changed = ref;
    changed[changed.find(key) + 1] = '7';
    assert(cam({{"gerber", changed}, {"reference", ref}}).at("valid") == false);
  }
  for (const auto *key : {"M02*", "%MOMM*%", "%TD*%", "D10*", "D02*"}) {
    auto bad = ref;
    bad.erase(bad.find(key), std::string(key).size());
    assert(cam({{"gerber", bad}}).at("valid") == false);
  }
  assert(cam({{"gerber", ref + "D10*"}}).at("valid") == false);

  const std::string extended =
    "%TF.FileFunction,Copper,L1,Top*%\n%TF.FilePolarity,Positive*%\n%TF.GenerationSoftware,OpenSCAD,"
    "Agent,1*%\n"
    "%TF.Part,Single*%\n%FSLAX46Y46*%\n%MOMM*%\n"
    "%TA.AperFunction,SMDPad,CuDef*%\n%TA.AperTol,0.01,0.02*%\n%ADD10R,1X2*%\n%TD*%\n"
    "%TA.AperFunction,ComponentPad*%\n%ADD11O,0.8X1.6*%\n%TD*%\n"
    "%TA.AperFunction,Conductor*%\n%ADD12C,0.2*%\n%TD*%\n%LPD*%\nG04 generated arc "
    "fixture*\nG01*\nG75*\n"
    "D12*%TO.N,ARCNET*%X1000000Y1000000D02*G03X2000000Y1000000I500000J0D01*"
    "G02X1000000Y1000000I-500000J0D01*%TD*%\n"
    "%LPC*%D10*%TO.N,PADNET*%%TO.CRot,90*%X3000000Y3000000D03*%TD*%\n"
    "D11*%TO.N,PADNET*%X4000000Y3000000D03*%TD*%\nM02*\n";
  const auto extendedResult = cam({{"gerber", extended}});
  assert(extendedResult.at("valid") == true);
  assert(extendedResult.at("fileAttributes").at("Part")[0] == "Single");
  assert(extendedResult.at("artwork").at("strokes").size() == 1);
  assert(extendedResult.at("artwork").at("strokes")[0].at("points").size() > 10);
  double arcY = 1000;
  for (const auto& point : extendedResult.at("artwork").at("strokes")[0].at("points"))
    arcY = std::min(arcY, point[1].get<double>());
  assert(arcY < 0.6);
  assert(extendedResult.at("artwork").at("flashes")[0].at("shape") == "R");
  assert(extendedResult.at("artwork").at("flashes")[1].at("shape") == "O");
  assert(extendedResult.at("artwork").at("flashes")[0].at("polarity") == "clear");
  assert(extendedResult.at("artwork").at("flashes")[0].at("apertureAttributes").contains("AperTol"));
  auto changed = extended;
  changed.replace(changed.find("Single"), 6, "Array");
  assert(cam({{"gerber", changed}, {"reference", extended}}).at("valid") == false);
  auto malformed = extended;
  malformed.erase(malformed.find("%TO.CRot"), 1);
  assert(cam({{"gerber", malformed}}).at("valid") == false);
  auto badArc = extended;
  const auto endArc = badArc.find("X2000000Y1000000I500000J0D01");
  assert(endArc != std::string::npos);
  badArc.replace(endArc, std::string("X2000000Y1000000I500000J0D01").size(),
                 "X2000000Y2000000I500000J0D01");
  assert(cam({{"gerber", badArc}}).at("valid") == false);
}
