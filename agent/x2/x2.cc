#include "x2.h"
#include "cam/cam.h"
#include "dfm/dfm.h"
#include "pads/pads.h"
#include "planes/planes.h"
#include "agent.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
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
// Circles lie on the nanometre grid.
pads::Aperture circle(double mm)
{
  const auto size = nm(mm);
  requireX2(size > 0, "Non-positive aperture");
  return pads::roundAperture(static_cast<double>(size) / 1e6);
}
// Flash of a pad or via, widened by grow, with its entry for the artwork preview.
std::pair<pads::Aperture, Json> flash(const Json& pad, double grow)
{
  Json shown{{"x", pad.at("x")}, {"y", pad.at("y")}};
  if (!pad.contains("outline")) {
    const double diameter = pad.at("diameter").get<double>() + 2 * grow;
    shown["diameter"] = diameter;
    return {circle(diameter), std::move(shown)};
  }
  const auto outline = pads::outline(pad);
  auto aperture = pads::aperture(outline, grow);
  shown["diameter"] = outline.enclosing() + 2 * grow;
  // The preview draws upright rectangles and ovals, and the enclosing circle of anything else.
  if (aperture.shapes.empty() && aperture.rotation == 0) {
    const bool oval = aperture.corner >= std::min(aperture.width, aperture.height) / 2 - 1e-9;
    shown["shape"] = oval ? "O" : "R";
    shown["width"] = aperture.width;
    shown["height"] = aperture.height;
  }
  return {std::move(aperture), std::move(shown)};
}
// Solder mask opening of an unplated hole or slot.
pads::Aperture opening(const pads::Hole& hole, double grow)
{
  return pads::aperture(pads::normalized({.center = hole.center,
                                          .width = hole.length,
                                          .height = hole.diameter,
                                          .corner = hole.diameter / 2,
                                          .rotation = hole.rotation}),
                        grow);
}
struct Writer {
  std::map<std::pair<std::string, pads::Aperture>, int> codes;
  std::string definitions, objects;
  std::size_t attributes = 3, count = 0;
  void select(const pads::Aperture& shape, const std::string& role)
  {
    const auto [it, added] = codes.try_emplace({role, shape}, static_cast<int>(codes.size()) + 10);
    if (added) {
      const auto spec = pads::apertureText(it->second, shape);
      if (!role.empty()) {
        definitions += "%TA.AperFunction," + role + "*%\n" + spec + "%TD*%\n";
        ++attributes;
      } else definitions += spec;
    }
    objects += "D" + std::to_string(it->second) + "*\n";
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
    auto number = name.substr(split + 1);
    // Pads of a footprint that share a number carry the suffixes @2, @3, ..
    if (const auto repeat = number.rfind('@'); repeat != std::string::npos && repeat > 0)
      number.resize(repeat);
    objects += "%TO.P," + attr(name.substr(0, split)) + "," + attr(number) + "*%\n";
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
    out.select(circle(0.1), "Profile");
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
      out.select(circle(width), "");
      out.path(points);
      strokes.push_back({{"points", points}, {"width", width}});
    }
  } else {
    if (copper) function = "Copper,L" + std::to_string(layer) + "," + side;
    else function = std::string(mask ? "Soldermask," : "Paste,") + side;
    const auto unplated = pads::unplated(board);
    // The copper around an unplated hole is a ring of its net at the hole position.
    const auto ring = [&](const Json& pad) {
      return std::ranges::any_of(unplated, [&](const pads::Hole& hole) {
        return hole.net == pad.at("net").get_ref<const std::string&>() &&
               std::hypot(hole.center[0] - pad.at("x").get<double>(),
                          hole.center[1] - pad.at("y").get<double>()) < 1e-6;
      });
    };
    for (const bool via : {false, true}) {
      for (const auto& pad : board.value(via ? "vias" : "pads", empty)) {
        const bool drilled = pad.value("drill", 0.) > 0;
        if (drilled ? (layer < pad.value("fromLayer", 1) || layer > pad.value("toLayer", layers))
                    : layer != pad.value("layer", 1))
          continue;
        const bool washer = !via && !drilled && ring(pad);
        if (paste && (drilled || washer)) continue;
        const auto *role = via       ? "ViaPad"
                           : drilled ? "ComponentPad"
                           : washer  ? "WasherPad"
                                     : "SMDPad,CuDef";
        auto [aperture, shown] = flash(pad, mask ? expansion : 0);
        out.select(aperture, copper ? role : "");
        if (copper) {
          out.net(pad.at("net"));
          if (outer && !via) out.pin(pad.at("name"));
        }
        flashes.push_back(std::move(shown));
        out.objects += xy({pad.at("x"), pad.at("y")}) + "D03*\n";
        ++out.count;
        if (copper) out.objects += "%TD*%\n";
      }
    }
    if (mask)
      for (const auto& hole : unplated) {
        out.select(opening(hole, expansion), "");
        flashes.push_back(
          {{"x", hole.center[0]}, {"y", hole.center[1]}, {"diameter", hole.length + 2 * expansion}});
        out.objects += xy(hole.center) + "D03*\n";
        ++out.count;
      }
    if (copper) {
      for (const auto& trace : board.value("traces", empty)) {
        if (trace.value("layer", 1) != layer) continue;
        out.select(circle(trace.at("width")), "Conductor");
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
