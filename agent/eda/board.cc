#include "eda/project.h"
#include "agent.h"
#include "eda/layout.h"
#include "electrical/electrical.h"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>

namespace scadagent::eda {
namespace {
void require(bool ok, const std::string& what)
{
  if (!ok) throw std::invalid_argument(what);
}
}  // namespace

Json project(const Json& request)
{
  return electrical::project(request, inspect);
}

// Connectivity and ERC come from the electrical target. Add placement, DRC and net references.
Json inspect(const Json& design)
{
  auto report = electrical::inspect(design);
  bool valid = report.at("valid").get<bool>();
  if (design.contains("board")) {
    std::set<std::string> nets;
    for (const auto& component : report.at("components"))
      for (const auto *pin : {"a", "b"}) nets.insert(component.at(pin).get<std::string>());
    const Json custom = report.value("custom", Json::array());
    for (const auto& part : custom)
      for (const auto& pin : part.at("pins")) nets.insert(pin.at("net").get<std::string>());
    const auto checkNet = [&](const Json& name) {
      require(name.is_string() && nets.contains(name.get<std::string>()),
              "Unknown electrical net: " + name.dump());
    };
    if (design.contains("netClasses"))
      for (const auto& group : design.at("netClasses"))
        for (const auto& net : group.at("nets")) checkNet(net);
    for (const auto *group : {"traces", "planes", "vias"})
      if (design.at("board").contains(group))
        for (const auto& item : design.at("board").at(group)) checkNet(item.at("net"));
    auto placed = layout(design, report.at("components"), custom);
    auto& assembly = placed.at("assembly");
    if (!assembly.contains("rules")) assembly["rules"] = Json::object();
    auto checks = pcb(assembly);
    checks.erase("scad");
    checks.erase("expanded");
    for (const auto& issue : placed.at("violations"))
      if (std::ranges::find(checks.at("violations"), issue) == checks.at("violations").end())
        checks.at("violations").push_back(issue);
    checks["valid"] = checks.at("violations").empty();
    valid = valid && checks.at("valid").get<bool>();
    report["drc"] = std::move(checks);
    report["assembly"] = std::move(assembly);
  }
  report["valid"] = valid;
  return report;
}
}  // namespace scadagent::eda
