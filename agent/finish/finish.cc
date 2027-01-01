#include "agent.h"
#include "pads/pads.h"
#include "copper/artwork.h"
#include "copper/solid.h"
#include "finish.h"

#include "../precision/detail.h"
#include "../stackup/stackup.h"
#include "../streams.h"
#include "../planes/planes.h"
#include "../eda/project.h"
#include "../footprints/footprints.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Precision.hxx>
#include <STEPControl_Reader.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>
#endif

namespace scadagent::eda {
namespace {
double positive(const Json& object, const char *key, double fallback, bool allowZero = false)
{
  const double value = object.value(key, fallback);
  if (!std::isfinite(value) || (allowZero ? value < 0 : value <= 0) || value > 100)
    throw std::invalid_argument(std::string("invalid finish dimension: ") + key);
  return value;
}

#ifdef SCADAGENT_OCCT_AVAILABLE
// Solder mask opening: a disc, or the outline in `shapes` widened by the mask clearance.
struct Opening {
  double x, y, diameter;
  std::vector<pads::Shape> shapes{};
};

void add(TopoDS_Compound& compound, const TopoDS_Shape& shape)
{
  BRep_Builder().Add(compound, shape);
}

double volume(const TopoDS_Shape& shape)
{
  GProp_GProps properties;
  BRepGProp::VolumeProperties(shape, properties);
  return std::abs(properties.Mass());
}

bool withinTolerance(double a, double b, double tolerance)
{
  return std::abs(a - b) <= tolerance;
}

TopoDS_Shape readStep(const std::string& text)
{
  if (text.empty() || text.size() > 32uz * 1024 * 1024)
    throw std::invalid_argument("stackup STEP text is empty or exceeds 32 MiB");
  std::istringstream input(text);
  const std::scoped_lock guard(streamMutex);
  std::ostringstream const sink;
  auto *oldOut = std::cout.rdbuf(sink.rdbuf());
  auto *oldErr = std::cerr.rdbuf(sink.rdbuf());
  struct Restore {
    std::streambuf *out, *err;
    ~Restore()
    {
      std::cout.rdbuf(out);
      std::cerr.rdbuf(err);
    }
  };
  const Restore restore{.out = oldOut, .err = oldErr};
  STEPControl_Reader reader;
  if (reader.ReadStream("stackup.step", input) != IFSelect_RetDone || reader.TransferRoots() <= 0)
    throw std::runtime_error("could not re-import stackup STEP for finishes");
  const TopoDS_Shape shape = reader.OneShape();
  if (shape.IsNull()) throw std::runtime_error("stackup STEP imported no geometry");
  return shape;
}

TopoDS_Shape cylinder(double x, double y, double low, double high, double diameter)
{
  if (high <= low || diameter <= 0) throw std::invalid_argument("invalid finish opening");
  return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, low), gp_Dir(0, 0, 1)), diameter / 2, high - low)
    .Shape();
}

