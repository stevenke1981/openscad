#include "agent.h"
#include <cassert>
#include <exception>
#include <filesystem>
#include <string>
using scadagent::Json;
int main()
{
  scadagent::Session session(std::filesystem::current_path(), {});
  const Json request{
    {"action", "analyze"}, {"er", 4.2}, {"width", 0.25}, {"height", 0.18}, {"thickness", 0.035}};
  const Json task{{"name", "impedance"}, {"arguments", request}};
  const auto before = session.state();
  const auto single = session.call("impedance", request);
  const auto multi = session.call("batch", {{"requests", Json::array({task, task})}});
  assert(multi.at("valid") == true && multi.at("results") == Json::array({single, single}));
  for (const auto *name : {"batch", "write", "live", "scope", "spice", "render", "mcp", "eda"}) {
    auto bad = task;
    bad["name"] = name;
    bool rejected = false;
    try {
      session.call("batch", {{"requests", Json::array({task, bad})}});
    } catch (const std::exception& e) {
      rejected = std::string(e.what()).contains("batch[1]");
    }
    assert(rejected);
  }
  auto tooMany = Json::array();
  for (int i = 0; i < 65; ++i) tooMany.push_back(task);
  bool rejected = false;
  try {
    session.call("batch", {{"requests", tooMany}});
  } catch (const std::exception&) {
    rejected = true;
  }
  assert(rejected && session.state() == before);
}
