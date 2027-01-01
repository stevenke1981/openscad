#include "wholeboard.h"

#include "../globalroute/globalroute.h"
#include "../multilayer/multilayer.h"
#include "agent.h"
#include "pads/pads.h"

#include <cmath>
#include <cstddef>
#include <exception>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

void need(bool value, const std::string& message)
{
  if (!value) throw std::invalid_argument(message);
}

std::string text(const Json& value, const char *key)
{
  need(value.is_object() && value.contains(key) && value.at(key).is_string(),
       std::string("missing string field: ") + key);
  const auto result = value.at(key).get<std::string>();
  need(!result.empty() && result.size() <= 64, std::string(key) + " must be 1-64 characters");
  return result;
}

double number(const Json& value, const char *key)
{
  need(value.is_object() && value.contains(key) && value.at(key).is_number(),
       std::string("missing numeric field: ") + key);
  const double result = value.at(key).get<double>();
  need(std::isfinite(result) && std::abs(result) <= 1'000'000,
       std::string(key) + " must be finite and bounded");
  return result;
}

struct Dsu {
  std::vector<std::size_t> parent;
  explicit Dsu(std::size_t count) : parent(count) { std::ranges::iota(parent, 0); }
  std::size_t root(std::size_t id)
  {
    while (parent[id] != id) {
      parent[id] = parent[parent[id]];
      id = parent[id];
    }
    return id;
  }
  void join(std::size_t a, std::size_t b) { parent[root(a)] = root(b); }
};

struct Copper {
  std::size_t entity;
  int layer;
  std::string net;
  double radius;
  Point a, b;
};

struct Entity {
  std::string net;
  std::string label;
  bool pad = false;
  Point at{0, 0};
  int layer = 1;
  bool through = false;
};

struct Analysis {
  Dsu dsu;
  std::vector<Entity> entities;
  std::map<std::string, std::size_t> padEntity;
  std::map<std::string, std::vector<std::vector<std::size_t>>> components;
  std::map<std::string, std::size_t> allComponentCounts;
  explicit Analysis(std::size_t count) : dsu(count) {}
};

