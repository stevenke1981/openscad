#include "reroute.h"

#include "../boardroute/boardroute.h"
#include "../eda/project.h"
#include "agent.h"

#include <algorithm>
#include <cstddef>
#include <exception>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {
struct Movable {
  std::string collection;
  std::string id;
  std::string net;
};

void need(bool ok, const std::string& message)
{
  if (!ok) throw std::invalid_argument(message);
}

std::string token(const Json& value, const std::string& field)
{
  need(value.is_string(), field + " must be a string");
  const auto text = value.get<std::string>();
  need(!text.empty() && text.size() <= 64 &&
         text.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") ==
           std::string::npos,
       field + " must be a 1-64 character identifier");
  return text;
}

Json renamedChange(Json change, const std::set<std::string>& removed,
                   const std::set<std::string>& reserved, const std::string& collection)
{
  auto const id = change.at("id").get<std::string>();
  const auto prefix = collection + "/";
  if (!removed.contains(prefix + id)) return change;
  auto next = id + "_new";
  for (unsigned int suffix = 2; removed.contains(prefix + next) || reserved.contains(prefix + next);
       ++suffix)
    next = std::string(id).append("_new").append(std::to_string(suffix));
  change["id"] = next;
  change["after"]["id"] = next;
  return change;
}

std::vector<std::vector<Movable>> orders(const std::vector<Movable>& items)
{
  std::vector<std::vector<Movable>> result;
  std::set<std::string> signatures;
  const auto add = [&](std::vector<Movable> order) {
    std::string signature;
    for (const auto& item : order) signature += item.collection + "/" + item.id + ";";
    if (signatures.insert(std::move(signature)).second) result.push_back(std::move(order));
  };
  add(items);
  auto reversed = items;
  std::ranges::reverse(reversed);
  add(std::move(reversed));
  for (std::size_t shift = 1; shift < items.size() && result.size() < 6; ++shift) {
    auto rotated = items;
    std::ranges::rotate(rotated, rotated.begin() + static_cast<std::ptrdiff_t>(shift));
    add(std::move(rotated));
  }
  return result;
}

}  // namespace

