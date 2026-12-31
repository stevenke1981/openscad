#include "agent.h"
#include <cstddef>
#include <initializer_list>
#include "powerboard.h"
#include "revb.h"
#include "dfm/dfm.h"
#include "multilayer/factory.h"
#include "planes/planes.h"
#include "x2/x2.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>

namespace scadagent::eda::power {
namespace {
Json legend(bool b)
{
  // Single stroke glyphs on a 3 by 5 grid, lowest row 0,1,2.
  const std::map<char, std::string> glyph{{'0', "0CE20"},
                                          {'1', "AD1"},
                                          {'2', "CE8602"},
                                          {'3', "CE20 68"},
                                          {'4', "C68 E2"},
                                          {'5', "EC6820"},
                                          {'F', "0CE 68"},
                                          {'B', "0CD86 6820"},
                                          {'V', "C31 15E"},
                                          {'G', "EC0287"},
                                          {'N', "0C2E"},
                                          {'D',
                                           "0CB52"
                                           "0"},
                                          {'C', "EC02"},
                                          {'U', "C02E"},
                                          {'A', "09DB2 68"},
                                          {'R', "0CE86 62"},
                                          {'J',
                                           "E20"
                                           "3"},
                                          {'T', "CE D1"},
                                          {'P', "0CE86"},
                                          {'K', "C0 E62"},
                                          {'+', "A4 68"},
                                          {'-', "68"}};
  Json strokes = Json::array();
  const auto line = [&](const Json& points) {
    strokes.push_back({{"layer", "top"}, {"widthMm", .17}, {"points", points}});
  };
  const auto label = [&](double x, double y, std::string_view text) {
    for (const char c : text) {
      Json path = Json::array();
      for (const char k : glyph.at(c)) {
        if (k == ' ') {
          line(path);
          path = Json::array();
          continue;
        }
        const int index = k >= 'A' ? k - 'A' + 10 : k - '0';
        const int row = index / 3;
        path.push_back({x + .52 * (index % 3), y + .39 * row});
      }
      line(path);
      x += 1.55;
    }
  };
  if (b) {
    label(17.7, 29, "5V");
    label(9.7, 22, "J1");
    label(4.7, 8, "R2");
    label(16, 8, "R3");
    label(21, 13, "F1");
    label(32.5, 13, "D2");
    label(30, 26, "D3");
    label(38.5, 19, "K");
    label(24.5, 25, "K");
    label(25, 6, "P4");
    label(29, 6, "B");
    line({{36, 14.6}, {36, 17.5}});
    line({{26.7, 21}, {26.7, 25}});
    line({{5.1, 14.7}, {16.9, 14.7}, {16.9, 21.3}, {5.1, 21.3}, {5.1, 14.7}});
  } else label(15.7, 30.2, "5V");
  const auto first = strokes.size();
  label(25, 30.2, "3V3");
  label(35, 30.2, "GND");
  label(19.4, 24.85, "C1");
  label(26.4, 24.85, "C2");
  label(22, 13.8, "U1");
  label(34.7, 8, "R1");
  label(39.8, 19.35, "D1");
  label(43, 13.8, "A");
  label(43, 16.5, "K");
  label(47.7, 21.3, "J2");
  label(51, 18.5, "3V3");
  label(51, 16, "GND");
  if (!b) {
    label(9.3, 6, "J1");
    label(16, 5, "P4");
    label(20, 5, "5V");
    label(24.4, 5, "3V3");
  }
  line({{19.5, 16}, {27.4, 16}, {27.4, 20.35}, {19.5, 20.35}, {19.5, 16}});
  line({{19.5, 16.35}, {27.4, 16.35}});
  line({{32.8, 9.6}, {39.2, 9.6}, {39.2, 12.4}, {32.8, 12.4}, {32.8, 9.6}});
  line({{46.9, 14.8}, {50.5, 14.8}, {50.5, 21}, {46.9, 21}, {46.9, 14.8}});
  if (b)
    for (std::size_t i = first; i < strokes.size(); ++i)
      for (auto& p : strokes[i]["points"]) p[0] = p[0].get<double>() + 24;
  return {{"strokes", strokes}};
}
void checkKeepouts(const Json& design)
{
  const auto& board = design.at("board");
  for (const auto& hole : design.at("mounts")) {
    const double x = hole.at("x"), y = hole.at("y"), radius = hole.at("keepoutRadius");
    const auto check = [&](double a, double b, double c, double d, double width) {
      const double u = c - a, v = d - b, n = u * u + v * v;
      const double s = n > 0 ? std::clamp(((x - a) * u + (y - b) * v) / n, 0., 1.) : 0;
      if (std::hypot(x - a - s * u, y - b - s * v) < radius + width / 2)
        throw std::runtime_error(
          std::format("Copper inside mounting keepout {},{}: {},{} to {},{}", x, y, a, b, c, d));
    };
    for (const auto& p : board.at("pads"))
      check(p.at("x"), p.at("y"), p.at("x"), p.at("y"), p.at("diameter"));
    for (const auto& trace : board.at("traces")) {
      const auto& path = trace.at("points");
      for (std::size_t i = 1; i < path.size(); ++i)
        check(path[i - 1][0], path[i - 1][1], path[i][0], path[i][1], trace.at("width"));
    }
  }
}
}  // namespace
Json fabricate(const Json& design, bool includeFiles)
{
  const auto& board = design.at("board");
  checkKeepouts(design);
  const bool b = design.contains("revision");
  const auto silk = legend(b);
  const auto check = dfm({{"board", board}, {"silk", silk}});
  if (!check.at("valid").get<bool>())
    throw std::runtime_error("Power board DFM " + check.at("issues").dump());
  Json zones = Json::array();
  for (int i : {2, 3})
    zones.push_back({{"id", std::format("plane{}", i)},
                     {"net", i == 2 ? "GND" : "V33"},
                     {"layer", i},
                     {"thermalGap", .30},
                     {"spokeWidth", .38},
                     {"removeIslands", true},
                     {"points",
                      {{1, 8},
                       {8, 8},
                       {8, 1},
                       {48, 1},
                       {48, 8},
                       {55, 8},
                       {55, 28},
                       {48, 28},
                       {48, 35},
                       {8, 35},
                       {8, 28},
                       {1, 28}}}});
  // Leave a window around the connector's slotted lands. Ground returns
  // under both CC resistors and the protection network connect to L2.
  if (b)
    for (auto& zone : zones)
      zone["points"] = {{1, 8},   {8, 8},  {8, 1},  {72, 1}, {72, 8}, {79, 8},  {79, 28}, {72, 28},
                        {72, 35}, {8, 35}, {8, 28}, {1, 28}, {1, 21}, {17, 21}, {17, 15}, {1, 15}};

  Json summary = Json::array();
  // Each plane is on its own layer and has its own net. Tile them independently.
  for (const auto& zone : zones) {
    const auto plane = planes({{"board", board}, {"zones", Json::array({zone})}}).at("fills").at(0);
    if (plane.at("areaMm2") <= 0 ||
        plane.at("thermalCount") != (plane.at("layer") == 2 ? (b ? 9 : 7) : 5))
      throw std::runtime_error("Incomplete power plane");
    summary.push_back({{"layer", plane.at("layer")},
                       {"net", plane.at("net")},
                       {"areaMm2", plane.at("areaMm2")},
                       {"thermals", plane.at("thermalCount")},
                       {"regions", plane.at("regions").size()}});
  }
  Json result{{"dfmChecks", check.at("checks")},
              {"zones", zones},
              {"planes", summary},
              {"drills", check.at("holeCount")}};
  if (!includeFiles) return result;
  Json files = Json::object();
  for (const auto& [name, kind, layer] :
       std::initializer_list<std::tuple<std::string, std::string, int>>{{"F_Cu", "copper", 1},
                                                                        {"In1_GND", "copper", 2},
                                                                        {"In2_3V3", "copper", 3},
                                                                        {"B_Cu", "copper", 4},
                                                                        {"F_Mask", "mask", 1},
                                                                        {"B_Mask", "mask", 4},
                                                                        {"F_Silk", "silk", 1},
                                                                        {"Edge", "profile", 1}}) {
    Json query{{"board", board}, {"kind", kind}, {"layer", layer}, {"silk", silk}};
    if (layer == 2 || layer == 3) query["zones"] = Json::array({zones[layer - 2]});
    const auto x = x2(query);
    if (!x.value("camVerified", false)) throw std::runtime_error("Power board CAM " + name);
    files[name + ".gbr"] = x.at("gerber");
  }
  files["PTH.drl"] = multilayerFiles(board).at("drill");
  std::string npth = "M48\nMETRIC,TZ\nT01C3.2000\n%\nG90\nG05\nT01\n";
  for (const auto& p : design.at("mounts"))
    npth += std::format("X{:.4f}Y{:.4f}\n", p.at("x").get<double>(), p.at("y").get<double>());
  files["NPTH.drl"] = npth + "M30\n";
  if (b) revb::plate(files, board);
  result["files"] = files;
  return result;
}
}  // namespace scadagent::eda::power
