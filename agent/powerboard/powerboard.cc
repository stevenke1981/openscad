#include "agent.h"
#include <cstddef>
#include "powerboard.h"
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
void simplify(Json& board)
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
      if (multilayer(board).at("valid") == true) break;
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
      connections.push_back({{"id", net + std::to_string(i)},
                             {"net", net},
                             {"from", pins[i - 1]},
                             {"to", pins[i]},
                             {"fromLayer", layer},
                             {"toLayer", layer}});
  };
  chain("VBUS", {"J1.7", "TP1.1", "C1.2", "U1.2"});
  chain("V33", {"R1.1", "U1.3", "C2.1", "TP2.1", "J2.1"});
  chain("LED", {"R1.2", "D1.1"});
  chain("GND", {"J1.8", "C1.1", "U1.1", "C2.2", "TP3.1", "D1.2", "J2.2"});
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
    throw std::runtime_error("Failed to route power board on outer layers");
  board = result.at("board");
  simplify(board);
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
  for (const auto& key : args.items()) {
    const auto& k = key.key();
    if (k != "inputV" && k != "loadMa" && k != "ledOhm" && k != "lidHeightMm" && k != "fabrication" &&
        k != "requireOcct")
      throw std::invalid_argument("Unknown powerboard option " + k);
    if ((k == "fabrication" || k == "requireOcct") && !key.value().is_boolean())
      throw std::invalid_argument("Expected boolean " + k);
  }
  const double input = parameter(args, "inputV", 5, 4.75, 5.25);
  const double ma = parameter(args, "loadMa", 50, 0, 80);
  const double ohms = parameter(args, "ledOhm", 1000, 680, 3300);
  const double lid = parameter(args, "lidHeightMm", 14, 2, 40);
  auto design = power::populate(ohms);
  design["routing"] = route(design);
  design["power"] = power::simulate(design, input, ma);
  const auto fit = power::enclosure(design, lid);
  design["caseFit"] = fit;
  const bool checked = fit.at("checksPerformed");
  const bool ok = checked ? fit.at("valid").get<bool>() : !args.value("requireOcct", false);
  design["manufacturing"] = power::fabricate(design, ok && args.value("fabrication", false));
  design["valid"] = ok;
  design["format"] = "openscad.powerboard/1";
  return design;
}
}  // namespace scadagent::eda
