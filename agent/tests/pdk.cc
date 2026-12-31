#include "../bsim/bsim.h"
#include "agent.h"
#include "../pdk/pdk.h"

#include <cassert>
#include <exception>
#include <fstream>
#include <filesystem>
#include <string>
#include <utility>

namespace {

constexpr char source[] =
  ".param global_tox=2.4n\n"
  ".lib tt\n"
  ".param gate_u0=600 vth=0.42 tox={global_tox}\n"
  ".model ndev nmos (level=54 version=4.8.2 vth0={vth} u0={gate_u0}\n"
  "+ tox={tox} k1=0.5 phi=0.7 rdsw=80)\n"
  ".model pdev pmos level=54 version=4.8.2 vth0=-0.48 u0=250 tox=2.6n\n"
  ".endl TT\n"
  ".lib ss\n"
  ".param gate_u0=400 vth=0.58\n"
  ".model ndev nmos level=54 version=4.8.2 vth0={vth} u0={gate_u0} tox=3n ua=1e-9\n"
  ".endl ss\n";

scadagent::Json request(std::string corner, std::string model = "ndev")
{
  return {
    {"action", "select"}, {"card", source}, {"corner", std::move(corner)}, {"model", std::move(model)}};
}

bool rejects(const scadagent::Json& args)
{
  try {
    (void)scadagent::eda::pdk(args);
  } catch (const std::exception&) {
    return true;
  }
  return false;
}

}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::pdk;
  const Json tt = pdk(request("tt"));
  assert(tt.at("corner") == "TT");
  assert(tt.at("model").at("name") == "NDEV");
  assert(tt.at("model").at("type") == "nmos");
  assert(tt.at("model").at("level") == 54);
  assert(tt.at("model").at("parameters").at("vth0") == 0.42);
  assert(tt.at("model").at("parameters").at("u0") == 600);
  assert(tt.at("model").at("parameters").at("tox") == 2.4e-9);
  assert(tt.at("model").at("nativeCompatible") == false);
  assert(tt.at("model").at("parameters").at("rdsw") == 80);
  assert(tt.at("unsupportedNativeParameters") == Json::array({"rdsw"}));
  assert(tt.at("normalizedCard").get<std::string>().find(".model NDEV NMOS") == 0);
  const Json bsim = scadagent::eda::bsim(
    {{"action", "inspect"}, {"model", {{"card", tt.at("normalizedCard")}}}}, {}, {});
  assert(bsim.at("model").at("parameters").at("vth0") == 0.42);

  const Json ss = pdk(request("SS"));
  assert(ss.at("model").at("parameters").at("vth0") == 0.58);
  assert(ss.at("model").at("parameters").at("u0") == 400);
  auto overridden = request("tt");
  overridden["overrides"] = {{"vth", 0.47}, {"gate_u0", 500}};
  const Json changed = pdk(overridden);
  assert(changed.at("model").at("parameters").at("vth0") == 0.47);
  assert(changed.at("model").at("parameters").at("u0") == 500);
  const Json pmos = pdk(request("tt", "pdev"));
  assert(pmos.at("model").at("type") == "pmos");
  const auto examplePath =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "pdk.json";
  std::ifstream exampleInput(examplePath);
  assert(exampleInput.good());
  const Json example = pdk(Json::parse(exampleInput));
  assert(example.at("model").at("nativeCompatible") == true);
  assert(example.at("model").at("parameters").at("tox") == 2.4e-9);

  auto typo = request("tt");
  typo["overrides"] = {{"vtth", 0.5}};
  assert(rejects(typo));
  auto missingCorner = Json{{"card", source}, {"model", "ndev"}};
  assert(rejects(missingCorner));
  auto ambiguous = request("tt");
  ambiguous.erase("model");
  assert(rejects(ambiguous));
  auto include = Json{{"card", ".include outside.lib\n"}, {"model", "x"}};
  assert(rejects(include));
  auto subckt = Json{{"card", ".subckt evil d g s\n"}, {"model", "x"}};
  assert(rejects(subckt));
  auto wrongEnd =
    Json{{"card", ".lib tt\n.model m nmos level=54 version=4.8.2 vth0=.5 u0=600 tox=3n\n.endl ss\n"},
         {"corner", "tt"},
         {"model", "m"}};
  assert(rejects(wrongEnd));
  auto cyclic =
    Json{{"card", ".param a={b} b={a}\n.model m nmos level=54 version=4.8.2 vth0={a} u0=600 tox=3n\n"},
         {"model", "m"}};
  assert(rejects(cyclic));
  auto divzero =
    Json{{"card", ".param a={1/0}\n.model m nmos level=54 version=4.8.2 vth0={a} u0=600 tox=3n\n"},
         {"model", "m"}};
  assert(rejects(divzero));
  auto noExternal =
    Json{{"card", ".lib tt\n.model m nmos level=54 version=4.8.2 vth0=.5 u0=600 tox=3n\n.endl tt\n"},
         {"corner", "tt"},
         {"model", "m"},
         {"path", "evil.lib"}};
  assert(rejects(noExternal));
}
