#include "agent.h"
#include <exception>
#include "eda/project.h"
#include "shove/shove.h"

#include <cassert>
#include <stdexcept>
#include <string>

namespace {
using scadagent::Json;
Json current;
Json lastExecution;
}  // namespace

namespace scadagent::eda {
Json execute(const Json& request)
{
  lastExecution = request;
  if (request.at("action") == "inspect") return current;
  if (request.at("expectedRevision") != 7) throw std::invalid_argument("stale revision");
  return {{"project", request.at("project")},
          {"revision", 8},
          {"valid", true},
          {"report", Json::object()},
          {"delta", Json::array()}};
}
}  // namespace scadagent::eda

namespace scadagent {
Json pcb(const Json& board)
{
  return {{"expanded", board}};
}
}  // namespace scadagent

int main()
{
  using scadagent::Json;
  using scadagent::eda::shove;
  const Json project{{"id", "shove-test"}};
  current = {{"project", project},
             {"revision", 7},
             {"valid", true},
             {"design", Json{{"board", Json{{"width", 30}, {"height", 20}, {"clearance", 0.2}}}}},
             {"report", {{"assembly", {{"width", 30}, {"height", 20}, {"clearance", 0.2}}}}}};
  const auto request = [&](const std::string& action) {
    return Json{{"action", action}, {"project", project}, {"expectedRevision", 7},      {"id", "new"},
                {"net", "A"},       {"width", 0.5},       {"points", {{2, 5}, {18, 5}}}};
  };

  current["design"]["board"]["traces"] =
    Json::array({{{"id", "blocker"}, {"net", "B"}, {"width", 0.5}, {"points", {{10, 2}, {10, 8}}}}});
  const auto preview = shove(request("preview"));
  assert(preview.at("valid") == true);
  assert(preview.at("pushed") == Json::array({"blocker"}));
  assert(preview.at("changes").size() == 2);
  assert(preview.at("trace").at("points") == Json({{2, 5}, {18, 5}}));
  const auto& pushed = preview.at("changes").at(1).at("after").at("points");
  assert(pushed.at(0) == Json({10, 2}));
  assert(pushed.back() == Json({10, 8}));
  assert(lastExecution.at("action") == "preview");
  assert(lastExecution.at("changes").size() == 2);

  current["design"]["board"]["traces"].push_back(
    {{"id", "chain"}, {"net", "C"}, {"width", 0.5}, {"points", {{4, 10}, {16, 10}}}});
  const auto chain = shove(request("preview"));
  assert(chain.at("pushed") == Json::array({"blocker"}));
  assert(chain.at("changes").size() == 2);
  current["design"]["board"]["traces"].erase(1);

  const auto applied = shove(request("apply"));
  assert(applied.at("revision") == 8);
  assert(lastExecution.at("action") == "apply");
  assert(lastExecution.at("changes").size() == 2);

  current["design"]["board"]["traces"][0]["layer"] = 2;
  auto differentLayer = request("preview");
  differentLayer["layer"] = 1;
  const auto noPush = shove(differentLayer);
  assert(noPush.at("pushed").empty());
  assert(noPush.at("changes").size() == 1);

  auto locked = request("preview");
  locked["locked"] = {"blocker"};
  const auto rejects = [](const Json& args) {
    try {
      (void)shove(args);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  current["design"]["board"]["traces"][0].erase("layer");
  assert(rejects(locked));
  auto limited = request("preview");
  limited["maxPush"] = 1;
  assert(rejects(limited));
  // A shortcut across a U has corners close to the original legs but its
  // middle is far outside either leg's allowed displacement.
  current["design"]["board"]["traces"][0]["points"] = {{2, 3}, {2, 12}, {18, 12}, {18, 3}};
  limited["points"] = {{10, 5}, {10, 15}};
  if (!rejects(limited)) throw std::runtime_error("maxPush missed segment interior");
  limited["maxPush"] = 9;
  if (rejects(limited)) throw std::runtime_error("valid detour rejected");
  auto stale = request("preview");
  stale["expectedRevision"] = 6;
  assert(rejects(stale));
}