Analysis analyze(const Json& board)
{
  const int layers = board.at("layers").get<int>();
  const auto pads = board.value("pads", Json::array());
  const auto traces = board.value("traces", Json::array());
  const auto vias = board.value("vias", Json::array());
  need(pads.is_array() && traces.is_array() && vias.is_array(), "board copper fields must be arrays");
  need(pads.size() <= 2048 && traces.size() <= 2048 && vias.size() <= 4096,
       "board exceeds wholeboard connectivity item limits");
  std::vector<Entity> entities;
  std::vector<Copper> copper;
  std::map<std::string, std::size_t> padEntity;
  const auto newEntity = [&](std::string net, std::string label, bool isPad, Point point, int layer,
                             bool through) {
    const auto id = entities.size();
    entities.push_back({.net = std::move(net),
                        .label = std::move(label),
                        .pad = isPad,
                        .at = point,
                        .layer = layer,
                        .through = through});
    return id;
  };
  for (const auto& pad : pads) {
    const std::string name = text(pad, "name"), net = text(pad, "net");
    const Point at{number(pad, "x"), number(pad, "y")};
    const auto shapes = pads::capsules(pad);
    const double drill = pad.value("drill", 0.0);
    const bool through = drill > 0;
    const int layer = pad.value("layer", 1);
    const std::size_t entity = newEntity(net, name, true, at, layer, through);
    need(padEntity.emplace(name, entity).second, "pad names must be unique");
    for (int copperLayer = through ? 1 : layer; copperLayer <= (through ? layers : layer); ++copperLayer)
      for (const auto& shape : shapes)
        copper.push_back({.entity = entity,
                          .layer = copperLayer,
                          .net = net,
                          .radius = shape.radius,
                          .a = shape.a,
                          .b = shape.b});
  }
  for (const auto& trace : traces) {
    const std::string id = text(trace, "id"), net = text(trace, "net");
    const int layer = trace.value("layer", 1);
    const double width = number(trace, "width");
    const auto& points = trace.at("points");
    need(width > 0 && points.is_array() && points.size() >= 2 && points.size() <= 4097,
         "trace geometry is invalid");
    const auto entity = newEntity(net, id, false, {0, 0}, layer, false);
    for (std::size_t i = 1; i < points.size(); ++i) {
      need(points[i - 1].is_array() && points[i].is_array() && points[i - 1].size() == 2 &&
             points[i].size() == 2 && points[i - 1][0].is_number() && points[i - 1][1].is_number() &&
             points[i][0].is_number() && points[i][1].is_number(),
           "trace points must be numeric [x,y]");
      copper.push_back({.entity = entity,
                        .layer = layer,
                        .net = net,
                        .radius = width / 2,
                        .a = {points[i - 1][0].get<double>(), points[i - 1][1].get<double>()},
                        .b = {points[i][0].get<double>(), points[i][1].get<double>()}});
    }
  }
  for (const auto& via : vias) {
    const std::string id = text(via, "id"), net = text(via, "net");
    const Point at{number(via, "x"), number(via, "y")};
    const double diameter = number(via, "diameter");
    const int first = via.value("fromLayer", 1), last = via.value("toLayer", layers);
    need(diameter > 0 && first >= 1 && last <= layers && first < last, "via geometry/span is invalid");
    const auto entity = newEntity(net, id, false, at, first, true);
    for (int layer = first; layer <= last; ++layer)
      copper.push_back(
        {.entity = entity, .layer = layer, .net = net, .radius = diameter / 2, .a = at, .b = at});
  }
  need(copper.size() <= 8192, "board exceeds wholeboard copper-shape limit");
  Analysis result(entities.size());
  result.entities = std::move(entities);
  result.padEntity = std::move(padEntity);
  std::map<std::pair<int, std::string>, std::vector<std::size_t>> byLayerNet;
  for (std::size_t i = 0; i < copper.size(); ++i)
    byLayerNet[{copper[i].layer, copper[i].net}].push_back(i);
  std::size_t distanceChecks = 0;
  for (const auto& [key, indices] : byLayerNet) {
    (void)key;
    for (std::size_t i = 0; i < indices.size(); ++i)
      for (std::size_t j = i + 1; j < indices.size(); ++j) {
        need(++distanceChecks <= 40'000'000, "wholeboard connectivity analysis workload exceeded");
        const auto& a = copper[indices[i]];
        const auto& b = copper[indices[j]];
        if (segmentDistance(a.a, a.b, b.a, b.b) <= a.radius + b.radius + 1e-9)
          result.dsu.join(a.entity, b.entity);
      }
  }
  std::map<std::string, std::set<std::size_t>> allComponents;
  for (std::size_t entity = 0; entity < result.entities.size(); ++entity)
    allComponents[result.entities[entity].net].insert(result.dsu.root(entity));
  for (const auto& [net, roots] : allComponents) result.allComponentCounts[net] = roots.size();
  std::map<std::string, std::map<std::size_t, std::vector<std::size_t>>> components;
  for (const auto& [name, entity] : result.padEntity) {
    const auto root = result.dsu.root(entity);
    components[result.entities[entity].net][root].push_back(entity);
  }
  for (auto& [net, groups] : components) {
    for (auto& [root, members] : groups) {
      (void)root;
      result.components[net].push_back(std::move(members));
    }
  }
  return result;
}

std::pair<std::size_t, std::size_t> closestPads(const Analysis& analysis,
                                                const std::vector<std::size_t>& left,
                                                const std::vector<std::size_t>& right)
{
  double best = std::numeric_limits<double>::infinity();
  std::pair<std::size_t, std::size_t> selected{left.front(), right.front()};
  for (const auto a : left)
    for (const auto b : right) {
      const auto& pa = analysis.entities[a];
      const auto& pb = analysis.entities[b];
      const double distance = std::hypot(pa.at[0] - pb.at[0], pa.at[1] - pb.at[1]);
      if (distance + 1e-12 < best ||
          (std::abs(distance - best) <= 1e-12 &&
           std::tie(pa.label, pb.label) < std::tie(analysis.entities[selected.first].label,
                                                   analysis.entities[selected.second].label))) {
        best = distance;
        selected = {a, b};
      }
    }
  return selected;
}

