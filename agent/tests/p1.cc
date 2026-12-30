#include "agent.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>

int main(int argc, char *const *argv)
{
  namespace fs = std::filesystem;
  using scadagent::Json;
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto root = fs::temp_directory_path() / ("p1 circuit " + std::to_string(stamp));
  if (!fs::create_directory(root)) return 1;
  const fs::path simulator = argc == 2 ? fs::path(argv[1]) : fs::path{};
  scadagent::Session session(root, {}, simulator);
  const auto rejects = [&](const std::string& tool, const Json& args) {
    try {
      session.call(tool, args);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  const auto examples = fs::path(__FILE__).parent_path().parent_path() / "examples";
  const auto load = [&](const std::string& file) {
    std::ifstream input(examples / file);
    return Json::parse(input);
  };
  const auto board = load("multilayer.json");
  assert(session.call("erc", board).at("valid") == true);
  assert(session.call("drc", board).at("valid") == true);
  const auto render = session.call("schematic", board);
  assert(render.at("svg").get<std::string>().contains("R1"));
  const auto fabricated = session.call("fabricate", board);
  assert(fabricated.at("copperLayers").size() == 4);
  auto blocked = board;
  blocked["rules"] = {{"minTrace", 0.7}};
  assert(session.call("drc", blocked).at("valid") == false);
  assert(rejects("netlist", blocked));
  assert(rejects("fabricate", blocked));
  auto write = board;
  write["output"] = "four";
  std::ofstream(root / "four.gbl") << "keep";
  assert(rejects("fabricate", write));
  assert(!fs::exists(root / "four.gtl") && !fs::exists(root / "four.g2"));
  write["output"] = "working";
  assert(session.call("fabricate", write).at("files").size() == 6);
  assert(fs::file_size(root / "working.g3") > 40);
  const auto card = ".model LOCAL_D D(IS=1e-12 N=1.5)";
  const auto custom = session.call("vendors", {{"card", card}});
  assert(custom.at("model").at("name") == "LOCAL_D");
  assert(rejects("vendors", {{"card", ".model BAD D(IS=1)\n.control"}}));
  auto diode = Json::parse(R"({"components":[{"type":"V","name":"V1","a":"a","b":"0","value":1},
      {"type":"R","name":"R1","a":"a","b":"b","value":1000},
      {"type":"D","name":"D1","model":"LOCAL_D","a":"b","b":"0"}]})");
  diode["components"][2]["modelCard"] = card;
  const auto roundtrip = [&](const Json& design) {
    const auto original = session.call("netlist", design);
    assert(session.call("netlist", {{"netlist", original.at("netlist")}}) == original);
  };
  roundtrip(diode);
  diode["components"][2]["model"] = "DIODE";
  assert(rejects("netlist", diode));
  diode["components"][2].erase("modelCard");
  diode["components"][2]["model"] = "NEX_BAT54";
  roundtrip(diode);
  auto devices = load("transistors.json");
  for (auto& part : devices["components"]) {
    if (!part.contains("model")) continue;
    auto& model = part["model"];
    if (model == "NPN") model = "ON_2N3904";
    else if (model == "PNP") model = "ON_2N3906";
    else if (model == "NMOS") model = "AOS_AO3400A";
    else if (model == "PMOS") model = "AOS_AO3401A";
  }
  roundtrip(devices);
  auto ac = load("rc.json");
  ac.erase("step");
  ac.erase("steps");
  ac["components"][0]["ac"] = 1;
  ac["sweep"] = {{"type", "ac"}, {"scale", "dec"}, {"points", 10}, {"start", 10}, {"stop", 10000}};
  roundtrip(ac);
  auto dc = board;
  dc["sweep"] = {{"type", "dc"}, {"source", "V1"}, {"start", 0}, {"stop", 5}, {"step", 0.5}};
  roundtrip(dc);
  for (const auto *file : {"pulse.json", "sine.json"}) roundtrip(load(file));
  const Json samples = Json::parse(R"({"analysis":"tran","samples":[{"time":0,"voltages":{"out":0}},
    {"time":1,"voltages":{"out":2}}],"output":"test.html"})");
  session.call("waveform", samples);
  assert(fs::file_size(root / "test.html") > 1024);
  assert(rejects("waveform", samples));
  if (!simulator.empty()) {
    const auto drop = session.call("spice", diode).at("voltages").at("b").get<double>();
    assert(drop > 0 && drop < 0.5);
    const auto transistors = session.call("spice", devices);
    assert(transistors.at("voltages").at("npn_out") < 1);
    assert(transistors.at("voltages").at("pnp_out") > 4);
    assert(transistors.at("voltages").at("nmos_out") < 1);
    assert(transistors.at("voltages").at("pmos_out") > 4);
    const auto response = session.call("spice", ac);
    const auto& sample = response.at("samples").at(10);
    assert(std::abs(sample.at("frequency").get<double>() - 100) < 1e-6);
    assert(std::abs(sample.at("voltages").at("out").at("magnitude").get<double>() - 0.846733) < 1e-5);
    assert(std::abs(sample.at("voltages").at("out").at("phase").get<double>() + 32.142) < 0.01);
    const auto sweep = session.call("spice", dc);
    assert(sweep.at("boardChecked") == true && sweep.at("samples").size() == 11);
    assert(sweep.at("samples").back().at("voltages").at("mid") == 2.5);
    for (const auto *file : {"pulse.json", "sine.json"}) {
      const auto result = session.call("spice", load(file));
      assert(result.at("samples").size() > 2);
      assert(session.call("waveform", result).at("summary").at("analysis") == "tran");
    }
    ac["output"] = "response.html";
    assert(session.call("waveform", ac).at("output") == "response.html");
  } else assert(rejects("waveform", ac));
  fs::remove_all(root);
}
