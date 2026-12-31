#include "agent.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include "x2/x2.h"
int main()
{
  using scadagent::Json;
  using scadagent::eda::x2;
  std::ifstream file(std::filesystem::path(__FILE__).parent_path().parent_path() / "examples/x2.json");
  auto input = Json::parse(file);
  const auto doc = x2(input);
  assert(x2(input) == doc);
  const auto copper = doc.at("gerber").get<std::string>();
  for (const auto *token :
       {"%TF.FileFunction,Copper,L1,Top*%", "%TF.FilePolarity,Positive*%",
        "%TA.AperFunction,ComponentPad*%", "%TA.AperFunction,SMDPad,CuDef*%", "%TO.P,R1,2*%",
        "%TO.N,DATA*%", "G36*", "G37*", "%TD*%", "X4000000Y8000000D03*"})
    assert(copper.contains(token));
  assert(copper.ends_with("M02*\n"));
  auto layer = input;
  layer["layer"] = 2;
  assert(x2(layer).at("fileFunction") == "Copper,L2,Inr");
  layer["layer"] = 4;
  assert(x2(layer).at("fileFunction") == "Copper,L4,Bot");
  for (const auto *type : {"mask", "profile", "silk", "paste"}) {
    auto a = input;
    a["kind"] = type;
    const auto result = x2(a);
    assert(result.at("objectCount") > 0);
    if (a.at("kind") == "mask")
      assert(result.at("filePolarity") == "Negative" &&
             result.at("gerber").get<std::string>().contains("C,1.700000"));
    if (a.at("kind") == "profile") assert(result.at("gerber").get<std::string>().contains("C,0.100000"));
    if (a.at("kind") == "paste") assert(result.at("objectCount") == 2);
  }
  auto bad = input;
  bad["rules"]["minTrackMm"] = 0.5;
  assert(!x2(bad).contains("gerber"));
  input["board"]["pads"][0]["name"] = "D%*.1";
  try {
    (void)x2(input);
  } catch (const std::invalid_argument&) {
    return 0;
  }
  return 1;
}
