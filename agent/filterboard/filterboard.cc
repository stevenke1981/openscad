#include "filterboard.h"

#include "agent.h"
#include "cam/cam.h"
#include "dfm/dfm.h"
#include "eda/mna.h"
#include "multilayer/factory.h"
#include "x2/x2.h"

#include <array>
#include <cmath>
#include <format>
#include <numbers>
#include <stdexcept>
#include <string>
#include <utility>
#include <tuple>
#include <string_view>

namespace scadagent::eda {
namespace {
double parameter(const Json& args, const char *key, double fallback, double low, double high)
{
  const auto value = args.value(key, fallback);
  if (!std::isfinite(value) || value < low || value > high)
    throw std::invalid_argument(std::format("{} must be in [{}, {}]", key, low, high));
  return value;
}
struct Part {
  std::string id, value, footprint;
  std::array<std::string, 2> nets;
  Point first, second;
  double drill;
};
Json layout(const std::array<Part, 4>& parts, double width)
{
  Json pads = Json::array();
  for (const auto& part : parts) {
    for (int i = 0; i < 2; ++i) {
      const auto point = i == 0 ? part.first : part.second;
      pads.push_back({{"name", std::format("{}.{}", part.id, i + 1)},
                      {"net", part.nets[i]},
                      {"x", point[0]},
                      {"y", point[1]},
                      {"diameter", part.drill == 1.0 ? 1.9 : 1.7},
                      {"drill", part.drill}});
    }
  }
  Json traces = Json::array();
  // Use pin identities to derive copper. Coordinates never define net membership.
  for (const auto *net : {"IN", "OUT", "GND"}) {
    Json points = Json::array();
    for (const auto& pad : pads)
      if (pad.at("net") == net) points.push_back({pad.at("x"), pad.at("y")});
    traces.push_back({{"id", std::format("track_{}", net)},
                      {"net", net},
                      {"width", width},
                      {"layer", std::string_view(net) == "GND" ? 2 : 1},
                      {"points", points}});
  }
  return {{"width", 32}, {"height", 18}, {"thickness", 1.6}, {"clearance", 0.25},
          {"layers", 2}, {"pads", pads}, {"traces", traces}, {"vias", Json::array()}};
}

Json artwork(const Json& board)
{
  Json strokes = Json::array();
  const auto line = [&](Json points) {
    strokes.push_back({{"layer", "top"}, {"points", std::move(points)}, {"widthMm", 0.18}});
  };
  // Connector outlines and pin-one bars, resistor box and capacitor outline.
  for (double const x : {3., 29.}) {
    line({{x - 1.55, 6.1}, {x + 1.55, 6.1}, {x + 1.55, 11.6}, {x - 1.55, 11.6}, {x - 1.55, 6.1}});
    line({{x - 1.55, 12.1}, {x + 1.55, 12.1}});
  }
  line({{9.8, 8.6}, {16.2, 8.6}, {16.2, 11.4}, {9.8, 11.4}, {9.8, 8.6}});
  line({{19.7, 3.4}, {25.3, 3.4}, {25.3, 11.6}, {19.7, 11.6}, {19.7, 3.4}});
  // Stroke lettering on the top legend, at least 0.18 mm wide.
  const auto letter = [&](double x, double y, const std::string& path) {
    Json pts = Json::array();
    for (char const c : path) {
      const int k = c - '0';
      const int row = k / 3;
      pts.push_back({x + k % 3 * 0.55, y + row * 0.82});
    }
    line(pts);
  };
  letter(1.5, 13.4, "17");
  letter(3.1, 13.4, "0628");
  letter(26.7, 13.4, "06820");
  letter(28.5, 13.4, "6028");
  letter(30.2, 13.4, "68");
  letter(30.2, 13.4, "71");
  letter(11.6, 13.4, "06853");
  letter(11.6, 13.4, "42");
  letter(13.4, 13.4, "371");
  letter(21.1, 13.4, "8602");
  letter(22.9, 13.4, "371");
  for (double const x : {2.5, 28.5}) {
    line({{x - 0.65, 5.35}, {x + 1.65, 5.35}});
    line({{x - 0.2, 4.9}, {x + 1.2, 4.9}});
    line({{x + 0.15, 4.45}, {x + 0.85, 4.45}});
  }
  Json files = Json::object();
  const Json ink{{"strokes", strokes}};
  for (const auto& [id, kind, layer] :
       std::array<std::tuple<const char *, const char *, int>, 6>{{{"F_Cu", "copper", 1},
                                                                   {"B_Cu", "copper", 2},
                                                                   {"F_Mask", "mask", 1},
                                                                   {"B_Mask", "mask", 2},
                                                                   {"F_Silk", "silk", 1},
                                                                   {"Edge", "profile", 1}}}) {
    const auto result = x2({{"board", board}, {"kind", kind}, {"layer", layer}, {"silk", ink}});
    if (!result.at("valid").get<bool>())
      throw std::runtime_error("filterboard DFM: " + result.at("issues").dump());
    const auto& text = result.at("gerber");
    const auto report = cam({{"gerber", text}, {"fileFunction", result.at("fileFunction")}});
    if (!report.at("valid").get<bool>()) throw std::runtime_error("filterboard CAM readback failed");
    files[std::format("{}.gbr", id)] = text;
  }
  files["PTH.drl"] = multilayerFiles(board).at("drill");
  return files;
}
}  // namespace

Json filterboard(const Json& args)
{
  const double r = parameter(args, "resistanceOhm", 1000, 100, 1000000);
  const double nf = parameter(args, "capacitanceNf", 100, 1, 1000);
  const double v = parameter(args, "inputV", 3.3, 0.1, 5);
  const double width = parameter(args, "traceWidthMm", 0.4, 0.2, 0.8);
  const double c = nf * 1e-9;
  const double cutoff = 1 / (2 * std::numbers::pi * r * c);
  const std::array<Part, 4> parts{{{.id = "J1",
                                    .value = "Input",
                                    .footprint = "Header_1x02_P2.54",
                                    .nets = {"IN", "GND"},
                                    .first = {3, 10},
                                    .second = {3, 7.46},
                                    .drill = 1.0},
                                   {.id = "R1",
                                    .value = std::format("{} ohm", r),
                                    .footprint = "Axial_P10",
                                    .nets = {"IN", "OUT"},
                                    .first = {8, 10},
                                    .second = {18, 10},
                                    .drill = 0.8},
                                   {.id = "C1",
                                    .value = std::format("{} nF", nf),
                                    .footprint = "Radial_P5",
                                    .nets = {"OUT", "GND"},
                                    .first = {22.5, 10},
                                    .second = {22.5, 5},
                                    .drill = 0.8},
                                   {.id = "J2",
                                    .value = "Output",
                                    .footprint = "Header_1x02_P2.54",
                                    .nets = {"OUT", "GND"},
                                    .first = {29, 10},
                                    .second = {29, 7.46},
                                    .drill = 1.0}}};
  auto board = layout(parts, width);
  const auto check = dfm({{"board", board}});
  if (!check.at("valid").get<bool>())
    throw std::runtime_error("filterboard DFM: " + check.at("issues").dump());
  auto files = artwork(board);
  std::string bom = "Reference,Value,Footprint,Quantity\n";
  std::string positions = "Reference,X_mm,Y_mm,Angle_deg,Side\n";
  Json components = Json::array();
  std::string spice = "RC low pass - unloaded\n";
  for (const auto& part : parts) {
    bom += std::format("{},{},{},1\n", part.id, part.value, part.footprint);
    positions +=
      std::format("{},{},{},{},Top\n", part.id, (part.first[0] + part.second[0]) / 2,
                  (part.first[1] + part.second[1]) / 2, part.first[0] == part.second[0] ? 270 : 0);
    if (part.id == "J2") continue;
    const bool source = part.id == "J1";
    const auto name = source ? std::string("V1") : part.id;
    const double value = source ? v : part.id == "R1" ? r : c;
    Json device{{"name", name},
                {"type", name.substr(0, 1)},
                {"value", value},
                {"a", part.nets[0]},
                {"b", part.nets[1] == "GND" ? "0" : part.nets[1]}};
    if (source) device["ac"] = 1;
    spice += std::format("{} {} {} {}{}\n", name, part.nets[0], device.at("b").get<std::string>(), value,
                         source ? " AC 1" : "");
    components.push_back(device);
  }
  files["bom.csv"] = bom;
  files["placement.csv"] = positions;
  files["filter.cir"] = spice + std::format(".ac dec 20 {} {}\n.end\n", cutoff / 100, cutoff * 100);
  const auto result =
    mna({{"components", components},
         {"sweep",
          {{"type", "ac"}, {"scale", "lin"}, {"start", cutoff}, {"stop", cutoff * 2}, {"points", 2}}}});
  const auto& voltage = result.at("samples").front().at("voltages").at("out");
  if (std::abs(voltage.at("real").get<double>() - 0.5) > 1e-8 ||
      std::abs(voltage.at("imag").get<double>() + 0.5) > 1e-8)
    throw std::runtime_error("MNA at cutoff disagrees with the ideal unloaded RC transfer function");
  return {{"valid", true},
          {"board", std::move(board)},
          {"components", components},
          {"files", std::move(files)},
          {"cutoffHz", cutoff},
          {"timeConstantS", r * c},
          {"voltageAtCutoff", voltage},
          {"dfmChecks", check.at("checks")}};
}
}  // namespace scadagent::eda
