#include "../process/process.h"

#include <cassert>
#include <exception>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include "agent.h"
#include <utility>

namespace {
constexpr char source[] =
  ".lib tt\n"
  ".model ncore nmos level=54 version=4.8.2 toxe=2.5n vtho=0.42 u0=500 lmin=0.2u lmax=0.5u wmin=0.5u "
  "wmax=4u\n"
  "+ k1=0.5 phi=0.7\n"
  ".model ncore nmos level=54 version=4.8.2 toxe=3n vtho=0.5 u0=400 lmin=0.5u lmax=1u wmin=0.5u "
  "wmax=4u\n"
  ".model pcore pmos level=54 version=4.8.2 toxe=2.8n vtho=-0.45 u0=250\n"
  ".endl tt\n"
  ".lib ss\n.model ncore nmos level=49 version=3.3.0 tox=3n vtho=0.6 u0=350 lmin=0.2u lmax=1u\n.endl "
  "ss\n";

bool rejects(const scadagent::Json& args)
{
  try {
    (void)scadagent::eda::process(args);
  } catch (const std::exception&) {
    return true;
  }
  return false;
}

scadagent::Json req(std::string model, std::string corner, double w, double l)
{
  return {{"action", "select"},          {"card", source}, {"model", std::move(model)},
          {"corner", std::move(corner)}, {"w", w},         {"l", l}};
}
}  // namespace

int main(int argc, char *const *argv)
{
  using scadagent::Json;
  using scadagent::eda::process;
  const auto selected = process(req("ncore", "tt", 1e-6, 0.35e-6));
  assert(selected.at("model").at("name") == "NCORE");
  assert(selected.at("model").at("level") == 54);
  assert(selected.at("model").at("parameters").at("toxe") == 2.5e-9);
  assert(selected.at("model").at("parameters").at("vth0") == 0.42);
  assert(selected.at("model").at("parameters").at("phi") == 0.7);
  assert(!selected.at("model").at("parameters").contains("version"));
  assert(selected.at("model").at("nativeCompatible") == true);
  assert(selected.at("geometry").at("bin").at("lmax") == 0.5e-6);
  assert(selected.at("normalizedCard").get<std::string>().find("TOXE=2.5e-09") != std::string::npos);

  assert(selected.at("bsimModel").at("parameters").at("toxe") == 2.5e-9);
  const auto second = process(req("ncore", "tt", 1e-6, 0.75e-6));
  assert(second.at("model").at("parameters").at("vth0") == 0.5);
  const auto pmos = process(req("pcore", "tt", 2e-6, 0.35e-6));
  assert(pmos.at("model").at("type") == "pmos");
  const auto bsim3 = process(req("ncore", "ss", 1e-6, 0.35e-6));
  assert(bsim3.at("model").at("level") == 49);
  assert(bsim3.at("model").at("parameters").at("tox") == 3e-9);
  const auto examplePath =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "process.json";
  std::ifstream exampleInput(examplePath);
  assert(exampleInput.good());
  assert(process(Json::parse(exampleInput)).at("model").at("nativeCompatible") == true);

  auto const noBin = req("ncore", "tt", 1e-6, 2e-6);
  assert(rejects(noBin));
  auto noCorner = req("ncore", "", 1e-6, 0.35e-6);
  noCorner.erase("corner");
  assert(rejects(noCorner));
  auto ambiguous = req("", "tt", 1e-6, 0.35e-6);
  ambiguous.erase("model");
  assert(rejects(ambiguous));
  auto include = req("ncore", "tt", 1e-6, 0.35e-6);
  include["card"] = std::string(".include outside.lib\n") + source;
  assert(rejects(include));
  auto const overlap = req("ncore", "tt", 1e-6, 0.5e-6);
  assert(rejects(overlap));

  if (argc > 1) {
    for (int i = 1; i < argc; ++i) {
      std::ifstream input(argv[i]);
      if (!input) throw std::runtime_error("cannot open local ngspice example");
      const std::string card((std::istreambuf_iterator<char>(input)), {});
      const auto local = process({{"card", card}, {"model", "n1"}, {"w", 1e-6}, {"l", 0.35e-6}});
      if (i == argc - 1 && std::string(argv[i]).find("482") != std::string::npos)
        assert(local.at("model").at("nativeCompatible") == false);
      assert(local.at("normalizedCard").get<std::string>().find(".model N1 NMOS") == 0);
    }
  }
  (void)Json{};
}
