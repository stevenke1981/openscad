#include "../boardroute/boardroute.h"
#include "agent.h"
#include "../reroute/reroute.h"

#include <algorithm>
#include <cassert>
#include <exception>
#include <filesystem>
#include <fstream>

namespace {
using scadagent::Json;

Json fixture()
{
  const auto path =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "reroute.json";
  std::ifstream in(path);
  assert(in.good());
  return Json::parse(in);
}

template <typename Fn>
bool rejects(Fn&& fn)
{
  try {
    fn();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}
}  // namespace

int main()
{
  using scadagent::eda::boardroute;
  using scadagent::eda::reroute;
  auto request = fixture();
  const auto project = request.at("project");

  Json fixed{
    {"action", "preview"}, {"project", project}, {"expectedRevision", 0}, {"layers", Json::array({1})},
    {"grid", 1.0},         {"width", 0.6},       {"viaCost", 5.0}};
  assert(rejects([&] { (void)boardroute(fixed); }));

  const auto preview = reroute(request);
  assert(preview.at("valid") == true);
  assert(preview.at("project") == project);
  assert(preview.at("metadata").at("selectedRipup").size() == 2);
  assert(preview.at("metadata").at("attemptCount") >= 2);
  assert(preview.at("metadata").at("attempts")[0].at("valid") == false);
  assert(preview.at("metadata").at("attempts")[1].at("selected") == true);
  assert(preview.at("changes").size() > 1);
  assert(preview.at("changes")[0].at("collection") == "traces");
  assert(preview.at("changes")[0].at("id") == "keep");
  assert(preview.at("changes")[0].at("after").is_null());
  assert(preview.at("traces").size() >= 2);

  request["action"] = "apply";
  const auto applied = reroute(request);
  assert(applied.at("revision") == 1);
  assert(applied.at("valid") == true);
  const auto& finalTraces = applied.at("design").at("board").at("traces");
  for (const auto& trace : finalTraces) {
    assert(trace.at("id") != "wall");
    assert(trace.at("id") != "keep");
  }
  assert(std::ranges::any_of(finalTraces, [](const Json& trace) { return trace.at("id") == "fixed"; }));

  auto stale = request;
  stale["expectedRevision"] = 1;
  assert(rejects([&] { (void)reroute(stale); }));
  auto missing = request;
  missing["movable"]["traces"] = Json::array({"missing"});
  assert(rejects([&] { (void)reroute(missing); }));
  return 0;
}
