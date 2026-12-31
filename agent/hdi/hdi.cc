#include "hdi.h"

#include "../boardroute/boardroute.h"
#include "../eda/project.h"
#include "agent.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

namespace scadagent::eda {
namespace {

void need(bool ok, const std::string& message)
{
  if (!ok) throw std::invalid_argument(message);
}

double positive(const Json& args, const char *key, double fallback, double maximum = 1000.0)
{
  if (!args.contains(key)) return fallback;
  need(args.at(key).is_number(), std::string(key) + " must be numeric");
  const double value = args.at(key).get<double>();
  need(std::isfinite(value) && value > 0 && value <= maximum,
       std::string(key) + " must be positive, finite, and bounded");
  return value;
}

double nonnegative(const Json& args, const char *key, double fallback, double maximum = 1000.0)
{
  if (!args.contains(key)) return fallback;
  need(args.at(key).is_number(), std::string(key) + " must be numeric");
  const double value = args.at(key).get<double>();
  need(std::isfinite(value) && value >= 0 && value <= maximum,
       std::string(key) + " must be finite, non-negative, and bounded");
  return value;
}

std::string str(const Json& value, const std::string& context)
{
  need(value.is_string(), context + " must be a string");
  const auto result = value.get<std::string>();
  need(!result.empty() && result.size() <= 128, context + " must be non-empty and at most 128 bytes");
  return result;
}

bool touches(const Json& trace, double x, double y)
{
  if (!trace.contains("points") || !trace.at("points").is_array()) return false;
  return std::ranges::any_of(trace.at("points"), [&](const Json& point) {
    return point.is_array() && point.size() == 2 && point[0].is_number() && point[1].is_number() &&
           std::abs(point[0].get<double>() - x) <= 1e-9 && std::abs(point[1].get<double>() - y) <= 1e-9;
  });
}

Json spanVia(Json via, const Json& traces, const Json& pads, int layerCount)
{
  const double x = via.at("x").get<double>(), y = via.at("y").get<double>();
  std::set<int> layers;
  for (const auto& trace : traces)
    if (touches(trace, x, y)) layers.insert(trace.at("layer").get<int>());
  for (const auto& pad : pads) {
    if (std::abs(pad.at("x").get<double>() - x) > 1e-9 || std::abs(pad.at("y").get<double>() - y) > 1e-9)
      continue;
    const double drill = pad.value("drill", 0.0);
    if (drill > 0) {
      layers.insert(1);
      layers.insert(layerCount);
    } else layers.insert(pad.value("layer", 1));
  }
  need(layers.size() >= 2, "HDI route via is not attached to traces on two distinct layers");
  const int lo = *layers.begin(), hi = *layers.rbegin();
  need(lo >= 1 && hi <= layerCount && lo < hi, "HDI route has invalid via layer span");
  via["fromLayer"] = lo;
  via["toLayer"] = hi;
  if (lo == 1 && hi == layerCount) via["kind"] = "through";
  else if (lo == 1 || hi == layerCount) via["kind"] = "blind";
  else via["kind"] = "buried";
  return via;
}

}  // namespace

Json hdi(const Json& args)
{
  need(args.is_object(), "HDI request must be an object");
  const std::set<std::string> allowed{
    "action",   "project", "expectedRevision", "grid", "width", "viaCost",
    "diameter", "drill",   "layers",           "nets", "escape"};
  for (const auto& [key, unused] : args.items()) {
    (void)unused;
    need(allowed.contains(key), "HDI request has unsupported field: " + key);
  }
  need(args.contains("action") && args.at("action").is_string(), "HDI action is required");
  const auto action = args.at("action").get<std::string>();
  need(action == "preview" || action == "apply", "HDI action must be preview or apply");
  need(args.contains("project") && args.contains("expectedRevision"),
       "HDI requires project and expectedRevision");
  need(args.at("expectedRevision").is_number_integer(), "expectedRevision must be an integer");
  need(args.at("expectedRevision") == args.at("project").at("revision"),
       "Stale EDA revision. Inspect the latest project and preview again");
  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  need(state.contains("design") && state.at("design").contains("board"), "HDI requires a PCB project");
  const auto& board = state.at("design").at("board");
  const int layerCount = board.value("layers", 1);
  need(layerCount >= 2 && layerCount <= 8, "HDI routing requires a 2-8 layer board");
  const double grid = positive(args, "grid", 1.0, 10.0);
  const double width = positive(args, "width", board.value("clearance", 0.3), 20.0);
  const double viaDiameter = positive(args, "diameter", 0.6, 10.0);
  const double viaDrill = positive(args, "drill", 0.3, 10.0);
  const double viaCost = nonnegative(args, "viaCost", 5.0, 1000.0);
  need(viaDrill < viaDiameter, "HDI via drill must be smaller than via diameter");

  Json initialChanges = Json::array();
  Json escapeTraces = Json::array(), escapeVias = Json::array();
  if (args.contains("escape")) {
    const auto& escape = args.at("escape");
    need(escape.is_object() && escape.contains("traces") && escape.at("traces").is_array() &&
           escape.contains("vias") && escape.at("vias").is_array(),
         "escape must contain traces and vias arrays from pcb::escape");
    escapeTraces = escape.at("traces");
    escapeVias = escape.at("vias");
    std::set<std::string> ids;
    for (const auto& item : board.value("traces", Json::array()))
      ids.insert(str(item.at("id"), "trace id"));
    for (const auto& item : board.value("vias", Json::array())) ids.insert(str(item.at("id"), "via id"));
    for (const auto& trace : escapeTraces) {
      const auto id = str(trace.at("id"), "escape trace id");
      need(ids.insert(id).second, "escape trace ID already exists: " + id);
      initialChanges.push_back({{"collection", "traces"}, {"id", id}, {"after", trace}});
    }
    for (const auto& via : escapeVias) {
      const auto id = str(via.at("id"), "escape via id");
      need(ids.insert(id).second, "escape via ID already exists: " + id);
      initialChanges.push_back({{"collection", "vias"}, {"id", id}, {"after", via}});
    }
  }

  Json workProject = args.at("project");
  if (!initialChanges.empty()) {
    const auto escaped = execute({{"action", "preview"},
                                  {"project", args.at("project")},
                                  {"expectedRevision", args.at("expectedRevision")},
                                  {"changes", initialChanges}});
    workProject =
      project(
        {{"action", "create"}, {"id", args.at("project").at("id")}, {"design", escaped.at("design")}})
        .at("project");
  }
  Json routeRequest{{"action", "preview"},
                    {"project", workProject},
                    {"expectedRevision", workProject.at("revision")},
                    {"grid", grid},
                    {"width", width},
                    {"viaCost", viaCost},
                    {"diameter", viaDiameter},
                    {"drill", viaDrill}};
  if (args.contains("layers")) routeRequest["layers"] = args.at("layers");
  if (args.contains("nets")) routeRequest["nets"] = args.at("nets");
  Json fanouts = Json::array();
  for (const auto& via : escapeVias) {
    if (via.value("kind", "through") != "blind") continue;
    const int fromLayer = via.value("fromLayer", 1);
    const int toLayer = via.value("toLayer", layerCount);
    if (fromLayer == toLayer || (fromLayer != 1 && toLayer != layerCount)) continue;
    const int innerLayer = fromLayer == 1 ? toLayer : fromLayer;
    fanouts.push_back({{"name", "hdi_" + via.at("id").get<std::string>()},
                       {"net", via.at("net")},
                       {"x", via.at("x")},
                       {"y", via.at("y")},
                       {"layer", innerLayer}});
  }
  if (!fanouts.empty()) routeRequest["fanouts"] = fanouts;
  auto routed = boardroute(routeRequest);
  Json routeChanges = routed.value("changes", Json::array());
  Json const routeTraces = routed.value("traces", Json::array());
  Json routeVias = routed.value("vias", Json::array());
  const auto workState = execute({{"action", "inspect"}, {"project", workProject}});
  const auto workBoard = workState.at("report").at("assembly");
  const Json routePads = scadagent::pcb(workBoard).at("expanded").at("pads");
  for (auto& via : routeVias) via = spanVia(via, routeTraces, routePads, layerCount);
  for (auto& change : routeChanges)
    if (change.at("collection") == "vias") {
      const auto id = change.at("id");
      const auto via =
        std::ranges::find_if(routeVias, [&](const Json& candidate) { return candidate.at("id") == id; });
      need(via != routeVias.end(), "HDI route via change has no matching geometry");
      change["after"] = *via;
    }
  Json changes = initialChanges;
  for (const auto& change : routeChanges) changes.push_back(change);
  need(changes.size() <= 1024, "HDI batch exceeds 1024 routing changes");

  if (changes.empty()) {
    routed["escapeTraces"] = escapeTraces;
    routed["escapeVias"] = escapeVias;
    routed["changes"] = changes;
    routed["metadata"]["hdi"] = true;
    return routed;
  }
  const auto preview = execute({{"action", "preview"},
                                {"project", args.at("project")},
                                {"expectedRevision", args.at("expectedRevision")},
                                {"changes", changes}});
  if (action == "apply")
    need(preview.at("valid") == true, "HDI batch failed final DRC; no changes applied");
  Json result = action == "preview" ? preview
                                    : execute({{"action", "apply"},
                                               {"project", args.at("project")},
                                               {"expectedRevision", args.at("expectedRevision")},
                                               {"changes", changes}});
  result["changes"] = changes;
  result["traces"] = escapeTraces;
  for (const auto& trace : routeTraces) result["traces"].push_back(trace);
  result["vias"] = escapeVias;
  for (const auto& via : routeVias) result["vias"].push_back(via);
  result["metadata"]["hdi"] = true;
  result["metadata"]["escapeTraceCount"] = escapeTraces.size();
  result["metadata"]["escapeViaCount"] = escapeVias.size();
  result["metadata"]["routingTraceCount"] = routeTraces.size();
  result["metadata"]["routingViaCount"] = routeVias.size();
  std::set<std::string> viaKinds;
  for (const auto& via : result.at("vias")) viaKinds.insert(via.value("kind", "through"));
  result["metadata"]["viaKinds"] = viaKinds;
  return result;
}

}  // namespace scadagent::eda
