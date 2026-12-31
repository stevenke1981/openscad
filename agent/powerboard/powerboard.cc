#include "agent.h"
#include <cstddef>
#include "powerboard.h"
#include "revb.h"
#include "globalroute/globalroute.h"
#include "multilayer/multilayer.h"
#include <algorithm>
#include "wholeboard/wholeboard.h"

#include <cmath>
#include <stdexcept>
#include <string>

namespace scadagent::eda {
namespace {
double parameter(const Json& args, const std::string& key, double fallback, double low, double high)
{
  if (!args.contains(key)) return fallback;
  const auto& item = args.at(key);
  if (!item.is_number() || !std::isfinite(item.get<double>()) || item < low || item > high)
    throw std::invalid_argument("powerboard " + key + " outside supported range");
  return item.get<double>();
}

// Remove grid staircases when a shorter octilinear path is clear. Keep the
// router's detour whenever either clearance or layer rules would be violated.
void simplify(Json& board, const Json& mounts)
{
  for (auto& trace : board.at("traces")) {
    auto& path = trace.at("points");
    if (path.size() <= 2) continue;
    const auto original = path;
    const auto& a = original.front();
    const auto& b = original.back();
    const double x = a[0], y = a[1], u = b[0], v = b[1], dx = u - x, dy = v - y;
    const double diag = std::min(std::abs(dx), std::abs(dy));
    for (const bool first : {true, false}) {
      path = Json::array({a});
      if (diag > 1e-7 && std::abs(std::abs(dx) - std::abs(dy)) > 1e-7) {
        const double sx = std::copysign(diag, dx), sy = std::copysign(diag, dy);
        path.push_back({first ? x + sx : u - sx, first ? y + sy : v - sy});
      }
      path.push_back(b);
      bool clear = true;
      for (const auto& hole : mounts) {
        const Point center{hole.at("x"), hole.at("y")};
        for (std::size_t i = 1; i < path.size(); ++i)
          if (segmentDistance(center, center, path[i - 1].get<Point>(), path[i].get<Point>()) <
              hole.at("keepoutRadius").get<double>() + trace.at("width").get<double>() / 2)
            clear = false;
      }
      if (clear && multilayer(board).at("valid") == true) break;
      path = original;
    }
  }
}
Json route(Json& design)
{
  auto& board = design.at("board");
  Json connections = Json::array();
  // Only the ordering of terminals is specified. The router chooses the paths.
  const auto chain = [&](const std::string& net, const Json& pins) {
    const int layer = net == "GND" ? 4 : 1;
    for (std::size_t i = 1; i < pins.size(); ++i)
      connections.push_back(
        {{"id", net + std::to_string(design.contains("revision") ? connections.size() + 1 : i)},
         {"net", net},
         {"from", pins[i - 1]},
         {"to", pins[i]},
         {"fromLayer", layer},
         {"toLayer", layer}});
  };
  const bool b = design.contains("revision");
  if (b) {
    // The routing kernel uses round pads. A capsule stroke represents
    // the additional copper of each obround until routing and simplification finish.
    for (const auto& p : board.at("pads")) {
      const double length = p.value("landHeight", 0.) - p.at("diameter").get<double>();
      if (length <= 0) continue;
      const double y = p.at("y");
      for (const int layer : {1, 4})
        board["traces"].push_back(
          {{"id", "land_" + p.at("name").get<std::string>() + std::to_string(layer)},
           {"layer", layer},
           {"width", p.at("diameter")},
           {"net", p.at("net")},
           {"points", {{p.at("x"), y - length / 2}, {p.at("x"), y + length / 2}}}});
    }
    chain("CC1", {"J1.A5", "R2.1"});
    chain("CC2", {"J1.B5", "R3.1"});
    chain("VBUS", {"J1.B9", "J1.A9", "F1.1", "TP1.1"});
    chain("FUSED", {"D3.1", "F1.2", "D2.1"});
    chain("VIN", {"D2.2", "C1.2", "U1.2"});
    chain("GND", {"J1.A1", "J1.S1", "R2.2"});
    chain("GND", {"R2.2", "R3.2", "J1.A12", "J1.S2", "D3.2", "C1.1"});
  } else chain("VBUS", {"J1.7", "TP1.1", "C1.2", "U1.2"});
  chain("V33", {"R1.1", "U1.3", "C2.1", "TP2.1", "J2.1"});
  chain("LED", {"R1.2", "D1.1"});
  if (!b) chain("GND", {"J1.8", "C1.1", "U1.1", "C2.2", "TP3.1", "D1.2", "J2.2"});
  else chain("GND", {"C1.1", "U1.1", "C2.2", "TP3.1", "D1.2", "J2.2"});
  const auto result = globalroute({{"board", board},
                                   {"connections", connections},
                                   {"grid", .4},
                                   {"width", .45},
                                   {"diameter", .75},
                                   {"drill", .35},
                                   {"viaCost", 100},
                                   {"maxRipupPasses", 1},
                                   {"searchBudget", 200000}});
  if (!result.at("valid").get<bool>() || !result.at("board").at("vias").empty())
    throw std::runtime_error("Failed to route power board on outer layers: " +
                             result.value("reason", std::string("check grid and terminal clearances")));
  board = result.at("board");
  simplify(board, design.at("mounts"));
  if (b) {
    auto& wires = board.at("traces").get_ref<Json::array_t&>();
    std::erase_if(wires,
                  [](const Json& t) { return t.at("id").get<std::string>().starts_with("land_"); });
  }
  const auto verify = wholeboard({{"board", board}});
  if (!verify.at("valid").get<bool>() || !verify.at("report").at("derivedConnections").empty())
    throw std::runtime_error("Power board failed connectivity or DRC");
  return {{"engine", "globalroute"},
          {"connections", connections},
          {"nets", verify.at("report").at("nets")},
          {"drc", true},
          {"unrouted", 0}};
}
}  // namespace
Json powerboard(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("Expected powerboard object");
  if (args.contains("revision") && args.at("revision") != "A" && args.at("revision") != "B")
    throw std::invalid_argument("Expected powerboard revision A or B");
  const bool b = args.contains("revision") && args.at("revision") == "B";
  for (const auto& key : args.items()) {
    const auto& k = key.key();
    if (k == "revision" || (b && (k == "ambientC" || k == "assemblyToleranceMm" || k == "auditFiles")))
      continue;
    if (b && k == "step" && key.value().is_boolean()) continue;
    if (k != "inputV" && k != "loadMa" && k != "ledOhm" && k != "lidHeightMm" && k != "fabrication" &&
        k != "requireOcct")
      throw std::invalid_argument("Unknown powerboard option " + k);
    if ((k == "fabrication" || k == "requireOcct") && !key.value().is_boolean())
      throw std::invalid_argument("Expected boolean " + k);
  }
  const double input = parameter(args, "inputV", 5, 4.75, 5.25);
  const double ma = parameter(args, "loadMa", 50, 0, 80);
  const double ohms = parameter(args, "ledOhm", 1000, 680, 3300);
  const double lid = parameter(args, "lidHeightMm", b ? 16 : 14, 2, 40);
  const double tolerance = parameter(args, "assemblyToleranceMm", .35, 0, 3);
  const double ambient = parameter(args, "ambientC", 25, -20, 85);
  auto design = b ? power::revb::populate(ohms) : power::populate(ohms);
  design["routing"] = route(design);
  design["power"] = power::simulate(design, input, ma);
  if (b) power::revb::analyze(design, ambient);
  const bool step = args.value("step", false);
  const auto fit =
    b ? power::revb::assembly(design, lid, tolerance, step) : power::enclosure(design, lid);
  design["caseFit"] = fit;
  const bool checked = fit.at("checksPerformed");
  bool ok = checked ? fit.at("valid").get<bool>() : !args.value("requireOcct", false) && !step;
  if (b) ok = ok && design.at("thermal").at("withinRange") == true;
  design["manufacturing"] =
    power::fabricate(design, ok && (args.value("fabrication", false) || args.contains("auditFiles")));
  if (b) {
    auto& m = design.at("manufacturing");
    if (args.contains("auditFiles") || m.contains("files")) {
      m["independentCam"] = power::revb::audit(
        design, m, args.contains("auditFiles") ? args.at("auditFiles") : m.at("files"));
      if (m.at("independentCam").at("valid") != true) ok = false;
      if (!ok || !args.value("fabrication", false)) m.erase("files");
    }
  }
  design["valid"] = ok;
  design["format"] = "openscad.powerboard/1";
  return design;
}
}  // namespace scadagent::eda
