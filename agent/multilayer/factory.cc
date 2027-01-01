#include "factory.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iomanip>
#include <ios>
#include <limits>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"
#include "pads/pads.h"

namespace scadagent {
namespace {
struct Pad {
  std::string name, net;
  pads::Outline outline;
  double x, y, drill;
  int layer;
};
using Apertures = std::map<pads::Aperture, int>;
struct Trace {
  std::string net;
  double width;
  int layer;
  std::vector<std::pair<double, double>> points;
};
struct Via {
  std::string net;
  double x, y, diameter, drill;
  int fromLayer, toLayer;
  std::string kind;
};
struct Plane {
  std::string net;
  int layer;
  double clearance;
};

double number(const Json& value, const std::string& field)
{
  if (!value.is_number()) throw std::invalid_argument(field + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || std::abs(result) > 1'000'000.0)
    throw std::invalid_argument(field + " must be finite and within +/-1000000");
  return result;
}

double fieldNumber(const Json& object, const char *field, double fallback)
{
  return object.contains(field) ? number(object.at(field), field) : fallback;
}

std::string fieldString(const Json& object, const char *field)
{
  if (!object.contains(field) || !object.at(field).is_string() ||
      object.at(field).get<std::string>().empty())
    throw std::invalid_argument(std::string("missing non-empty string field: ") + field);
  return object.at(field).get<std::string>();
}

int layerNumber(const Json& object, int layerCount)
{
  if (!object.contains("layer")) return 1;
  const Json& value = object.at("layer");
  if (!value.is_number_integer()) throw std::invalid_argument("layer must be an integer");
  const auto layer = value.get<long long>();
  if (layer < 1 || layer > layerCount) throw std::invalid_argument("layer is outside board stackup");
  return static_cast<int>(layer);
}

std::int64_t gridValue(double value, int places, const std::string& field)
{
  std::int64_t scale = 1;
  for (int i = 0; i < places; ++i) scale *= 10;
  const double scaled = value * static_cast<double>(scale);
  if (!std::isfinite(scaled) ||
      std::abs(scaled) > static_cast<double>(std::numeric_limits<std::int64_t>::max()))
    throw std::invalid_argument(field + " exceeds fabrication coordinate range");
  const auto rounded = static_cast<std::int64_t>(std::llround(scaled));
  if (std::abs(scaled - static_cast<double>(rounded)) > 1e-6)
    throw std::invalid_argument(field + " is not representable at fabrication precision");
  return rounded;
}

std::string fixedGrid(double value, int places, const std::string& field)
{
  const auto integer = gridValue(value, places, field);
  std::int64_t scale = 1;
  for (int i = 0; i < places; ++i) scale *= 10;
  std::ostringstream out;
  out << std::fixed << std::setprecision(places)
      << static_cast<double>(integer) / static_cast<double>(scale);
  return out.str();
}

std::string xy(double x, double y, const std::string& field)
{
  return "X" + std::to_string(gridValue(x, 6, field + ".x")) + "Y" +
         std::to_string(gridValue(y, 6, field + ".y"));
}

std::string drillXY(double x, double y, const std::string& field)
{
  return "X" + fixedGrid(x, 4, field + ".x") + "Y" + fixedGrid(y, 4, field + ".y");
}

void addAperture(Apertures& apertures, const pads::Aperture& shape)
{
  (void)gridValue(shape.width, 6, "aperture width");
  (void)gridValue(shape.height, 6, "aperture height");
  apertures.emplace(shape, static_cast<int>(apertures.size()) + 10);
}

void addAperture(Apertures& apertures, double diameter)
{
  addAperture(apertures, pads::roundAperture(diameter));
}

std::string header(const Apertures& apertures)
{
  std::string out = "%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\n";
  for (const auto& [shape, code] : apertures) out += pads::apertureText(code, shape);
  return out;
}

void flash(std::ostringstream& out, const Apertures& apertures, const pads::Aperture& shape, double x,
           double y, const std::string& field)
{
  out << 'D' << apertures.at(shape) << "*\n" << xy(x, y, field) << "D03*\n";
}

void flash(std::ostringstream& out, const Apertures& apertures, double diameter, double x, double y,
           const std::string& field)
{
  flash(out, apertures, pads::roundAperture(diameter), x, y, field);
}

void stroke(std::ostringstream& out, const Apertures& apertures, double width,
            const std::vector<std::pair<double, double>>& points, const std::string& field)
{
  out << 'D' << apertures.at(pads::roundAperture(width)) << "*\n";
  for (std::size_t i = 0; i < points.size(); ++i)
    out << xy(points[i].first, points[i].second, field) << (i == 0 ? "D02*\n" : "D01*\n");
}
}  // namespace

Json multilayerFiles(const Json& board)
{
  if (!board.is_object()) throw std::invalid_argument("multilayer board must be an object");
  if (!board.contains("layers") || !board.at("layers").is_number_integer())
    throw std::invalid_argument("layers must be an integer");
  const int layerCount = board.at("layers").get<int>();
  if (layerCount < 2 || layerCount > 8 || layerCount % 2 != 0)
    throw std::invalid_argument("layers must be an even number from 2 through 8");
  const double width = number(board.at("width"), "width");
  const double height = number(board.at("height"), "height");
  if (width <= 0.0 || height <= 0.0) throw std::invalid_argument("board dimensions must be positive");
  (void)gridValue(width, 6, "board.width");
  (void)gridValue(height, 6, "board.height");

  const Json empty = Json::array();
  const Json& padsJson = board.contains("pads") ? board.at("pads") : empty;
  const Json& tracesJson = board.contains("traces") ? board.at("traces") : empty;
  const Json& viasJson = board.contains("vias") ? board.at("vias") : empty;
  const Json& planesJson = board.contains("planes") ? board.at("planes") : empty;
  if (!padsJson.is_array() || !tracesJson.is_array() || !viasJson.is_array() || !planesJson.is_array())
    throw std::invalid_argument("pads, traces, vias, and planes must be arrays");

  std::vector<Pad> pads;
  for (const auto& item : padsJson) {
    if (!item.is_object()) throw std::invalid_argument("each pad must be an object");
    Pad pad{.name = fieldString(item, "name"),
            .net = fieldString(item, "net"),
            .outline = pads::outline(item),
            .x = number(item.at("x"), "pad.x"),
            .y = number(item.at("y"), "pad.y"),
            .drill = fieldNumber(item, "drill", 0.0),
            .layer = layerNumber(item, layerCount)};
    if (pad.drill < 0.0 || pad.drill >= pad.outline.narrow())
      throw std::invalid_argument("pad drill must be non-negative and smaller than pad diameter");
    (void)gridValue(pad.x, 6, pad.name + ".x");
    (void)gridValue(pad.y, 6, pad.name + ".y");
    (void)gridValue(pad.outline.width, 6, pad.name + ".width");
    (void)gridValue(pad.outline.height, 6, pad.name + ".height");
    if (pad.drill > 0.0) {
      (void)gridValue(pad.x, 4, pad.name + ".drill.x");
      (void)gridValue(pad.y, 4, pad.name + ".drill.y");
      (void)gridValue(pad.drill, 4, pad.name + ".drill");
    }
    pads.push_back(std::move(pad));
  }

  std::vector<Trace> traces;
  for (const auto& item : tracesJson) {
    if (!item.is_object() || !item.contains("points") || !item.at("points").is_array() ||
        item.at("points").size() < 2)
      throw std::invalid_argument("each trace requires at least two points");
    Trace trace{.net = fieldString(item, "net"),
                .width = number(item.at("width"), "trace.width"),
                .layer = layerNumber(item, layerCount),
                .points = {}};
    if (trace.width <= 0.0) throw std::invalid_argument("trace width must be positive");
    (void)gridValue(trace.width, 6, "trace.width");
    for (const auto& point : item.at("points")) {
      if (!point.is_array() || point.size() != 2)
        throw std::invalid_argument("trace point must be [x,y]");
      const double x = number(point[0], "trace point.x");
      const double y = number(point[1], "trace point.y");
      (void)gridValue(x, 6, "trace point.x");
      (void)gridValue(y, 6, "trace point.y");
      trace.points.emplace_back(x, y);
    }
    traces.push_back(std::move(trace));
  }

  std::vector<Via> vias;
  for (const auto& item : viasJson) {
    if (!item.is_object()) throw std::invalid_argument("each via must be an object");
    const std::string kind = item.value("kind", std::string("through"));
    if (kind != "through" && kind != "blind" && kind != "buried")
      throw std::invalid_argument("via kind must be through, blind or buried");
    if (item.contains("fromLayer") != item.contains("toLayer"))
      throw std::invalid_argument("via fromLayer and toLayer must be provided together");
    const auto parseLayer = [&](const char *key, int fallback) {
      if (!item.contains(key)) return fallback;
      if (!item.at(key).is_number_integer())
        throw std::invalid_argument(std::string(key) + " must be an integer");
      if (item.at(key).is_number_unsigned()) {
        const auto raw = item.at(key).get<std::uint64_t>();
        if (raw < 1 || std::cmp_greater(raw, layerCount))
          throw std::invalid_argument(std::string(key) + " is outside board stackup");
        return static_cast<int>(raw);
      }
      const auto raw = item.at(key).get<std::int64_t>();
      if (raw < 1 || raw > layerCount)
        throw std::invalid_argument(std::string(key) + " is outside board stackup");
      return static_cast<int>(raw);
    };
    const int fromLayer = parseLayer("fromLayer", 1), toLayer = parseLayer("toLayer", layerCount);
    if (fromLayer >= toLayer) throw std::invalid_argument("via span must be ascending and non-zero");
    if (kind == "through" && (fromLayer != 1 || toLayer != layerCount))
      throw std::invalid_argument("through via must span layers 1..N");
    if (kind == "blind" &&
        !((fromLayer == 1 && toLayer < layerCount) || (fromLayer > 1 && toLayer == layerCount)))
      throw std::invalid_argument("blind via must connect an outer layer to an inner layer");
    if (kind == "buried" && (fromLayer == 1 || toLayer == layerCount))
      throw std::invalid_argument("buried via endpoints must both be inner layers");
    Via via{.net = fieldString(item, "net"),
            .x = number(item.at("x"), "via.x"),
            .y = number(item.at("y"), "via.y"),
            .diameter = number(item.at("diameter"), "via.diameter"),
            .drill = number(item.at("drill"), "via.drill"),
            .fromLayer = fromLayer,
            .toLayer = toLayer,
            .kind = kind};
    if (via.diameter <= 0.0 || via.drill <= 0.0 || via.drill >= via.diameter)
      throw std::invalid_argument("via drill must be positive and smaller than via diameter");
    (void)gridValue(via.x, 6, "via.x");
    (void)gridValue(via.y, 6, "via.y");
    (void)gridValue(via.x, 4, "via.drill.x");
    (void)gridValue(via.y, 4, "via.drill.y");
    (void)gridValue(via.diameter, 6, "via.diameter");
    (void)gridValue(via.drill, 4, "via.drill");
    vias.push_back(std::move(via));
  }

  std::vector<Plane> planes;
  std::set<int> planeLayers;
  for (const auto& item : planesJson) {
    if (!item.is_object()) throw std::invalid_argument("each plane must be an object");
    Plane plane{.net = fieldString(item, "net"),
                .layer = layerNumber(item, layerCount),
                .clearance = fieldNumber(item, "clearance", fieldNumber(board, "clearance", 0.2))};
    if (plane.clearance < 0.0 || 2.0 * plane.clearance >= std::min(width, height))
      throw std::invalid_argument("plane clearance must leave positive board area");
    if (!planeLayers.insert(plane.layer).second)
      throw std::invalid_argument("only one plane is supported on each copper layer");
    (void)gridValue(plane.clearance, 6, "plane.clearance");
    planes.push_back(std::move(plane));
  }

  const auto unplated = pads::unplated(board);
  Json copperLayers = Json::array();
  for (int layer = 1; layer <= layerCount; ++layer) {
    const auto plane =
      std::ranges::find_if(planes, [layer](const Plane& item) { return item.layer == layer; });
    Apertures apertures;
    for (const auto& pad : pads) {
      if (pad.drill > 0.0 || pad.layer == layer) {
        addAperture(apertures, pads::aperture(pad.outline));
        if (plane != planes.end() && pad.net != plane->net)
          addAperture(apertures, pads::aperture(pad.outline, plane->clearance));
      }
    }
    if (plane != planes.end())
      for (const auto& hole : unplated) addAperture(apertures, hole.diameter + 2.0 * plane->clearance);
    for (const auto& via : vias) {
      if (layer < via.fromLayer || layer > via.toLayer) continue;
      addAperture(apertures, via.diameter);
      if (plane != planes.end() && via.net != plane->net)
        addAperture(apertures, via.diameter + 2.0 * plane->clearance);
    }
    for (const auto& trace : traces) {
      if (trace.layer == layer) {
        addAperture(apertures, trace.width);
        if (plane != planes.end() && trace.net != plane->net)
          addAperture(apertures, trace.width + 2.0 * plane->clearance);
      }
    }

    std::ostringstream gerber;
    gerber << header(apertures) << "G01*\n";
    if (plane != planes.end()) {
      const double left = plane->clearance;
      const double right = width - plane->clearance;
      const double bottom = plane->clearance;
      const double top = height - plane->clearance;
      gerber << "G36*\n"
             << xy(left, bottom, "plane corner") << "D02*\n"
             << xy(right, bottom, "plane corner") << "D01*\n"
             << xy(right, top, "plane corner") << "D01*\n"
             << xy(left, top, "plane corner") << "D01*\n"
             << xy(left, bottom, "plane corner") << "D01*\nG37*\n%LPC*%\n";
      for (const auto& pad : pads) {
        if ((pad.drill > 0.0 || pad.layer == layer) && pad.net != plane->net)
          flash(gerber, apertures, pads::aperture(pad.outline, plane->clearance), pad.x, pad.y,
                pad.name + " plane clearance");
      }
      for (const auto& hole : unplated)
        flash(gerber, apertures, hole.diameter + 2.0 * plane->clearance, hole.center[0], hole.center[1],
              hole.name + " plane clearance");
      for (const auto& via : vias) {
        if (layer >= via.fromLayer && layer <= via.toLayer && via.net != plane->net)
          flash(gerber, apertures, via.diameter + 2.0 * plane->clearance, via.x, via.y,
                "via plane clearance");
      }
      for (const auto& trace : traces) {
        if (trace.layer == layer && trace.net != plane->net)
          stroke(gerber, apertures, trace.width + 2.0 * plane->clearance, trace.points,
                 "trace plane clearance");
      }
      gerber << "%LPD*%\n";
    }
    for (const auto& pad : pads) {
      if (pad.drill > 0.0 || pad.layer == layer)
        flash(gerber, apertures, pads::aperture(pad.outline), pad.x, pad.y, pad.name);
    }
    for (const auto& via : vias)
      if (layer >= via.fromLayer && layer <= via.toLayer)
        flash(gerber, apertures, via.diameter, via.x, via.y, "via");
    for (const auto& trace : traces) {
      if (trace.layer == layer) stroke(gerber, apertures, trace.width, trace.points, "trace");
    }
    gerber << "M02*\n";
    copperLayers.push_back(gerber.str());
  }

  std::ostringstream outline;
  outline << "%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\n%ADD10C,0.100000*%\nG01*\nD10*\n"
          << xy(0.0, 0.0, "outline") << "D02*\n"
          << xy(width, 0.0, "outline") << "D01*\n"
          << xy(width, height, "outline") << "D01*\n"
          << xy(0.0, height, "outline") << "D01*\n"
          << xy(0.0, 0.0, "outline") << "D01*\nM02*\n";

  const auto makeDrill = [](const std::vector<std::array<double, 4>>& hits) {
    std::map<double, int> drillTools;
    for (const auto& hit : hits) drillTools.emplace(hit[2], 0);
    int tool = 1;
    for (auto& [diameter, id] : drillTools) {
      (void)diameter;
      id = tool++;
    }
    std::ostringstream out;
    out << "M48\nMETRIC,TZ\n";
    for (const auto& [diameter, id] : drillTools)
      out << 'T' << std::setw(2) << std::setfill('0') << id << "C"
          << fixedGrid(diameter, 4, "drill diameter") << "\n";
    out << "%\nG90\nG05\n";
    for (const auto& hit : hits)
      out << 'T' << std::setw(2) << std::setfill('0') << drillTools.at(hit[2]) << "\n"
          << drillXY(hit[0], hit[1], "drill hit") << "\n";
    out << "M30\n";
    return out.str();
  };
  std::vector<std::array<double, 4>> throughHits;
  for (const auto& pad : pads)
    if (pad.drill > 0.0) throughHits.push_back({pad.x, pad.y, pad.drill, 0.0});
  std::map<std::pair<int, int>, std::vector<std::array<double, 4>>> spanHits;
  for (const auto& via : vias) {
    auto& target = via.kind == "through" ? throughHits : spanHits[{via.fromLayer, via.toLayer}];
    target.push_back({via.x, via.y, via.drill, 0.0});
  }
  Json drillLayers = Json::array();
  for (const auto& [span, hits] : spanHits)
    drillLayers.push_back(
      {{"fromLayer", span.first}, {"toLayer", span.second}, {"data", makeDrill(hits)}});
  Json files{{"copperLayers", copperLayers},
             {"outline", outline.str()},
             {"drill", makeDrill(throughHits)},
             {"drillLayers", drillLayers}};
  if (!unplated.empty()) {
    std::vector<std::array<double, 4>> hits;
    hits.reserve(unplated.size());
    for (const auto& hole : unplated)
      hits.push_back({hole.center[0], hole.center[1], hole.diameter, 0.0});
    files["drillUnplated"] = makeDrill(hits);
  }
  return files;
}

}  // namespace scadagent