Json connectionsFor(const Analysis& analysis)
{
  Json connections = Json::array();
  std::size_t sequence = 0;
  for (const auto& [net, components] : analysis.components) {
    if (components.size() < 2) continue;
    need(components.size() <= 65, "net has too many disconnected pad components to route in one batch");
    std::vector<bool> selected(components.size(), false);
    selected[0] = true;
    for (std::size_t edge = 1; edge < components.size(); ++edge) {
      double best = std::numeric_limits<double>::infinity();
      std::size_t fromIndex = 0, toIndex = 0;
      std::pair<std::size_t, std::size_t> pads{components[0].front(), components[1].front()};
      for (std::size_t i = 0; i < components.size(); ++i) {
        if (!selected[i]) continue;
        for (std::size_t j = 0; j < components.size(); ++j) {
          if (selected[j]) continue;
          const auto candidate = closestPads(analysis, components[i], components[j]);
          const auto& a = analysis.entities[candidate.first];
          const auto& b = analysis.entities[candidate.second];
          const double distance = std::hypot(a.at[0] - b.at[0], a.at[1] - b.at[1]);
          if (distance + 1e-12 < best ||
              (std::abs(distance - best) <= 1e-12 &&
               std::tie(a.label, b.label) <
                 std::tie(analysis.entities[pads.first].label, analysis.entities[pads.second].label))) {
            best = distance;
            fromIndex = i;
            toIndex = j;
            pads = candidate;
          }
        }
      }
      selected[toIndex] = true;
      const auto& a = analysis.entities[pads.first];
      const auto& b = analysis.entities[pads.second];
      connections.push_back({{"id", "wb_" + std::to_string(sequence++)},
                             {"net", net},
                             {"from", a.label},
                             {"to", b.label},
                             {"fromLayer", a.through ? 1 : a.layer},
                             {"toLayer", b.through ? 1 : b.layer}});
      (void)fromIndex;
    }
  }
  need(connections.size() <= 64, "wholeboard derived more than 64 connections");
  return connections;
}

Json connectable(const Json& board)
{
  const auto analysis = analyze(board);
  Json nets = Json::array();
  for (const auto& [net, count] : analysis.allComponentCounts) {
    nets.push_back({{"net", net}, {"components", count}});
    need(count <= 1, "wholeboard result has disconnected copper for net '" + net + "'");
  }
  return nets;
}

}  // namespace

