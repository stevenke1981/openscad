#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include "agent.h"
#include "boardroute/boardroute.h"
#include "eda/project.h"

namespace scadagent::eda {

Json placeComponent(const Json& args)
{
  auto request = args;
  request.erase("route");
  auto placed = execute(request);
  if (!args.contains("route")) return placed;
  if (!args.at("route").is_object() || !args.contains("placement"))
    throw std::invalid_argument("route must be an object and needs a placement");
  for (const auto *key : {"action", "project", "expectedRevision", "nets", "fanouts"})
    if (args.at("route").contains(key))
      throw std::invalid_argument(std::string("route sets its own ") + key);
  // Only the nets of the new part. Everything else on the board stays as it is.
  const auto name = args.at("part").at("name").get<std::string>();
  const auto& report = placed.at("report");
  std::set<std::string> electrical, nets;
  for (const auto& net : report.at("nets")) electrical.insert(net.at("name").get<std::string>());
  for (const auto& part : report.at("assembly").at("placements"))
    if (part.at("name") == name) {
      std::map<std::string, int> pads;
      for (const auto& net : part.at("nets")) ++pads[net.get<std::string>()];
      // Pads without a pin that share a net are the copper rings of one hole. Nothing is routed there.
      for (const auto& [net, count] : pads)
        if (count == 1 || electrical.contains(net)) nets.insert(net);
    }
  if (nets.empty()) return placed;
  auto route = args.at("route");
  route["action"] = "preview";
  // The router reads a project. An unrouted part is not allowed in the journal, so give it a scratch
  // one.
  route["project"] =
    execute({{"action", "create"}, {"id", "place"}, {"design", placed.at("design")}}).at("project");
  route["expectedRevision"] = 0;
  route["nets"] = nets;
  const auto routed = boardroute(route);
  auto changes = placed.at("changes");
  for (const auto& change : routed.at("changes")) changes.push_back(change);
  auto result = execute({{"action", "preview"},
                         {"project", args.at("project")},
                         {"expectedRevision", args.at("expectedRevision")},
                         {"changes", changes}});
  result["changes"] = std::move(changes);
  result["metadata"] = routed.at("metadata");
  return result;
}

}  // namespace scadagent::eda