Json reroute(const Json& args)
{
  need(args.is_object(), "reroute request must be an object");
  const std::set<std::string> allowed{"action", "project", "expectedRevision", "movable", "grid",
                                      "width",  "layers",  "diameter",         "drill",   "viaCost"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    need(allowed.contains(key), "unexpected reroute field: " + key);
  }
  need(args.contains("action") && args.at("action").is_string(), "reroute action is required");
  const auto action = args.at("action").get<std::string>();
  need(action == "preview" || action == "apply", "action must be preview or apply");
  need(args.contains("project") && args.at("project").is_object() && args.contains("expectedRevision") &&
         args.at("expectedRevision").is_number_integer(),
       "reroute requires project and integer expectedRevision");
  need(args.at("project").contains("revision") &&
         args.at("project").at("revision") == args.at("expectedRevision"),
       "stale project revision; inspect and retry against the current revision");
  need(args.contains("movable") && args.at("movable").is_object(),
       "reroute requires explicit movable trace and via IDs");
  const auto& movableJson = args.at("movable");
  for (const auto& [key, value] : movableJson.items()) {
    (void)value;
    need(key == "traces" || key == "vias", "movable supports only traces and vias");
  }
  std::vector<Movable> movable;
  std::set<std::string> unique;
  for (const auto& spec : {std::pair{"traces", "traces"}, std::pair{"vias", "vias"}}) {
    if (!movableJson.contains(spec.first)) continue;
    const auto& list = movableJson.at(spec.first);
    need(list.is_array(), std::string("movable.") + spec.first + " must be an array");
    for (const auto& raw : list) {
      const auto id = token(raw, std::string("movable.") + spec.first);
      need(unique.insert(std::string(spec.second) + "/" + id).second, "movable ID is repeated: " + id);
      movable.push_back({.collection = spec.second, .id = id, .net = {}});
    }
  }
  need(!movable.empty() && movable.size() <= 24, "movable must list 1-24 trace/via IDs");

  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  need(state.contains("design") && state.at("design").contains("board"),
       "project must contain a PCB board");
  const auto& board = state.at("design").at("board");
  const auto traces = board.value("traces", Json::array());
  const auto vias = board.value("vias", Json::array());
  std::set<std::string> reservedIds;
  for (const auto& trace : traces) reservedIds.insert("traces/" + trace.at("id").get<std::string>());
  for (const auto& via : vias) reservedIds.insert("vias/" + via.at("id").get<std::string>());
  for (auto& item : movable) {
    const Json& list = item.collection == "traces" ? traces : vias;
    const auto found = std::ranges::find_if(list, [&](const Json& x) { return x.at("id") == item.id; });
    need(found != list.end(), "movable " + item.collection + " ID does not exist: " + item.id);
    item.net = found->at("net").get<std::string>();
  }

  const auto& assembly = state.at("report").at("assembly");
  const auto expanded = scadagent::pcb(assembly).at("expanded");
  std::set<std::string> netSet;
  for (const auto& pad : expanded.at("pads")) netSet.insert(pad.at("net").get<std::string>());
  need(!netSet.empty(), "board has no placed copper pads to route");
  std::vector<std::string> baseNets(netSet.begin(), netSet.end());
  std::set<std::string> affected;
  for (const auto& item : movable) affected.insert(item.net);
  std::ranges::stable_sort(baseNets, [&](const auto& a, const auto& b) {
    return std::tuple{!affected.contains(a), a} < std::tuple{!affected.contains(b), b};
  });

  const auto retryOrders = orders(movable);
  constexpr std::size_t totalSearchBudget = 1'200'000;
  constexpr std::size_t perAttemptBudget = 100'000;
  std::size_t budget = totalSearchBudget;
  std::size_t attemptNumber = 0;
  Json attempts = Json::array();
  Json selectedChanges, selectedTraces = Json::array(), selectedVias = Json::array();
  Json selectedRipup = Json::array();
  std::vector<std::string> selectedPriority;
  for (std::size_t orderIndex = 0; orderIndex < retryOrders.size() && selectedChanges.is_null();
       ++orderIndex) {
    const auto& order = retryOrders[orderIndex];
    for (std::size_t prefix = 1; prefix <= order.size() && budget > 0 && selectedChanges.is_null();
         ++prefix) {
      ++attemptNumber;
      Json changes = Json::array();
      Json ripup = Json::array();
      std::set<std::string> currentRemoved;
      Json candidateDesign = state.at("design");
      for (std::size_t i = 0; i < prefix; ++i) {
        const auto& item = order[i];
        currentRemoved.insert(item.collection + "/" + item.id);
        ripup.push_back({{"collection", item.collection}, {"id", item.id}, {"net", item.net}});
        changes.push_back({{"collection", item.collection}, {"id", item.id}, {"after", nullptr}});
        auto& list = item.collection == "traces" ? candidateDesign.at("board").at("traces")
                                                 : candidateDesign.at("board").at("vias");
        const auto found =
          std::ranges::find_if(list, [&](const Json& x) { return x.at("id") == item.id; });
        if (found != list.end()) list.erase(found);
      }
      Json attempt{{"number", attemptNumber}, {"ripup", ripup}, {"priorityOrder", baseNets}};
      try {
        const auto tempProject =
          project(
            {{"action", "create"}, {"id", state.at("project").at("id")}, {"design", candidateDesign}})
            .at("project");
        Json routeArgs{{"action", "preview"},
                       {"project", tempProject},
                       {"expectedRevision", 0},
                       {"nets", baseNets},
                       {"searchBudget", std::min(perAttemptBudget, budget)}};
        for (const auto *key : {"grid", "width", "layers", "diameter", "drill", "viaCost"})
          if (args.contains(key)) routeArgs[key] = args.at(key);
        const auto routeResult = boardroute(routeArgs);
        const std::size_t used = routeResult.at("metadata").value("expanded", std::size_t{0});
        budget -= std::min(budget, used);
        attempt["searchExpanded"] = used;
        need(routeResult.at("valid") == true, "rip-up candidate failed board DRC");
        Json tracesAdded = Json::array(), viasAdded = Json::array();
        for (const auto& change : routeResult.at("changes")) {
          if (change.at("collection") == "traces") {
            auto renamed = renamedChange(change, currentRemoved, reservedIds, "traces");
            changes.push_back(renamed);
            tracesAdded.push_back(renamed.at("after"));
          } else if (change.at("collection") == "vias") {
            auto renamed = renamedChange(change, currentRemoved, reservedIds, "vias");
            changes.push_back(renamed);
            viasAdded.push_back(renamed.at("after"));
          }
        }
        const auto preview = execute({{"action", "preview"},
                                      {"project", args.at("project")},
                                      {"expectedRevision", args.at("expectedRevision")},
                                      {"changes", changes}});
        attempt["valid"] = preview.at("valid");
        attempt["traceCount"] = tracesAdded.size();
        attempt["viaCount"] = viasAdded.size();
        if (preview.at("valid") == true) {
          selectedChanges = changes;
          selectedTraces = tracesAdded;
          selectedVias = viasAdded;
          selectedRipup = ripup;
          selectedPriority = baseNets;
          attempt["selected"] = true;
        }
      } catch (const std::exception& error) {
        attempt["valid"] = false;
        attempt["error"] = error.what();
        if (budget > perAttemptBudget) budget -= perAttemptBudget;
        else budget = 0;
      }
      attempts.push_back(std::move(attempt));
    }
    if (baseNets.size() > 1) std::ranges::rotate(baseNets, baseNets.begin() + 1);
    if (orderIndex == 1) std::ranges::reverse(baseNets);
  }
  need(!selectedChanges.is_null(), "no deterministic rip-up order produced a DRC-valid board");

  const auto preview = execute({{"action", "preview"},
                                {"project", args.at("project")},
                                {"expectedRevision", args.at("expectedRevision")},
                                {"changes", selectedChanges}});
  need(preview.at("valid") == true, "reroute batch failed final DRC; no changes applied");
  Json result = action == "preview" ? preview
                                    : execute({{"action", "apply"},
                                               {"project", args.at("project")},
                                               {"expectedRevision", args.at("expectedRevision")},
                                               {"changes", selectedChanges}});
  result["changes"] = selectedChanges;
  result["traces"] = selectedTraces;
  result["vias"] = selectedVias;
  result["metadata"] = {{"attempts", attempts},
                        {"selectedRipup", selectedRipup},
                        {"priorityOrder", selectedPriority},
                        {"attemptCount", attemptNumber},
                        {"remainingSearchBudget", budget},
                        {"traceCount", selectedTraces.size()},
                        {"viaCount", selectedVias.size()}};
  return result;
}

}  // namespace scadagent::eda
