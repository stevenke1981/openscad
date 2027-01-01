#include "x2.h"
#include "cam/cam.h"
#include "dfm/dfm.h"
#include "pads/pads.h"
#include "planes/planes.h"
#include "agent.h"
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <ios>
#include <locale>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
namespace scadagent::eda {
namespace {
void requireX2(bool ok, const char *message)
{
  if (!ok) throw std::invalid_argument(message);
}
std::string attr(const std::string& value)
{
  requireX2(!value.empty() && value.size() <= 127, "Expected 1-127 bytes in X2 attribute");
  for (unsigned char const c : value)
    requireX2(c >= 32 && c <= 126 && c != '%' && c != '*' && c != ',' && c != '\\',
              "Unsafe Gerber attribute, use plain ASCII names");
  return value;
}
std::int64_t nm(double mm)
{
  requireX2(std::isfinite(mm) && std::abs(mm) < 10000, "Coordinate exceeds X2 4.6 grid");
  return std::llround(mm * 1e6);
}
std::string xy(Point p)
{
  return "X" + std::to_string(nm(p[0])) + "Y" + std::to_string(nm(p[1]));
}
struct Writer {
  std::map<std::pair<std::string, std::int64_t>, int> codes;
  std::string definitions, objects;
  std::size_t attributes = 3, count = 0;
  void select(double mm, const std::string& role)
  {
    const auto size = nm(mm);
    requireX2(size > 0, "Non-positive aperture");
    const auto [it, added] = codes.try_emplace({role, size}, static_cast<int>(codes.size()) + 10);
    const auto code = "D" + std::to_string(it->second);
    if (added) {
      std::ostringstream spec;
      spec.imbue(std::locale::classic());
      spec << "%AD" << code << "C," << std::fixed << std::setprecision(6)
           << static_cast<double>(size) / 1e6 << "*%\n";
      if (!role.empty()) {
        definitions += "%TA.AperFunction," + role + "*%\n" + spec.str() + "%TD*%\n";
        ++attributes;
      } else definitions += spec.str();
    }
    objects += code + "*\n";
  }
  void net(const std::string& name)
  {
    objects += "%TO.N," + attr(name) + "*%\n";
    ++attributes;
  }
  void pin(const std::string& name)
  {
    const auto split = name.rfind('.');
    if (split == std::string::npos) return;
    objects += "%TO.P," + attr(name.substr(0, split)) + "," + attr(name.substr(split + 1)) + "*%\n";
    ++attributes;
  }
  void path(const std::vector<Point>& points, bool region = false)
  {
    requireX2(points.size() >= (region ? 3uz : 2uz), "Insufficient Gerber vertices");
    if (region) objects += "G36*\n";
    objects += xy(points.front()) + "D02*\n";
    for (std::size_t i = 1; i < points.size(); ++i) objects += xy(points[i]) + "D01*\n";
    if (region) objects += xy(points.front()) + "D01*\nG37*\n";
    ++count;
  }
};
}  // namespace
Json x2(const Json& args)
{
  const auto board = fabricationBoard(args);
  pads::requireRound(board, "x2");  // flashes are circles of the pad diameter
  const int layers = board.at("layers");
  const auto kind = args.value("kind", "copper");
  const auto rawLayer = args.value("layer", Json(1));
  requireX2(rawLayer.is_number_integer() && rawLayer >= 1 && rawLayer <= layers, "Invalid X2 layer");
  const int layer = rawLayer.get<int>();
  const bool outer = layer == 1 || layer == layers;
  const std::string side = layer == 1 ? "Top" : layer == layers ? "Bot" : "Inr";
  const bool copper = kind == "copper", mask = kind == "mask", paste = kind == "paste",
             ink = kind == "silk";
  requireX2(copper || mask || paste || ink || kind == "profile",
            "Choose copper, mask, paste, silk or profile");
  requireX2(outer || copper, "Non-copper artwork requires an outer layer");
  const auto settings = args.value("rules", Json::object());
  const auto check =
    dfm({{"board", board}, {"rules", settings}, {"silk", args.value("silk", Json::object())}});
  if (!check.at("valid").get<bool>())
    return {
      {"valid", false}, {"reason", "Resolve DFM issues before export"}, {"issues", check.at("issues")}};
  const double expansion = check.at("rules").at("maskClearanceMm");
  const auto empty = Json::array();
  Writer out;
  Json strokes = Json::array(), flashes = Json::array();
  int thermalCount = 0;
  Json regions = Json::array();
  std::string function;
  if (kind == "profile") {
    function = "Profile,NP";
    const double w = board.at("width"), h = board.at("height");
    // Use a visible 100 um stroke. The board outline follows the path centre.
    out.select(0.1, "Profile");
    out.path({{0, 0}, {w, 0}, {w, h}, {0, h}, {0, 0}});
  } else if (ink) {
    function = "Legend," + side;
    for (const auto& stroke : args.at("silk").at("strokes")) {
      if (stroke.at("layer") != (layer == 1 ? "top" : "bottom")) continue;
      const double width = stroke.at("widthMm");
      const auto points = stroke.at("points").get<std::vector<Point>>();
      for (const auto& p : points)
        requireX2(p[0] >= width / 2 && p[1] >= width / 2 && p[0] + width / 2 <= board.at("width") &&
                    p[1] + width / 2 <= board.at("height"),
                  "Silk crosses board edge");
      out.select(width, "");
      out.path(points);
      strokes.push_back({{"points", points}, {"width", width}});
    }
  } else {
    if (copper) function = "Copper,L" + std::to_string(layer) + "," + side;
    else function = std::string(mask ? "Soldermask," : "Paste,") + side;
    for (const bool via : {false, true}) {
      for (const auto& pad : board.value(via ? "vias" : "pads", empty)) {
        const bool drilled = pad.value("drill", 0.) > 0;
        if (drilled ? (layer < pad.value("fromLayer", 1) || layer > pad.value("toLayer", layers))
                    : layer != pad.value("layer", 1))
          continue;
        if (paste && drilled) continue;
        const auto *role = via ? "ViaPad" : drilled ? "ComponentPad" : "SMDPad,CuDef";
        out.select(pad.at("diameter").get<double>() + (mask ? 2 * expansion : 0), copper ? role : "");
        if (copper) {
          out.net(pad.at("net"));
          if (outer && !via) out.pin(pad.at("name"));
        }
        flashes.push_back({{"x", pad.at("x")},
                           {"y", pad.at("y")},
                           {"diameter", pad.at("diameter").get<double>() + (mask ? 2 * expansion : 0)}});
        out.objects += xy({pad.at("x"), pad.at("y")}) + "D03*\n";
        ++out.count;
        if (copper) out.objects += "%TD*%\n";
      }
    }
    if (copper) {
      for (const auto& trace : board.value("traces", empty)) {
        if (trace.value("layer", 1) != layer) continue;
        out.select(trace.at("width"), "Conductor");
        out.net(trace.at("net"));
        strokes.push_back({{"width", trace.at("width")}, {"points", trace.at("points")}});
        out.path(trace.at("points").get<std::vector<Point>>());
        out.objects += "%TD*%\n";
      }
      if (args.contains("zones")) {
        const auto result = planes({{"board", board}, {"zones", args.at("zones")}, {"layer", layer}});
        for (const auto& fill : result.at("fills")) {
          if (fill.at("layer") != layer || fill.at("regions").empty()) continue;
          thermalCount += fill.value("thermalCount", 0);
          out.net(fill.at("net"));
          out.objects += "%TA.AperFunction,Conductor*%\n";
          ++out.attributes;
          for (const auto& poly : fill.at("regions")) {
            regions.push_back(poly);
            out.path(poly.get<std::vector<Point>>(), true);
          }
          out.objects += "%TD*%\n";
        }
      }
    }
  }
  requireX2(out.count > 0, "No objects for selected X2 artwork");
  const std::string polarity = mask ? "Negative" : "Positive";
  std::string gerber = "%TF.GenerationSoftware,OpenSCAD,EDAStudio,1.15.0*%\n%TF.FileFunction," +
                       function + "*%\n%TF.FilePolarity," + polarity + "*%\n%FSLAX46Y46*%\n%MOMM*%\n";
  gerber += out.definitions;
  gerber += "%LPD*%\nG01*\n";
  gerber += out.objects;
  gerber += "M02*\n";
  requireX2(gerber.size() <= 1024uz * 1024, "Reduce X2 artwork to at most one MiB");
  const auto readback = cam({{"gerber", gerber}, {"fileFunction", function}});
  if (!readback.at("valid").get<bool>())
    throw std::invalid_argument("X2 readback: " + readback.at("reason").get<std::string>());
  requireX2(readback.at("objectCount") == out.count && readback.at("regions").size() == regions.size() &&
              readback.at("artwork").at("flashes").size() == flashes.size(),
            "CAM object count mismatch");
  return {{"valid", true},
          {"camVerified", true},
          {"layer", layer},
          {"kind", kind},
          {"fileFunction", function},
          {"filePolarity", polarity},
          {"attributeCount", out.attributes},
          {"objectCount", out.count},
          {"regions", std::move(regions)},
          {"thermalCount", thermalCount},
          {"artwork",
           {{"width", board.at("width")},
            {"height", board.at("height")},
            {"flashes", std::move(flashes)},
            {"strokes", std::move(strokes)}}},
          {"gerber", std::move(gerber)}};
}
}  // namespace scadagent::eda