Json wholeboard(const Json& args)
{
  need(args.is_object(), "wholeboard request must be an object");
  const std::set<std::string> allowed{"board",    "ripup", "locked",  "grid",           "width",
                                      "diameter", "drill", "viaCost", "maxRipupPasses", "searchBudget"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    need(allowed.contains(key), "unsupported wholeboard request field: " + key);
  }
  need(args.contains("board") && args.at("board").is_object(), "board is required");
  const Json& original = args.at("board");
  need(!original.contains("placements"), "wholeboard requires an expanded board");
  Json board = original;
  if (!board.contains("traces")) board["traces"] = Json::array();
  if (!board.contains("vias")) board["vias"] = Json::array();
  need(board["traces"].is_array() && board["vias"].is_array(), "board traces and vias must be arrays");
  std::map<std::string, std::string> itemKind;
  for (const auto& trace : board["traces"])
    need(itemKind.emplace(text(trace, "id"), "trace").second, "duplicate board copper ID");
  for (const auto& via : board["vias"])
    need(itemKind.emplace(text(via, "id"), "via").second, "duplicate board copper ID");
  const auto readIds = [&](const char *key) {
    std::set<std::string> result;
    if (!args.contains(key)) return result;
    need(args.at(key).is_array(), std::string(key) + " must be an array of trace/via IDs");
    for (const auto& value : args.at(key)) {
      need(value.is_string(), std::string(key) + " entries must be strings");
      need(result.insert(value.get<std::string>()).second, std::string(key) + " has duplicate IDs");
      need(itemKind.contains(value.get<std::string>()), std::string(key) + " names unknown route ID");
    }
    return result;
  };
  const auto ripup = readIds("ripup"), locked = readIds("locked");
  for (const auto& id : ripup) need(!locked.contains(id), "a route cannot be both locked and ripped up");
  Json removed = Json::array(), preserved = Json::array();
  Json keepTraces = Json::array(), keepVias = Json::array();
  for (const auto& trace : board["traces"]) {
    const auto id = text(trace, "id");
    if (ripup.contains(id)) removed.push_back({{"kind", "trace"}, {"id", id}});
    else {
      keepTraces.push_back(trace);
      preserved.push_back(id);
    }
  }
  for (const auto& via : board["vias"]) {
    const auto id = text(via, "id");
    if (ripup.contains(id)) removed.push_back({{"kind", "via"}, {"id", id}});
    else {
      keepVias.push_back(via);
      preserved.push_back(id);
    }
  }
  board["traces"] = std::move(keepTraces);
  board["vias"] = std::move(keepVias);

  Json connections;
  try {
    connections = connectionsFor(analyze(board));
  } catch (const std::exception& error) {
    return {{"valid", false},
            {"board", original},
            {"changes",
             {{"removed", Json::array()},
              {"addedTraces", Json::array()},
              {"addedVias", Json::array()},
              {"preservedIds", preserved}}},
            {"report", {{"rolledBack", true}, {"reason", error.what()}}},
            {"violations", Json::array({{{"type", "connectivity"}, {"message", error.what()}}})}};
  }
  {
    std::set<std::string> existing;
    for (const auto& [id, kind] : itemKind) {
      (void)kind;
      existing.insert(id);
    }
    for (std::size_t i = 0; i < connections.size(); ++i) {
      bool assigned = false;
      for (std::size_t salt = 0; salt < 10000 && !assigned; ++salt) {
        const std::string id = "wbc" + std::to_string(i) + "_" + std::to_string(salt);
        bool free = true;
        for (int suffix = 0; suffix < 512 && free; ++suffix)
          for (const auto kind : {"t", "v"})
            if (existing.contains("gr_" + id + "_" + kind + std::to_string(suffix))) free = false;
        if (free) {
          connections[i]["id"] = id;
          assigned = true;
        }
      }
      need(assigned, "could not reserve collision-free route IDs");
    }
  }
  if (connections.empty()) {
    try {
      const auto drc = scadagent::multilayer(board);
      need(drc.at("valid") == true, "board fails multilayer DRC");
      const auto connectedNets = connectable(board);
      return {{"valid", true},
              {"board", board},
              {"violations", drc.at("violations")},
              {"changes",
               {{"removed", removed},
                {"addedTraces", Json::array()},
                {"addedVias", Json::array()},
                {"preservedIds", preserved}}},
              {"report",
               {{"derivedConnections", connections},
                {"nets", connectedNets},
                {"drc", drc.at("valid")},
                {"rolledBack", false}}}};
    } catch (const std::exception& error) {
      return {{"valid", false},
              {"board", original},
              {"violations", Json::array({{{"type", "validation"}, {"message", error.what()}}})},
              {"changes",
               {{"removed", Json::array()},
                {"addedTraces", Json::array()},
                {"addedVias", Json::array()},
                {"preservedIds", preserved}}},
              {"report",
               {{"derivedConnections", connections}, {"rolledBack", true}, {"reason", error.what()}}}};
    }
  }

  Json routeArgs = {{"board", board}, {"connections", connections}};
  for (const auto key :
       {"grid", "width", "diameter", "drill", "viaCost", "maxRipupPasses", "searchBudget"})
    if (args.contains(key)) routeArgs[key] = args.at(key);
  Json routed;
  try {
    routed = globalroute(routeArgs);
  } catch (const std::exception& error) {
    return {
      {"valid", false},
      {"board", original},
      {"violations", Json::array({{{"type", "routing"}, {"message", error.what()}}})},
      {"changes",
       {{"removed", Json::array()},
        {"addedTraces", Json::array()},
        {"addedVias", Json::array()},
        {"preservedIds", preserved}}},
      {"report", {{"derivedConnections", connections}, {"rolledBack", true}, {"reason", error.what()}}}};
  }
  if (routed.value("valid", false) != true)
    return {{"valid", false},
            {"board", original},
            {"violations", routed.value("violations", Json::array())},
            {"changes",
             {{"removed", Json::array()},
              {"addedTraces", Json::array()},
              {"addedVias", Json::array()},
              {"preservedIds", preserved}}},
            {"report",
             {{"derivedConnections", connections},
              {"route", routed.value("report", Json::object())},
              {"rolledBack", true}}}};

  Json resultBoard = routed.at("board");
  try {
    const Json drc = scadagent::multilayer(resultBoard);
    need(drc.at("valid") == true, "final board failed multilayer DRC");
    const auto nets = connectable(resultBoard);
    Json addedTraces = routed.at("traces"), addedVias = routed.at("vias");
    return {{"valid", true},
            {"board", resultBoard},
            {"violations", drc.at("violations")},
            {"changes",
             {{"removed", removed},
              {"addedTraces", addedTraces},
              {"addedVias", addedVias},
              {"preservedIds", preserved}}},
            {"report",
             {{"derivedConnections", connections},
              {"route", routed.at("report")},
              {"nets", nets},
              {"drc", true},
              {"rolledBack", false}}}};
  } catch (const std::exception& error) {
    return {{"valid", false},
            {"board", original},
            {"violations", Json::array({{{"type", "drc_or_connectivity"}, {"message", error.what()}}})},
            {"changes",
             {{"removed", Json::array()},
              {"addedTraces", Json::array()},
              {"addedVias", Json::array()},
              {"preservedIds", preserved}}},
            {"report",
             {{"derivedConnections", connections},
              {"drc", false},
              {"rolledBack", true},
              {"reason", error.what()}}}};
  }
}

}  // namespace scadagent::eda
