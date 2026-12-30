#include "agent.h"
#include <string>
#include <exception>
#include <filesystem>

#include <cassert>
#include <chrono>
#include <fstream>

int main()
{
  namespace fs = std::filesystem;
  using scadagent::Json;
  const auto dir =
    fs::temp_directory_path() /
    ("agent-session-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!fs::create_directory(dir)) return 1;
  scadagent::Session session(dir, {});
  const auto rejects = [&](const std::string& name, const Json& args) {
    try {
      session.call(name, args);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  assert(session.call("doctor", Json::object()).at("ok") == false);
  const Json first{{"path", "part.scad"}, {"scad", "cube();"}};
  assert(session.call("write", first).at("revision") == 1);
  assert(rejects("write", first));
  assert(rejects("write", {{"path", "../part.scad"}, {"scad", ""}}));
  assert(rejects("write", {{"path", "NUL.scad"}, {"scad", ""}}));
  assert(rejects("update", {{"path", "part.scad"}, {"expected", "wrong"}, {"scad", ""}}));
  assert(session.call("read", {{"path", "part.scad"}}) == first);
  const Json next{{"path", "part.scad"}, {"expected", "cube();"}, {"scad", "sphere();"}};
  assert(session.call("update", next).at("revision") == 2);
  assert(session.call("read", {{"path", "part.scad"}}).at("scad") == "sphere();");
  std::ifstream example(fs::path(__FILE__).parent_path().parent_path() / "examples/divider.json");
  auto board = Json::parse(example);
  assert(session.call("simulate", board).at("voltages").at("MID") == 2.5);
  auto broken = board;
  broken["traces"].erase(0);
  assert(rejects("simulate", broken));
  broken = board;
  broken["components"][0]["a"] = "MID";
  assert(!session.call("pcb", broken).at("valid").get<bool>());
  assert(rejects("simulate", broken));
  assert(rejects("fabricate", broken));
  std::ofstream(dir / "part.gko") << "keep";
  board["output"] = "part";
  assert(rejects("fabricate", board));
  assert(!fs::exists(dir / "part.gtl") && fs::file_size(dir / "part.gko") == 4);
  assert(session.state().at("revision") == 2);
  fs::remove_all(dir);
}
