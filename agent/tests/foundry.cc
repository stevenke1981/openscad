#include "../foundry/foundry.h"
#include <cassert>
#include <cmath>
#include <exception>
#include <fstream>
#include "agent.h"
#include <string>

int main()
{
  using scadagent::Json;
  using scadagent::eda::foundry;
  const auto rejects = [&](const Json& value) {
    try {
      (void)foundry(value);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  Json request{
    {"action", "select"},
    {"entry", "root.lib"},
    {"corner", "tt"},
    {"model", "ncore"},
    {"w", 1e-6},
    {"l", 0.35e-6},
    {"files",
     {{"root.lib", ".include common/params.lib\n.lib models/core.lib tt\n.lib models/core.lib ss\n"},
      {"common/params.lib", ".param vth=0.42 oxide=2.5n mobility=500\n"},
      {"models/core.lib",
       ".model ncore nmos level=54 version=4.8.2 toxe={oxide} vtho={vth} u0={mobility} lmin=0.2u "
       "lmax=0.5u wmin=0.5u wmax=4u\n"
       "+ k1=0.5 phi=0.7 gidlmod=1 egidl=0.8 agidl=0.0002 bgidl=2.1e9 cgidl=0.0002 "
       "agisl=0.0002 bgisl=2.1e9 cgisl=0.0002 egisl=0.8\n"
       ".model ncore nmos level=54 version=4.8.2 toxe=3n vtho=0.52 u0=400 lmin=0.5u "
       "lmax=1u wmin=0.5u wmax=4u\n"
       ".model pcore pmos level=54 version=4.8.2 toxe=2.8n vtho=-0.45 u0=250\n"}}}};
  const auto selected = foundry(request);
  assert(selected.at("model").at("parameters").at("vth0") == 0.42);
  assert(selected.at("model").at("parameters").at("toxe") == 2.5e-9);
  assert(selected.at("model").at("nativeCompatible") == true);
  assert(selected.at("model").at("parameters").at("agidl") == 0.0002);
  assert(selected.at("model").at("parameters").at("egidl") == 0.8);
  assert(selected.at("model").at("parameters").at("gidlmod") == 1);
  assert(selected.at("loadedFiles").size() == 3);
  auto second = request;
  second["l"] = 0.75e-6;
  assert(foundry(second).at("model").at("parameters").at("vth0") == 0.52);
  auto inspect = request;
  inspect["action"] = "inspect";
  assert(foundry(inspect).at("models").size() == 3);
  auto variation = request;
  variation["variation"] = {{"seed", 41}, {"percent", 0.05}, {"parameters", {"vth0", "u0"}}};
  const auto a = foundry(variation), b = foundry(variation);
  assert(a.at("model") == b.at("model"));
  std::ifstream exampleInput(std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" /
                             "foundry.json");
  assert(exampleInput.good());
  assert(foundry(Json::parse(exampleInput)).at("model").at("nativeCompatible") == true);
  auto bad = request;
  bad["files"].erase("models/core.lib");
  bool rejected = false;
  try {
    (void)foundry(bad);
  } catch (const std::exception&) {
    rejected = true;
  }
  assert(rejected);
  auto include = request;
  include["files"]["root.lib"] =
    ".include common/params.lib\n.lib tt\n.include models/core.lib\n.endl tt\n";
  assert(foundry(include).at("model").at("parameters").at("vth0") == 0.42);
  auto wrapped = request;
  wrapped["files"]["root.lib"] =
    ".lib tt\n.lib core\n.include common/params.lib\n.include models/core.lib\n.endl core\n.endl tt\n";
  const auto wrappedResult = foundry(wrapped);
  assert(wrappedResult.at("corner") == "TT");
  assert(wrappedResult.at("model").at("parameters").at("vth0") == 0.42);
  auto siBins = request;
  siBins["files"]["root.lib"] = ".include models/core.lib\n";
  siBins["files"]["models/core.lib"] =
    ".MoDeL ncore nmos level=54 version=4.8.2 BINUNIT=2 TOXE=2.5n VTHO=0.42 U0=500 "
    "\n   + LMIN=0.2u LMAX=0.5u WMIN=0.5u WMAX=4u LVTH0=35n\n";
  const auto siResult = foundry(siBins);
  assert(siResult.at("geometry").at("binUnit") == "metre");
  assert(std::abs(siResult.at("model").at("parameters").at("vth0").get<double>() - 0.52) < 1e-12);
  auto micron = siBins;
  micron["files"]["models/core.lib"] =
    ".model ncore nmos level=54 binunit=1 toxe=2.5n vth0=0.42 u0=500 lmin=0.2u lvth0=0.035 wvth0=0.02 "
    "pvth0=0.007\n";
  const auto scaled = foundry(micron);
  assert(scaled.at("geometry").at("binUnit") == "micron");
  assert(std::abs(scaled.at("model").at("parameters").at("vth0").get<double>() - 0.56) < 1e-12);
  auto binnedLeakage = micron;
  binnedLeakage["files"]["models/core.lib"] =
    ".model ncore nmos level=54 binunit=2 toxe=2.5n vth0=0.42 u0=500 agidl=0.0002 "
    "bgidl=2.1e9 cgidl=0.0002 egidl=0.8 lagidl=1e-11 wagidl=2e-11 pagidl=3e-18\n";
  const auto leakageResult = foundry(binnedLeakage);
  const double expectedAgidl = 0.0002 + 1e-11 / 0.35e-6 + 2e-11 / 1e-6 + 3e-18 / (0.35e-6 * 1e-6);
  assert(std::abs(leakageResult.at("model").at("parameters").at("agidl").get<double>() - expectedAgidl) <
         1e-12);
  assert(leakageResult.at("model").at("nativeCompatible") == true);
  micron["files"]["models/core.lib"] =
    ".model ncore nmos level=54 binunit=2 toxe=2.5n vth0=0.42 u0=500 lmin=0.2\n";
  assert(rejects(micron));
  assert(std::abs(siResult.at("geometry").at("bin").at("lmin").get<double>() - 0.2e-6) < 1e-20);
  assert(siResult.at("normalizedCard").get<std::string>().find("BINUNIT") == std::string::npos);
  auto cycle = request;
  cycle["files"]["root.lib"] = ".include root.lib\n";
  assert(rejects(cycle));
  auto traversal = request;
  traversal["files"]["root.lib"] = ".include ../outside.lib\n";
  assert(rejects(traversal));
  auto unsupported = request;
  std::string card = unsupported["files"]["models/core.lib"].get<std::string>();
  const auto position = card.find("+ k1=0.5 phi=0.7");
  assert(position != std::string::npos);
  card.replace(position, std::string("+ k1=0.5 phi=0.7").size(), "+ k1=0.5 phi=0.7 mystery=2");
  unsupported["files"]["models/core.lib"] = card;
  const auto unsupportedResult = foundry(unsupported);
  assert(unsupportedResult.at("model").at("nativeCompatible") == false);
  assert(unsupportedResult.at("model").at("parameters").at("mystery") == 2);
  assert(!unsupportedResult.at("diagnostics").empty());
}