TopoDS_Shape stroke(const Json& points, double width, double low, double high)
{
  if (!points.is_array() || points.size() < 2 || points.size() > 10000)
    throw std::invalid_argument("silk stroke points must contain 2..10000 points");
  const double radius = width / 2;
  const auto circle = [&](double x, double y) {
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, low), gp_Dir(0, 0, 1)), radius, high - low)
      .Shape();
  };
  TopoDS_Shape shape;
  for (std::size_t i = 0; i < points.size(); ++i) {
    const auto& p = points.at(i);
    if (!p.is_array() || p.size() != 2 || !p.at(0).is_number() || !p.at(1).is_number())
      throw std::invalid_argument("silk points must be [x,y] numeric pairs");
    const double x = p.at(0).get<double>(), y = p.at(1).get<double>();
    if (!std::isfinite(x) || !std::isfinite(y) || std::abs(x) > 1'000'000 || std::abs(y) > 1'000'000)
      throw std::invalid_argument("silk point is outside finite coordinate bounds");
    if (i == 0) {
      shape = circle(x, y);
    } else {
      const auto& prev = points.at(i - 1);
      const double px = prev.at(0).get<double>(), py = prev.at(1).get<double>();
      const double dx = x - px, dy = y - py, length = std::hypot(dx, dy);
      if (length <= Precision::Confusion())
        throw std::invalid_argument("silk stroke has a zero segment");
      const double nx = -dy / length * radius, ny = dx / length * radius;
      const gp_Pnt a(px + nx, py + ny, low), b(x + nx, y + ny, low);
      const gp_Pnt c(x - nx, y - ny, low), d(px - nx, py - ny, low);
      BRepBuilderAPI_MakeWire wire;
      wire.Add(BRepBuilderAPI_MakeEdge(a, b).Edge());
      wire.Add(BRepBuilderAPI_MakeEdge(b, c).Edge());
      wire.Add(BRepBuilderAPI_MakeEdge(c, d).Edge());
      wire.Add(BRepBuilderAPI_MakeEdge(d, a).Edge());
      const BRepBuilderAPI_MakeFace face(wire.Wire());
      if (!face.IsDone()) throw std::runtime_error("OCCT silk rectangle face failed");
      BRepPrimAPI_MakePrism prism(face.Face(), gp_Vec(0, 0, high - low));
      if (!prism.IsDone()) throw std::runtime_error("OCCT silk segment extrusion failed");
      BRepAlgoAPI_Fuse segmentFuse(shape, prism.Shape());
      segmentFuse.SetRunParallel(false);
      segmentFuse.Build();
      if (!segmentFuse.IsDone()) throw std::runtime_error("OCCT silk segment fuse failed");
      shape = segmentFuse.Shape();
      BRepAlgoAPI_Fuse capFuse(shape, circle(x, y));
      capFuse.SetRunParallel(false);
      capFuse.Build();
      if (!capFuse.IsDone()) throw std::runtime_error("OCCT silk cap fuse failed");
      shape = capFuse.Shape();
    }
  }
  return shape;
}
#endif
}  // namespace

Json finish(const Json& args)
{
  return copper_detail::buildFinish(args, nullptr);
}

Json copper_detail::buildFinish(const Json& args, const Json *assembly)
{
  if (!args.is_object()) throw std::invalid_argument("finish args must be an object");
  const std::string action = args.value("action", "inspect");
  if (action != "inspect" && action != "step")
    throw std::invalid_argument("finish action must be inspect or step");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "action" && key != "project" && key != "layers" && key != "housingStep" &&
        key != "housingTransform" && key != "pours" && key != "zones" && key != "mask" && key != "silk")
      throw std::invalid_argument("unsupported finish argument: " + key);
  }
  if ((!assembly && !args.contains("project")) || !args.contains("layers"))
    throw std::invalid_argument("finish requires project and layers");
  const Json mask = args.value("mask", Json::object());
  const Json silk = args.value("silk", Json::object());
  if (!mask.is_object() || !silk.is_object())
    throw std::invalid_argument("mask and silk must be objects");
  for (const auto& [key, value] : mask.items()) {
    (void)value;
    if (key != "clearanceMm") throw std::invalid_argument("unsupported mask field: " + key);
  }
  for (const auto& [key, value] : silk.items()) {
    (void)value;
    if (key != "thicknessMm" && key != "strokes")
      throw std::invalid_argument("unsupported silk field: " + key);
  }
  const double maskClearance = positive(mask, "clearanceMm", 0.05, true);
#ifndef SCADAGENT_OCCT_AVAILABLE
  (void)maskClearance;
