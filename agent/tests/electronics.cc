#include "agent.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

int main(int argc, char *const *argv)
{
  using scadagent::Json;
  namespace fs = std::filesystem;
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto dir = fs::temp_directory_path() / ("agent electronics " + std::to_string(stamp));
  if (!fs::create_directory(dir)) return 1;
  const fs::path ngspice = argc == 2 ? fs::path(argv[1]) : fs::path{};
  scadagent::Session session(dir, {}, ngspice);
  const auto rejects = [&](const std::string& name, const Json& args) {
    try {
      session.call(name, args);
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
  const auto board = load("assembly.json");
  const auto assembled = session.call("pcb", board);
  assert(assembled.at("valid") == true);
  assert(assembled.at("expanded").at("pads").size() == 6);
  assert(assembled.at("bom").size() == 3);
  assert(session.call("fabricate", board).at("drill").get<std::string>().contains("X3.7300"));
  auto mos = Json::parse(R"({"width":20,"height":20,
    "placements":[{"name":"M1","footprint":"TO_92","x":10,"y":10,"nets":["gate","drain","0"]}],
    "components":[{"name":"M1","type":"M","model":"NMOS","d":"drain","g":"gate","s":"0","bulk":"0","pinMap":[2,1,3,3]}]})");
  assert(
    session.call("netlist", mos).at("netlist").get<std::string>().contains("M1 DRAIN GATE 0 0 NMOS"));
  mos["components"][0]["pinMap"] = {2, 1, 3, 1};
  assert(rejects("netlist", mos));
  auto copy = board;
  copy["components"][0]["pinMap"] = {2, 1};
  assert(rejects("netlist", copy));
  assert(rejects("fabricate", copy));
  copy["components"][0]["pinMap"] = {1, 2};
  assert(session.call("pcb", copy).at("valid") == true);
  copy["output"] = "test.cir";
  const auto exported = session.call("netlist", copy);
  assert(rejects("netlist", copy));
  assert(session.call("netlist", {{"netlist", exported.at("netlist")}}).at("netlist") ==
         exported.at("netlist"));
  assert(rejects("netlist", {{"netlist", "unsafe\n.control\nquit\n.endc\n.end\n"}}));
  assert(rejects("models", {{"type", "missing"}}));
  assert(rejects("footprints", {{"id", "missing"}}));
  copy["output"] = "test.csv";
  session.call("bom", copy);
  assert(rejects("bom", copy));
  assert(session.state().at("revision") == 2);
  std::ostringstream requests;
  requests
    << R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{}}})"
    << '\n'
    << R"({"jsonrpc":"2.0","method":"notifications/initialized"})" << '\n'
    << R"({"jsonrpc":"2.0","id":2,"method":"tools/list"})" << '\n';
  int id = 2;
  for (const auto *name : {"models", "footprints", "bom", "netlist", "pcb", "spice"}) {
    const auto args = id < 4 ? Json::object() : board;
    requests << Json{{"jsonrpc", "2.0"},
                     {"id", ++id},
                     {"method", "tools/call"},
                     {"params", {{"name", name}, {"arguments", args}}}}
                  .dump()
             << '\n';
  }
  std::istringstream input(requests.str());
  std::ostringstream output;
  assert(scadagent::serve(input, output, session) == 0);
  std::istringstream lines(output.str());
  std::string line;
  int received = 0;
  while (std::getline(lines, line)) {
    const auto reply = Json::parse(line);
    const auto& result = reply.at("result");
    ++received;
    if (received == 2) assert(result.at("tools") == session.call("help", Json::object()).at("tools"));
    if (received >= 3) assert(result.at("isError") == (received == 8 && ngspice.empty()));
    if (received == 8 && !ngspice.empty())
      assert(result.at("structuredContent").at("voltages").at("mid") == 2.5);
  }
  assert(received == 8);

  for (const auto *design : {"assembly.json", "amplifier.json", "transistors.json", "rc.json"}) {
    const auto generated = session.call("netlist", load(design));
    assert(session.call("netlist", {{"netlist", generated.at("netlist")}}) == generated);
  }
  if (!ngspice.empty()) {
    const auto devices = session.call("spice", load("transistors.json")).at("voltages");
    // Level-1 triode equation with a 1k load: (5-v) = (4v - v^2/2).
    assert(std::abs(devices.at("nmos_out").get<double>() - (5 - std::sqrt(15.0))) < 1e-4);
    assert(std::abs(devices.at("pmos_out").get<double>() - std::sqrt(15.0)) < 1e-4);
    assert(devices.at("npn_out") < 1 && devices.at("pnp_out") > 4);
    const auto rc = session.call("spice", load("rc.json"));
    const auto v = rc.at("voltages").at("out").get<double>();
    assert(std::abs(v - (1 - std::exp(-5.0))) < 0.002);
    assert(rc.at("samples").size() > 5);
    const auto amp = session.call("spice", load("amplifier.json"));
    assert(std::abs(amp.at("voltages").at("out").get<double>() - 2.0) < 0.001);
    const auto diode = session.call(
      "spice",
      {{"netlist",
        "diode\nV1 a 0 5\nR1 a b 1k\nD1 b 0 DIODE\n.model DIODE D(Is=1e-14 N=1)\n.op\n.end\n"}});
    const auto drop = diode.at("voltages").at("b").get<double>();
    assert(drop > 0.50 && drop < 0.85);
  }
  fs::remove_all(dir);
}
