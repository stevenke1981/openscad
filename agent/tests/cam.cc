#include "cam/cam.h"
#include "x2/x2.h"
#include "agent.h"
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
}
