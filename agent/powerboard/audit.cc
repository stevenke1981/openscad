// Deliberately independent of the X2 writer, CAM reader, plane engine and drill exporter.
// Accept only the metric, positive-copper P4 dialect. All coordinates are checked against
// the input design, including the contact slots and separate NPTH program.
#include "agent.h"
#include <cstddef>
#include <exception>
#include <system_error>
#include "revb.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace scadagent::eda::power::revb {
namespace {
void check(bool ok, const std::string& message)
{
  if (!ok) throw std::invalid_argument(message);
}
double number(std::string_view s)
{
  double n = 0;
  const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
  check(r.ec == std::errc{} && r.ptr == s.data() + s.size() && std::isfinite(n), "invalid coordinate");
  return n;
}
bool near(double a, double b)
{
  return std::abs(a - b) < 1e-6;
}
Point point(std::string_view s, double unit)
{
  const auto y = s.find('Y');
  check(s.starts_with('X') && y != s.npos, "missing XY");
  return {number(s.substr(1, y - 1)) * unit, number(s.substr(y + 1)) * unit};
}
void drills(const std::string& data, const Json& holes)
{
  std::istringstream stream(data);
  std::string line;
  std::map<std::string, double> tools;
  std::size_t hits = 0;
  double diameter = 0;
  bool metric = false, done = false;
  while (std::getline(stream, line)) {
    check(!done, "trailing drill command");
    if (line == "METRIC,TZ") metric = true;
    else if (line == "M30") done = true;
    else if (line.starts_with('T')) {
      const auto c = line.find('C');
      if (c == std::string::npos) diameter = tools.at(line);
      else tools[line.substr(0, c)] = number(line.substr(c + 1));
    } else if (line.starts_with('X')) {
      const auto& h = holes.at(hits++);
      const auto g = line.find("G85");
      check((g != std::string::npos) == h.contains("slot") && near(h.at("drill"), diameter),
            "tool or slot mismatch");
      const auto a = point(line.substr(0, g), 1),
                 b = h.contains("slot") ? point(line.substr(g + 3), 1) : a;
      check(near((a[0] + b[0]) / 2, h.at("x")) && near((a[1] + b[1]) / 2, h.at("y")), "drill location");
      if (h.contains("slot"))
        for (const int i : {0, 1})
          check(near(std::abs(b[i] - a[i]) + diameter, h.at("slot")[i]), "slot extent");
    } else
      check(line == "M48" || line == "%" || line == "G90" || line == "G05", "unsupported drill command");
  }
  check(hits == holes.size() && metric && done, "incomplete drill program");
}
struct Tool {
  double x, y;
};
double gap(Point p, const std::vector<Point>& poly)
{
  bool inside = false;
  double best = 1e6;
  for (std::size_t i = 1; i < poly.size(); ++i) {
    const auto a = poly[i - 1], b = poly[i];
    const double x = p[0] - a[0], y = p[1] - a[1], dx = b[0] - a[0], dy = b[1] - a[1],
                 m = dx * dx + dy * dy;
    if ((a[1] > p[1]) != (b[1] > p[1]) && x < y * dx / dy) inside = !inside;
    const double t = m > 0 ? std::clamp((x * dx + y * dy) / m, 0., 1.) : 0;
    best = std::min(best, std::hypot(x - t * dx, y - t * dy));
  }
  return inside ? 0 : best;
}
void layer(const Json& d, const Json& m, const std::string& data, const std::string& function, int index)
{
  const bool mask = function.starts_with("Soldermask"), copper = function.starts_with("Copper");
  const bool plane = index == 2 || index == 3;
  const auto& board = d.at("board");
  const auto& pads = board.at("pads");
  const auto& holes = d.at("mounts");
  std::vector<double> gaps(pads.size() + holes.size(), 1e6);
  std::istringstream stream(data);
  std::map<std::string, Tool> tools;
  std::string line, net;
  bool region = false, metric = false, scale = false, role = false, polarity = false, end = false;
  std::size_t flash = 0, track = 0, regions = 0, lines = 0;
  double area = 0;
  Tool tool{};
  std::vector<Point> path;
  Json tracks = Json::array();
  for (const auto& t : board.at("traces"))
    if (t.at("layer") == index) tracks.push_back(t);
  while (std::getline(stream, line)) {
    check(!end, "trailing commands");
    if (line == "M02*") end = true;
    else if (line == "%MOMM*%") metric = true;
    else if (line == "%FSLAX46Y46*%") scale = true;
    else if (line == "%TF.FileFunction," + function + "*%") role = true;
    else if (line == (mask ? "%TF.FilePolarity,Negative*%" : "%TF.FilePolarity,Positive*%"))
      polarity = true;
    else if (line.starts_with("%ADD")) {
      const auto c = line.find(',');
      check(c >= 6 && c < line.size() && line.ends_with("*%"), "aperture syntax");
      const auto dims = line.substr(c + 1, line.size() - c - 3);
      const auto split = dims.find('X');
      const double w = number(dims.substr(0, split));
      check(line[c - 1] == (split == std::string::npos ? 'C' : 'O'), "aperture type");
      tools[line.substr(4, c - 5)] = {
        .x = w, .y = split == std::string::npos ? w : number(dims.substr(split + 1))};
    } else if (line.starts_with('D')) tool = tools.at(line.substr(1, line.size() - 2));
    else if (line.starts_with("%TO.N,")) net = line.substr(6, line.size() - 8);
    else if (line == "%TD*%") net.clear();
    else if (line == "G36*") {
      region = true;
      path.clear();
    } else if (line == "G37*") {
      check(region && plane && path.size() >= 4 && path.front() == path.back(), "open plane");
      double twice = 0;
      for (std::size_t i = 1; i < path.size(); ++i)
        twice += path[i - 1][0] * path[i][1] - path[i][0] * path[i - 1][1];
      area += std::abs(twice) / 2;
      for (std::size_t i = 0; i < gaps.size(); ++i) {
        const auto& h = i < pads.size() ? pads[i] : holes[i - pads.size()];
        gaps[i] = std::min(gaps[i], gap({h.at("x"), h.at("y")}, path));
      }
      ++regions;
      region = false;
    } else if (line.starts_with('X')) {
      const auto xy = point(line.substr(0, line.size() - 4), 1e-6);
      check(xy[0] >= 0 && xy[1] >= 0 && xy[0] <= board.at("width").get<double>() &&
              xy[1] <= board.at("height").get<double>(),
            "off board");
      if (line.ends_with("D03*")) {
        const auto& p = pads.at(flash++);
        const double w = p.at("diameter"), extra = mask ? .1 : 0;
        check(near(xy[0], p.at("x")) && near(xy[1], p.at("y")) && near(tool.x, w + extra) &&
                near(tool.y, p.value("landHeight", w) + extra),
              "land geometry");
        if (copper) check(net == p.at("net").get_ref<const std::string&>(), "pad net");
        if (p.contains("slot"))
          check(tool.x - p.at("slot")[0].get<double>() > .149 &&
                  tool.y - p.at("slot")[1].get<double>() > .149,
                "slot ring");
      } else {
        if (line.ends_with("D02*")) path.clear();
        else {
          check(line.ends_with("D01*") && !path.empty(), "invalid draw");
          ++lines;
        }
        path.push_back(xy);
        if (region) check(net == (index == 2 ? "GND" : "V33"), "plane polarity or net");
        else if (copper) {
          const auto& t = tracks.at(track);
          const auto& pt = t.at("points").at(path.size() - 1);
          check(net == t.at("net").get_ref<const std::string&>() && near(tool.x, t.at("width")) &&
                  near(xy[0], pt[0]) && near(xy[1], pt[1]),
                "track mismatch");
          if (path.size() >= 2 && net != "GND") {
            // Include the two extended shell lands, independently of router obstacles.
            for (double x : {6.68, 15.32}) {
              const auto a = path[path.size() - 2];
              const double dx = xy[0] - a[0], dy = xy[1] - a[1];
              const double delta = dx * dx + dy * dy;
              const auto dist = [&](double y) {
                const double u =
                  delta > 0 ? std::clamp(((x - a[0]) * dx + (y - a[1]) * dy) / delta, 0., 1.) : 0;
                return std::hypot(a[0] + u * dx - x, a[1] + u * dy - y);
              };
              double separation = std::min(dist(17.5), dist(18.5));
              for (auto q : {a, xy})
                separation =
                  std::min(separation, std::hypot(q[0] - x, q[1] - std::clamp(q[1], 17.5, 18.5)));
              if (dx != 0) {
                const double u = (x - a[0]) / dx;
                if (u >= 0 && u <= 1 && std::abs(a[1] + u * dy - 18) <= .5) separation = 0;
              }
              check(separation >= .55 + .19 + tool.x / 2 - 2e-6, "USB shield clearance");
            }
          }
          if (path.size() == t.at("points").size()) ++track;
        }
      }
    } else
      check(line.starts_with("%TF.GenerationSoftware,") || line.starts_with("%TA.AperFunction,") ||
              line.starts_with("%TO.P,") || line == "%LPD*%" || line == "G01*",
            "unknown polarity or command");
  }
  check(metric && scale && role && polarity && end && !region, "incomplete header or trailer");
  if (mask || copper) check(flash == pads.size() && track == tracks.size(), "missing features");
  else check(lines > 0, "empty artwork");
  if (function == "Profile,NP")
    check(path == std::vector<Point>{{0, 0}, {80, 0}, {80, 36}, {0, 36}, {0, 0}}, "outline");
  if (!plane) return;
  const auto& f = m.at("planes").at(index - 2);
  check(regions == f.at("regions") && std::abs(area - f.at("areaMm2").get<double>()) < .01,
        "plane area");
  for (std::size_t i = 0; i < gaps.size(); ++i) {
    if (i >= pads.size()) {
      check(gaps[i] >= 3.5, "mount keepout");
      continue;
    }
    const auto& p = pads[i];
    const double r = p.at("diameter").get<double>() / 2;
    if (p.at("net") != f.at("net")) check(gaps[i] >= r + .19 - 2e-6, "foreign pad clearance");
    else if (!p.contains("slot")) check(gaps[i] < r - 1e-6, "missing thermal");
  }
}
}  // namespace
Json audit(const Json& d, const Json& m, const Json& files)
{
  const std::array<std::string, 8> names = {"F_Cu",   "In1_GND", "In2_3V3", "B_Cu",
                                            "F_Mask", "B_Mask",  "F_Silk",  "Edge"};
  const std::array<std::string, 8> functions = {"Copper,L1,Top", "Copper,L2,Inr",  "Copper,L3,Inr",
                                                "Copper,L4,Bot", "Soldermask,Top", "Soldermask,Bot",
                                                "Legend,Top",    "Profile,NP"};
  std::string current;
  try {
    check(files.is_object() && files.size() == 10, "expected ten files");
    for (std::size_t i = 0; i < names.size(); ++i) {
      current = names[i] + ".gbr";
      layer(d, m, files.at(current).get_ref<const std::string&>(), functions[i],
            i < 4 ? static_cast<int>(i) + 1 : 0);
    }
    for (const bool plated : {true, false}) {
      current = plated ? "PTH.drl" : "NPTH.drl";
      drills(files.at(current).get_ref<const std::string&>(),
             plated ? d.at("board").at("pads") : d.at("mounts"));
    }
    if (m.contains("files")) check(files == m.at("files"), "artwork differs from current design");
    return {{"valid", true},
            {"layers", 8},
            {"programs", 2},
            {"slots", 8},
            {"reader", "P4 standalone metric X2/G85"}};
  } catch (const std::exception& e) {
    return {{"valid", false}, {"file", current}, {"reason", e.what()}};
  }
}
}  // namespace scadagent::eda::power::revb