#endif
  const Json strokes = silk.value("strokes", Json::array());
  if (!strokes.is_array() || strokes.size() > 10000)
    throw std::invalid_argument("silk.strokes exceeds limit");

  Json zonesResult = Json{{"fills", Json::array()}};
  if (args.contains("zones")) {
    if (!args.at("zones").is_array()) throw std::invalid_argument("zones must be an array");
    Json request{{"zones", args.at("zones")}};
    if (assembly) request["board"] = scadagent::pcb(*assembly).at("expanded");
    else request["project"] = args.at("project");
    zonesResult = planes(request);
    if (!zonesResult.value("valid", false)) throw std::invalid_argument("plane fill generation failed");
  }
  Json stackArgs{{"action", "step"}, {"layers", args.at("layers")}};
  if (!assembly) stackArgs["project"] = args.at("project");
  for (const auto *key : {"housingStep", "housingTransform", "pours"})
    if (args.contains(key)) stackArgs[key] = args.at(key);
  Json generatedPours = stackArgs.value("pours", Json::array());
  if (!generatedPours.is_array()) throw std::invalid_argument("pours must be an array");
  for (const auto& fill : zonesResult.value("fills", Json::array())) {
    const int layer = fill.at("layer").get<int>();
    const std::string id = fill.value("id", "zone");
    const std::string net = fill.at("net").get<std::string>();
    std::size_t regionIndex = 0;
    for (const auto& region : fill.at("regions"))
      generatedPours.push_back({{"id", id + "_region_" + std::to_string(regionIndex++)},
                                {"layer", layer},
                                {"net", net},
                                {"points", region}});
  }
  if (!generatedPours.empty()) stackArgs["pours"] = generatedPours;
  const Json base = buildStackup(stackArgs, assembly);
  if (!base.value("backendAvailable", false)) {
    Json unavailable = base;
    unavailable["valid"] = false;
    unavailable["finishBackendAvailable"] = false;
    unavailable["maskOpeningCount"] = 0;
    unavailable["silkStrokeCount"] = 0;
    unavailable["thermalReliefCount"] = 0;
    return unavailable;
  }
  if (!base.value("valid", false) || !base.contains("step")) {
    Json invalid = base;
    invalid["finishBackendAvailable"] = true;
    invalid["maskOpeningCount"] = 0;
    invalid["silkStrokeCount"] = 0;
    invalid["thermalReliefCount"] = 0;
    return invalid;
  }
#ifndef SCADAGENT_OCCT_AVAILABLE
  return base;
