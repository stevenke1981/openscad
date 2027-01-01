#include "routing.h"

#include "../eda/project.h"
#include "agent.h"

#include <cmath>
#include <cstddef>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

std::string text(const Json& object, const char *key)
{
  require(object.is_object() && object.contains(key) && object.at(key).is_string(),
          std::string("expected string field: ") + key);
  const auto value = object.at(key).get<std::string>();
  require(!value.empty() && value.size() <= 128, std::string("invalid string field: ") + key);
  for (const unsigned char c : value)
    require(
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-',
      std::string("invalid token in field: ") + key);
  return value;
}

double number(const Json& value, const std::string& field)
{
  require(value.is_number(), field + " must be numeric");
  const double result = value.get<double>();
  require(std::isfinite(result) && std::abs(result) <= 1'000'000, field + " must be finite and bounded");
  return result;
}

scadagent::Point point(const Json& value, const std::string& context)
{
  require(value.is_array() && value.size() == 2, context + " must be [x,y]");
  return {number(value.at(0), context + ".x"), number(value.at(1), context + ".y")};
}

bool same(const scadagent::Point& a, const scadagent::Point& b)
{
  return a[0] == b[0] && a[1] == b[1];
}

double snapMidpoint(double a, double b, double grid)
{
  return std::round(((a + b) / 2) / grid) * grid;
}

Json routePoints(const Json& args)
{
  const auto& source = args.at("points");
  require(source.is_array() && source.size() >= 2 && source.size() <= 64,
          "points must contain 2-64 waypoints");
  std::vector<scadagent::Point> waypoints;
  waypoints.reserve(source.size());
  for (const auto& i : source) waypoints.push_back(point(i, "points"));

  const auto mode = args.value("mode", std::string("direct"));
  require(mode == "direct" || mode == "orthogonal" || mode == "45",
          "mode must be direct, orthogonal, or 45");
  double grid = 0;
  if (args.contains("grid")) {
    grid = number(args.at("grid"), "grid");
    require(grid >= 1e-6 && grid <= 1000, "grid must be in [0.000001,1000]");
  }

  // Snap only user waypoints. Pad endpoints can be off grid and determine
  // the exact diagonal length, even for a sub-grid displacement.
  if (grid > 0) {
    for (std::size_t i = 1; i + 1 < waypoints.size(); ++i)
      for (auto& axis : waypoints[i]) axis = std::round(axis / grid) * grid;
  }
  std::vector<scadagent::Point> result;
  result.reserve(source.size() * 4);
  result.push_back(waypoints.front());
  const auto append = [&](const scadagent::Point& p) {
    if (!same(result.back(), p)) result.push_back(p);
  };
  for (std::size_t i = 1; i < waypoints.size(); ++i) {
    const auto a = waypoints[i - 1];
    const auto b = waypoints[i];
    require(!same(a, b), "consecutive waypoints must differ");
    if (mode == "orthogonal") {
      if (grid == 0) append({b[0], a[1]});
      else {
        const double gx = snapMidpoint(a[0], b[0], grid);
        const double gy = snapMidpoint(a[1], b[1], grid);
        append({gx, a[1]});
        append({gx, gy});
        append({b[0], gy});
      }
    } else if (mode == "45") {
      const double dx = b[0] - a[0];
      const double dy = b[1] - a[1];
      if (std::abs(dx) > std::abs(dy)) append({a[0] + std::copysign(std::abs(dy), dx), b[1]});
      else if (std::abs(dy) > std::abs(dx)) append({b[0], a[1] + std::copysign(std::abs(dx), dy)});
    }
    append(b);
  }
  require(result.size() <= 256, "routed trace exceeds 256 points");
  Json output = Json::array();
  for (const auto& p : result) output.push_back({p[0], p[1]});
  return output;
}

void allowedFields(const Json& args, const std::set<std::string>& allowed)
{
  require(args.is_object(), "routing arguments must be an object");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    require(allowed.contains(key), "unexpected routing field: " + key);
  }
}

Json view(const Json& args)
{
  allowedFields(args, {"action", "project"});
  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  require(state.at("report").contains("assembly"), "project has no PCB board");
  const auto& assembly = state.at("report").at("assembly");
  const auto expanded = scadagent::pcb(assembly).at("expanded");
  Json board{{"width", assembly.at("width")},
             {"height", assembly.at("height")},
             {"thickness", assembly.value("thickness", Json(1.6))},
             {"clearance", assembly.value("clearance", Json(0.2))},
             {"pads", expanded.value("pads", Json::array())},
             {"traces", expanded.value("traces", Json::array())},
             {"vias", expanded.value("vias", Json::array())},
             {"placements", assembly.value("placements", Json::array())}};
  if (expanded.contains("drills")) board["drills"] = expanded.at("drills");
  if (assembly.contains("layers")) board["layers"] = assembly.at("layers");
  Json nets = Json::array();
  std::set<std::string> unique;
  for (const auto& pad : board.at("pads")) unique.insert(pad.at("net").get<std::string>());
  for (const auto& trace : board.at("traces")) unique.insert(trace.at("net").get<std::string>());
  for (const auto& via : board.at("vias")) unique.insert(via.at("net").get<std::string>());
  for (const auto& net : unique) nets.push_back(net);
  return {{"project", state.at("project")},
          {"revision", state.at("revision")},
          {"valid", state.at("valid")},
          {"board", std::move(board)},
          {"nets", std::move(nets)}};
}

}  // namespace

Json routing(const Json& args)
{
  require(args.is_object() && args.contains("action") && args.at("action").is_string(),
          "routing action is required");
  const auto action = args.at("action").get<std::string>();
  if (action == "view") return view(args);
  require(action == "preview" || action == "apply", "action must be view, preview, or apply");
  allowedFields(args, {"action", "project", "expectedRevision", "id", "net", "width", "layer", "points",
                       "mode", "grid"});
  require(args.contains("project") && args.contains("expectedRevision"),
          "preview/apply requires project and expectedRevision");
  const auto id = text(args, "id");
  const auto net = text(args, "net");
  const double width = number(args.at("width"), "width");
  require(width > 0 && width <= 1000, "width must be in (0,1000]");
  const auto points = routePoints(args);
  Json trace{{"id", id}, {"net", net}, {"width", width}, {"points", points}};
  if (args.contains("layer")) {
    require(args.at("layer").is_number_integer() && args.at("layer") >= 1 && args.at("layer") <= 8,
            "layer must be an integer from 1 to 8");
    trace["layer"] = args.at("layer");
  }
  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  const auto traces = state.at("design").at("board").value("traces", Json::array());
  Json after = trace;
  for (const auto& old : traces)
    if (old.at("id") == id && old.contains("layer") && !trace.contains("layer"))
      after["layer"] = old.at("layer");
  Json changes = Json::array({{{"collection", "traces"}, {"id", id}, {"after", after}}});
  const auto result = execute({{"action", action},
                               {"project", args.at("project")},
                               {"expectedRevision", args.at("expectedRevision")},
                               {"changes", changes}});
  auto output = result;
  output["changes"] = changes;
  output["trace"] = std::move(after);
  return output;
}

}  // namespace scadagent::eda
