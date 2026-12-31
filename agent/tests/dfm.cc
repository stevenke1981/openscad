#include "agent.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include "dfm/dfm.h"
int main()
{
  using scadagent::Json;
  using scadagent::eda::dfm;
  std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() / "examples/dfm.json");
  auto args = Json::parse(file);
  const auto ok = dfm(args);
  assert(ok.at("valid") == true && ok.at("holeCount") == 1 && ok.at("checks") > 10);
  const auto fails = [](const Json& input, const std::string& code) {
    const auto result = dfm(input);
    assert(!result.at("valid").get<bool>());
    for (const auto& issue : result.at("issues"))
      if (issue.at("code") == code) return;
    throw std::runtime_error("Expected DFM violation " + code);
  };
  for (const auto *key :
       {"minEdgeMm", "minRingMm", "minDrillMm", "minMaskWebMm", "minTrackMm", "minSilkMm", "minGapMm"}) {
    auto bad = args;
    bad["rules"][key] = 4.0;
    fails(bad, key);
  }
  args["rules"]["maxAspect"] = 2;
  assert(dfm(args).at("valid") == true);
  args["rules"]["maxAspect"] = 1.9;
  fails(args, "maxAspect");
  args["silk"]["strokes"][0]["points"] = {{3, 8}, {7, 8}};
  fails(args, "silkOnOpening");
  args["rules"]["invalid"] = 0;
  try {
    (void)dfm(args);
  } catch (const std::invalid_argument&) {
    return 0;
  }
  return 1;
}