#else
  const Json board =
    assembly ? *assembly
             : inspect(project({{"action", "inspect"}, {"project", args.at("project")}}).at("design"))
                 .at("assembly");
  const double boardWidth = board.at("width").get<double>();
  const double boardHeight = board.at("height").get<double>();
  const TopoDS_Shape source = readStep(base.at("step").get<std::string>());
  const double tolerance = Precision::Confusion() * 16;
  const Json& layerInfo = base.at("layers");
  struct LayerRange {
    std::string name, kind;
    double low, high;
  };
  std::vector<LayerRange> ranges;
  for (const auto& layer : layerInfo)
    ranges.push_back({.name = layer.at("name").get<std::string>(),
                      .kind = layer.at("kind").get<std::string>(),
                      .low = layer.at("bottomMm").get<double>(),
                      .high = layer.at("topMm").get<double>()});
  const auto outerCopper = [&](bool top) {
    double selected =
      top ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
    for (const auto& layer : layerInfo)
      if (layer.at("kind") == "copper") {
        const double center = (layer.at("bottomMm").get<double>() + layer.at("topMm").get<double>()) / 2;
        selected = top ? std::max(selected, center) : std::min(selected, center);
      }
    return selected;
  };
  const double topCopper = outerCopper(true), bottomCopper = outerCopper(false);
  TopoDS_Compound resultShape;
  BRep_Builder().MakeCompound(resultShape);
  Json finalLayers = layerInfo;
  Json openings = Json::array();
  Json finalStrokes = Json::array();
  std::vector<TopoDS_Shape> silkShapes;
  std::vector<Opening> topOpenings, bottomOpenings;
  std::map<std::string, std::size_t> matchedFinishLayers;
  std::map<std::string, std::size_t> layerResultIndex;
  for (std::size_t i = 0; i < finalLayers.size(); ++i)
    layerResultIndex[finalLayers.at(i).at("name").get<std::string>()] = i;
  const auto placed = place(board).at("board");
  const auto unplated = pads::unplated(placed);
  bool outlined = false;
  for (TopExp_Explorer it(source, TopAbs_SOLID); it.More(); it.Next()) {
    const TopoDS_Shape& solid = it.Current();
    Bnd_Box bounds;
    BRepBndLib::Add(solid, bounds);
    if (bounds.IsVoid() || bounds.IsWhole()) continue;
    double x1, y1, z1, x2, y2, z2;
    bounds.Get(x1, y1, z1, x2, y2, z2);
    auto match = ranges.end();
    for (auto candidate = ranges.begin(); candidate != ranges.end(); ++candidate) {
      if (!withinTolerance(z1, candidate->low, tolerance * 4) ||
          !withinTolerance(z2, candidate->high, tolerance * 4))
        continue;
      if (!withinTolerance(x1, 0, tolerance * 8) || !withinTolerance(y1, 0, tolerance * 8) ||
          !withinTolerance(x2, boardWidth, tolerance * 8) ||
          !withinTolerance(y2, boardHeight, tolerance * 8))
        continue;
      match = candidate;
      break;
    }
    if (match == ranges.end()) {
      add(resultShape, solid);
      continue;
    }
    auto& row = finalLayers.at(layerResultIndex.at(match->name));
    if (match->kind == "silkscreen") {
      ++matchedFinishLayers[match->name];
      row["solidVolumeMm3"] = 0.0;
      continue;
    }
    if (match->kind != "soldermask") {
      add(resultShape, solid);
      continue;
    }
    ++matchedFinishLayers[match->name];
    const bool isTop = match->low > topCopper;
    TopoDS_Shape finishedMask = solid;
    const auto cutOpening = [&](double x, double y, double diameter, const std::string& label) {
      const double openingDiameter = diameter + 2 * maskClearance;
      const auto opening =
        cylinder(x, y, match->low - tolerance, match->high + tolerance, openingDiameter);
      BRepAlgoAPI_Cut cut(finishedMask, opening);
      cut.SetRunParallel(false);
      cut.Build();
      if (!cut.IsDone()) throw std::runtime_error("OCCT solder mask opening cut failed");
      finishedMask = cut.Shape();
      (isTop ? topOpenings : bottomOpenings).push_back({.x = x, .y = y, .diameter = openingDiameter});
      openings.push_back({{"layer", match->name},
                          {"source", label},
                          {"x", x},
                          {"y", y},
                          {"diameterMm", openingDiameter}});
    };
    // Any other outline, widened by the clearance. diameterMm is the enclosing circle of the opening.
    const auto cutOutline = [&](double x, double y, double diameter,
                                const std::vector<pads::Shape>& shapes, const std::string& label) {
      for (const auto& shape : shapes) {
        BRepAlgoAPI_Cut cut(finishedMask,
                            copper_detail::prism(shape, maskClearance, match->low - tolerance,
                                                 match->high - match->low + 2 * tolerance));
        cut.SetRunParallel(false);
        cut.Build();
        if (!cut.IsDone()) throw std::runtime_error("OCCT solder mask opening cut failed");
        finishedMask = cut.Shape();
      }
      outlined = true;
      (isTop ? topOpenings : bottomOpenings)
        .push_back({.x = x, .y = y, .diameter = 0, .shapes = shapes});
      openings.push_back({{"layer", match->name},
                          {"source", label},
                          {"x", x},
                          {"y", y},
                          {"diameterMm", diameter + 2 * maskClearance},
                          {"marginMm", maskClearance}});
    };
    for (const auto& pad : placed.at("pads")) {
      const bool through = pad.contains("drill") && pad.at("drill").is_number();
      const int padLayer = pad.value("layer", 1);
      if (!through && padLayer != (isTop ? 1 : board.value("layers", 2))) continue;
      const auto outline = pads::outline(pad);
      if (outline.round())
        cutOpening(pad.at("x").get<double>(), pad.at("y").get<double>(),
                   pad.at("diameter").get<double>(), pad.value("name", "pad"));
      else
        cutOutline(outline.center[0], outline.center[1], outline.enclosing(), pads::shapes(outline),
                   pad.value("name", "pad"));
    }
    for (const auto& via : board.value("vias", Json::array())) {
      const int from = via.value("fromLayer", 1), to = via.value("toLayer", board.value("layers", 2));
      if ((isTop && from != 1) || (!isTop && to != board.value("layers", 2))) continue;
      cutOpening(via.at("x").get<double>(), via.at("y").get<double>(), via.at("diameter").get<double>(),
                 via.value("id", "via"));
    }
    for (const auto& hole : unplated) {
      if (hole.slot())
        cutOutline(hole.center[0], hole.center[1], hole.length, {pads::bore(hole)}, hole.name);
      else cutOpening(hole.center[0], hole.center[1], hole.diameter, hole.name);
    }
    add(resultShape, finishedMask);
    row["solidVolumeMm3"] = volume(finishedMask);
  }
  for (const auto& spec : args.at("layers")) {
    const std::string kind = spec.at("kind").get<std::string>();
    const std::string layerName = spec.at("name").get<std::string>();
    const auto found = layerResultIndex.find(layerName);
    if (found == layerResultIndex.end())
      throw std::runtime_error("finish layer missing from stackup report");
    if (kind == "soldermask" || kind == "silkscreen") {
      if (matchedFinishLayers[layerName] != 1)
        throw std::runtime_error("could not uniquely match finish layer solid from stackup STEP: " +
                                 layerName);
    }
    if (kind != "silkscreen") continue;
    const auto& row = finalLayers.at(found->second);
    const bool isTop = row.at("bottomMm").get<double>() > topCopper;
    if (!isTop && row.at("topMm").get<double>() >= bottomCopper)
      throw std::invalid_argument("silkscreen layer must be outside the copper stack");
    const double thickness = positive(silk, "thicknessMm", row.at("thicknessMm").get<double>());
    double totalVolume = 0;
    for (const auto& line : strokes) {
      if (line.value("layer", std::string(isTop ? "top" : "bottom")) != (isTop ? "top" : "bottom"))
        continue;
      const double width = positive(line, "widthMm", 0);
      auto shape = stroke(line.at("points"), width, row.at("bottomMm").get<double>(),
                          row.at("bottomMm").get<double>() + thickness);
      const double low = row.at("bottomMm").get<double>() - tolerance;
      const double high = row.at("bottomMm").get<double>() + thickness + tolerance;
      const auto clip = [&](const TopoDS_Shape& opening) {
        BRepAlgoAPI_Cut cut(shape, opening);
        cut.SetRunParallel(false);
        cut.Build();
        if (!cut.IsDone()) throw std::runtime_error("OCCT silk-to-mask opening cut failed");
        shape = cut.Shape();
      };
      for (const auto& opening : isTop ? topOpenings : bottomOpenings) {
        if (opening.shapes.empty()) clip(cylinder(opening.x, opening.y, low, high, opening.diameter));
        for (const auto& part : opening.shapes)
          clip(copper_detail::prism(part, maskClearance, low, high - low));
      }
      silkShapes.push_back(shape);
      add(resultShape, shape);
      totalVolume += volume(shape);
      finalStrokes.push_back(
        {{"layer", layerName}, {"widthMm", width}, {"pointCount", line.at("points").size()}});
    }
    finalLayers[found->second]["solidVolumeMm3"] = totalVolume;
  }
  const bool shapeValid = BRepCheck_Analyzer(resultShape, true).IsValid();
  Json result = base;
  result["layers"] = finalLayers;
  result["maskOpeningCount"] = openings.size();
  result["maskOpenings"] = openings;
  result["silkStrokeCount"] = finalStrokes.size();
  result["silkStrokes"] = finalStrokes;
  std::size_t thermalCount = 0;
  for (const auto& fill : zonesResult.value("fills", Json::array()))
    thermalCount += fill.value("thermalCount", std::size_t{0});
  result["thermalReliefCount"] = thermalCount;
  result["finishBackendAvailable"] = true;
  result["shapeValid"] = shapeValid;
  result["valid"] = base.value("valid", false) && shapeValid;
  result["modelLimits"].push_back(
    "Soldermask openings are cylindrical nominal clearances; silk strokes are explicit round-ended "
    "extrusions. Plane fills use zones output polygons and thermal counts.");
  if (outlined)
    result["modelLimits"].push_back(
      "Openings of other pads and of slots follow their outline widened by the mask clearance.");
  if (result.value("valid", false) && action == "step") {
    const Json roundtrip = precision_detail::exportStep(resultShape);
    result["stepRoundtrip"] = roundtrip;
    result["stepRoundtrip"].erase("text");
    if (roundtrip.value("imported", false)) result["step"] = roundtrip.at("text");
    else result["valid"] = false;
  } else result.erase("step");
  return result;
#endif
}
}  // namespace scadagent::eda
