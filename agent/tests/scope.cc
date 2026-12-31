#include "live/scope.h"
#include <cassert>
#include <exception>
#include "agent.h"

int main()
{
  using scadagent::Json;
  using scadagent::live::updateScope;
  const auto test = Json::parse(
    R"json({"action":"publish","expectedRevision":0,"signal":"V(a)","result":{"analysis":"tran","samples":[{"time":0,"voltages":{"a":0},"currents":{"r":0}},{"time":1,"voltages":{"a":1},"currents":{"r":0.001}}]}})json");
  const auto state = updateScope(nullptr, test);
  assert(state.at("index") == 0 && state.at("revision") == 1);
  const Json select{{"action", "select"}, {"expectedRevision", 1}, {"signal", "I(r)"}, {"index", 1}};
  const auto next = updateScope(state, select);
  assert(next.at("cursor").at("value") == 0.001 && next.at("cursor").at("unit") == "A" &&
         next.at("revision") == 2);
  assert(next.at("samples") == state.at("samples"));
  const auto rejects = [](const Json& before, const Json& request) {
    try {
      (void)updateScope(before, request);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  assert(rejects(next, select));
  for (const auto& index : Json::array({-1, 1.2, 2, true})) {
    auto invalid = select;
    invalid["index"] = index;
    assert(rejects(state, invalid));
  }
  auto invalid = test;
  invalid["result"]["samples"][1]["time"] = 0;
  assert(rejects(nullptr, invalid));
  invalid = test;
  invalid["result"]["samples"][1]["currents"].erase("r");
  assert(rejects(nullptr, invalid));
  invalid = test;
  invalid["signal"] = "V(missing)";
  assert(rejects(nullptr, invalid));
}
