#include "agent.h"
#include "footprints/body.h"
#include "pads/pads.h"
#include "copper/artwork.h"
#include "copper/solid.h"
#include <cstddef>
#include <set>
#include "stackup.h"

#include "../eda/project.h"
#include "../footprints/footprints.h"
#include "../mechanical/custom.h"
#include "../precision/detail.h"

#include <algorithm>
#include <cmath>
#include "../streams.h"
#include <iostream>
#include <limits>
#include <map>
#include <mutex>
#include <optional>
#include <numbers>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRep_Builder.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Precision.hxx>
#include <STEPControl_Reader.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>
#endif

namespace scadagent::eda {
namespace {
struct LayerSpec {
  std::string name;
  std::string kind;
  std::string material;
  double thickness;
};

double numeric(const Json& value, const std::string& name)
{
  if (!value.is_number()) throw std::invalid_argument(name + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || result <= 0 || result > 100)
    throw std::invalid_argument(name + " must be positive and at most 100 mm");
  return result;
}

double coordinate(const Json& value, const std::string& name, double fallback = 0)
{
  if (value.is_null()) return fallback;
  if (!value.is_number()) throw std::invalid_argument(name + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || std::abs(result) > 1'000'000)
    throw std::invalid_argument(name + " must be finite and within +/-1000000");
  return result;
}

std::string requiredText(const Json& object, const char *key)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_string() ||
      object.at(key).get_ref<const std::string&>().empty())
    throw std::invalid_argument(std::string("expected non-empty string ") + key);
  return object.at(key).get<std::string>();
}

Json resolveDesign(const Json& projectFile)
{
  if (!projectFile.is_object())
    throw std::invalid_argument("project must be an EDA project file object");
  return project(Json{{"action", "inspect"}, {"project", projectFile}}).at("design");
}

#ifdef SCADAGENT_OCCT_AVAILABLE
std::string_view packageFor(const std::string& footprint)
{
  if (footprint == "TO_92") return "TO92_2N3904";
  if (footprint == "SOT23") return "SOT23_PMBT3904";
  if (footprint == "DIP_8") return "DIP8_LM358P";
  if (footprint == "CHIP_0805") return "CHIP0805_RC0805FR_07100KL";
  return {};
}

struct ZLayer {
  LayerSpec spec;
  double bottom;
  int copperIndex = 0;
};
struct Drill {
  double x, y, low, high, diameter, padDiameter;  // padDiameter limits the plating
  int fromLayer, toLayer;
  std::string net;
  bool plated = true;
  std::optional<pads::Shape> slot{};  // set for a slot, diameter is then its width
};
struct Body {
  std::string name;
  TopoDS_Shape shape;
  bool generated = false;  // from the height or mesh of a custom footprint
};

void add(TopoDS_Compound& compound, const TopoDS_Shape& shape)
{
  BRep_Builder().Add(compound, shape);
}

TopoDS_Shape annulus(double x, double y, double low, double high, double outside, double bore)
{
  if (high <= low || outside <= bore || bore <= 0)
    throw std::invalid_argument("invalid plated annulus dimensions");
  const auto outer =
    BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, low), gp_Dir(0, 0, 1)), outside / 2, high - low)
      .Shape();
  const double eps = Precision::Confusion() * 8;
  const auto inner = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, low - eps), gp_Dir(0, 0, 1)), bore / 2,
                                              high - low + 2 * eps)
                       .Shape();
  BRepAlgoAPI_Cut cut(outer, inner);
  cut.SetRunParallel(false);
  cut.Build();
  if (!cut.IsDone()) throw std::runtime_error("OCCT plated barrel cut failed");
  return cut.Shape();
}

double commonVolume(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
  double volume = 0;
  for (TopExp_Explorer first(a, TopAbs_SOLID); first.More(); first.Next()) {
    Bnd_Box firstBounds;
    BRepBndLib::Add(first.Current(), firstBounds);
    for (TopExp_Explorer second(b, TopAbs_SOLID); second.More(); second.Next()) {
      Bnd_Box secondBounds;
      BRepBndLib::Add(second.Current(), secondBounds);
      if (firstBounds.IsOut(secondBounds)) continue;
      BRepAlgoAPI_Common common(first.Current(), second.Current());
      common.SetRunParallel(false);
      common.Build();
      if (!common.IsDone()) throw std::runtime_error("OCCT stackup common-volume failed");
      GProp_GProps props;
      BRepGProp::VolumeProperties(common.Shape(), props);
      volume += std::abs(props.Mass());
    }
  }
  return volume;
}

TopoDS_Shape importHousing(const std::string& text, Json& bounds)
{
  if (text.empty() || text.size() > 16uz * 1024 * 1024)
    throw std::invalid_argument("housingStep must contain 1 byte to 16 MiB STEP text");
  std::istringstream input(text);
  const std::scoped_lock guard(streamMutex);
  std::ostringstream const sink;
  auto *oldOut = std::cout.rdbuf(sink.rdbuf());
  auto *oldErr = std::cerr.rdbuf(sink.rdbuf());
  const struct Restore {
    std::streambuf *out, *err;
    ~Restore()
    {
      std::cout.rdbuf(out);
      std::cerr.rdbuf(err);
    }
  } restore{.out = oldOut, .err = oldErr};
  STEPControl_Reader reader;
  if (reader.ReadStream("housing.step", input) != IFSelect_RetDone || reader.TransferRoots() <= 0)
    throw std::invalid_argument("housingStep is not a readable STEP model");
  const TopoDS_Shape shape = reader.OneShape();
  int solids = 0;
  for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) ++solids;
  if (shape.IsNull() || solids == 0 || !BRepCheck_Analyzer(shape, true).IsValid())
    throw std::invalid_argument("housingStep has no valid solid geometry");
  Bnd_Box box;
  BRepBndLib::Add(shape, box);
  if (box.IsVoid() || box.IsWhole()) throw std::invalid_argument("housingStep bounds are not finite");
  double x1, y1, z1, x2, y2, z2;
  box.Get(x1, y1, z1, x2, y2, z2);
  const auto finite = [](double v) { return std::isfinite(v) && std::abs(v) < 1'000'000; };
  if (!finite(x1) || !finite(y1) || !finite(z1) || !finite(x2) || !finite(y2) || !finite(z2) ||
      x2 <= x1 || y2 <= y1 || z2 <= z1)
    throw std::invalid_argument("housingStep must have positive finite bounds");
  bounds = {{"min", {x1, y1, z1}},
            {"max", {x2, y2, z2}},
            {"size", {x2 - x1, y2 - y1, z2 - z1}},
            {"solidCount", solids}};
  return shape;
}

TopoDS_Shape placedHousing(const TopoDS_Shape& shape, const Json& request)
{
  const Json transform = request.value("housingTransform", Json::object());
  if (!transform.is_object()) throw std::invalid_argument("housingTransform must be an object");
  for (const auto& [key, value] : transform.items()) {
    (void)value;
    if (key != "x" && key != "y" && key != "z" && key != "rotationX" && key != "rotationY" &&
        key != "rotationZ")
      throw std::invalid_argument("unsupported housingTransform field: " + key);
  }
  const double x = coordinate(transform.value("x", Json(nullptr)), "housingTransform.x");
  const double y = coordinate(transform.value("y", Json(nullptr)), "housingTransform.y");
  const double z = coordinate(transform.value("z", Json(nullptr)), "housingTransform.z");
  const double rx =
    coordinate(transform.value("rotationX", Json(nullptr)), "housingTransform.rotationX");
  const double ry =
    coordinate(transform.value("rotationY", Json(nullptr)), "housingTransform.rotationY");
  const double rz =
    coordinate(transform.value("rotationZ", Json(nullptr)), "housingTransform.rotationZ");
  gp_Trsf rotation;
  gp_Trsf step;
  if (rx != 0) {
    step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)), rx * std::numbers::pi / 180);
    rotation.Multiply(step);
  }
  if (ry != 0) {
    step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0)), ry * std::numbers::pi / 180);
    rotation.Multiply(step);
  }
  if (rz != 0) {
    step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), rz * std::numbers::pi / 180);
    rotation.Multiply(step);
  }
  rotation.SetTranslationPart(gp_Vec(x, y, z));
  return BRepBuilderAPI_Transform(shape, rotation, true).Shape();
}

int span(const Json& via, int copperLayers)
{
  const int from = via.value("fromLayer", 1), to = via.value("toLayer", copperLayers);
  const std::string kind = via.value("kind", "through");
  if ((via.contains("fromLayer") != via.contains("toLayer")) || from < 1 || to > copperLayers ||
      from > to)
    throw std::invalid_argument("via layer span must be an inclusive 1-based range");
  if (kind == "through") {
    if (from != 1 || to != copperLayers) throw std::invalid_argument("through via must span 1..N");
  } else if (kind == "blind") {
    if (!((from == 1 && to > 1 && to < copperLayers) ||
          (from > 1 && from < copperLayers && to == copperLayers)))
      throw std::invalid_argument("blind via must span outer-to-inner copper layers");
  } else if (kind == "buried") {
    if (from <= 1 || to >= copperLayers || from == to)
      throw std::invalid_argument("buried via must span two different inner layers");
  } else throw std::invalid_argument("via kind must be through, blind or buried");
  return from;
}
#endif
}  // namespace

Json stackup(const Json& args)
{
  return copper_detail::buildStackup(args, nullptr);
}

Json copper_detail::buildStackup(const Json& args, const Json *assembly)
{
  if (!args.is_object()) throw std::invalid_argument("stackup args must be an object");
  const std::string action = args.value("action", "inspect");
  if (action != "inspect" && action != "step")
    throw std::invalid_argument("stackup action must be inspect or step");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "action" && key != "project" && key != "layers" && key != "housingStep" &&
        key != "pours" && key != "housingTransform")
      throw std::invalid_argument("unsupported stackup argument: " + key);
  }
  if ((!assembly && !args.contains("project")) || !args.contains("layers"))
    throw std::invalid_argument("stackup requires project and layers");
  if (args.contains("housingTransform") && !args.contains("housingStep"))
    throw std::invalid_argument("housingTransform requires a housing STEP model");
  Json board;
  if (assembly) board = *assembly;
  else {
    const Json design = resolveDesign(args.at("project"));
    if (!design.contains("board") || !design.at("board").is_object())
      throw std::invalid_argument("stackup project requires a board");
    board = inspect(design).at("assembly");
  }
  const int copperLayerCount = board.value("layers", 2);
  if (copperLayerCount < 2 || copperLayerCount > 32)
    throw std::invalid_argument("board.layers must be an integer from 2 to 32");
  const Json& inputLayers = args.at("layers");
  if (!inputLayers.is_array() || inputLayers.empty() || inputLayers.size() > 64)
    throw std::invalid_argument("layers must be an array with 1..64 entries");
  std::vector<LayerSpec> layers;
  std::set<std::string> layerNames;
  int copperCount = 0;
  double boardThickness = 0;
  for (const auto& item : inputLayers) {
    for (const auto& [key, value] : item.items()) {
      (void)value;
      if (key != "name" && key != "kind" && key != "material" && key != "thicknessMm")
        throw std::invalid_argument("unsupported stackup layer field: " + key);
    }
    const std::string name = requiredText(item, "name"), kind = requiredText(item, "kind");
    if (!layerNames.insert(name).second)
      throw std::invalid_argument("stackup layer names must be unique");
    if (kind != "copper" && kind != "dielectric" && kind != "soldermask" && kind != "silkscreen" &&
        kind != "adhesive")
      throw std::invalid_argument("unsupported stackup layer kind: " + kind);
    const double thickness = numeric(item.at("thicknessMm"), "layer thicknessMm");
    const std::string material = item.contains("material") ? requiredText(item, "material") : kind;
    layers.push_back({.name = name, .kind = kind, .material = material, .thickness = thickness});
    boardThickness += thickness;
    if (kind == "copper") ++copperCount;
  }
  if (copperCount != copperLayerCount)
    throw std::invalid_argument("stackup copper layer count must equal board.layers");
  if (boardThickness > 1000) throw std::invalid_argument("total stackup thickness exceeds 1000 mm");
  const double boardWidth = coordinate(board.at("width"), "board.width");
  const double boardHeight = coordinate(board.at("height"), "board.height");
  if (boardWidth <= 0 || boardHeight <= 0) throw std::invalid_argument("board bounds must be positive");
  Json requestedLayers = Json::array();
  double requestedBottom = 0;
  int requestedCopper = copperCount;
  for (const auto& layer : layers) {
    const int index = layer.kind == "copper" ? requestedCopper-- : 0;
    requestedLayers.push_back({{"name", layer.name},
                               {"kind", layer.kind},
                               {"material", layer.material},
                               {"thicknessMm", layer.thickness},
                               {"bottomMm", requestedBottom},
                               {"topMm", requestedBottom + layer.thickness},
                               {"copperIndex", index}});
    requestedBottom += layer.thickness;
  }
  const Json metadata{{"available", true},
                      {"backendAvailable", false},
                      {"action", action},
                      {"layerCount", layers.size()},
                      {"copperLayerCount", copperCount},
                      {"boardThicknessMm", boardThickness},
                      {"layers", requestedLayers}};
#ifndef SCADAGENT_OCCT_AVAILABLE
  Json unavailable = metadata;
  unavailable["available"] = false;
  unavailable["valid"] = false;
  unavailable["checksPerformed"] = false;
  unavailable["reason"] =
    "OpenCASCADE ModelingAlgorithms and DataExchange were not found at configure time";
  return unavailable;
#else
  std::vector<ZLayer> zLayers;
  double cursor = 0;
  int bottomCopperIndex = copperLayerCount;
  for (const auto& spec : layers) {
    const int index = spec.kind == "copper" ? bottomCopperIndex-- : 0;
    zLayers.push_back({.spec = spec, .bottom = cursor, .copperIndex = index});
    cursor += spec.thickness;
  }
  std::map<int, ZLayer> copperByIndex;
  for (const auto& layer : zLayers)
    if (layer.copperIndex > 0) copperByIndex[layer.copperIndex] = layer;
  const auto centerOf = [&](int index) {
    const auto& layer = copperByIndex.at(index);
    return layer.bottom + layer.spec.thickness / 2;
  };
  const auto placed = scadagent::place(board).at("board");
  std::vector<Drill> drills;
  for (const auto& pad : placed.at("pads")) {
    if (!pad.contains("drill") || !pad.at("drill").is_number()) continue;
    double diameter = numeric(pad.at("diameter"), "pad diameter");
    const double bore = numeric(pad.at("drill"), "pad drill");
    const auto outline = pads::outline(pad);
    std::optional<pads::Shape> slot;
    const auto hole = pads::hole(pad);
    if (hole && hole->slot()) slot = pads::bore(*hole);
    if (!outline.round() || slot) {
      // Plating stays inside the ring. The copper artwork refuses a hole that breaks out.
      const double depth = pads::depth(pads::shapes(outline), hole ? hole->axis() : pads::Segment{});
      diameter = depth > bore / 2 ? 2 * depth : std::numeric_limits<double>::infinity();
    } else if (diameter <= bore)
      throw std::invalid_argument("through-hole pad diameter must exceed drill");
    drills.push_back({.x = coordinate(pad.at("x"), "pad.x"),
                      .y = coordinate(pad.at("y"), "pad.y"),
                      .low = 0,
                      .high = boardThickness,
                      .diameter = bore,
                      .padDiameter = diameter,
                      .fromLayer = 1,
                      .toLayer = copperLayerCount,
                      .net = pad.value("net", ""),
                      .slot = slot});
  }
  for (const auto& via : board.value("vias", Json::array())) {
    const int first = via.value("fromLayer", 1), last = via.value("toLayer", copperLayerCount);
    (void)span(via, copperLayerCount);
    const double low = std::min(centerOf(first), centerOf(last));
    const double high = std::max(centerOf(first), centerOf(last));
    const double drill = numeric(via.at("drill"), "via drill");
    const double diameter = numeric(via.at("diameter"), "via diameter");
    if (diameter <= drill) throw std::invalid_argument("via diameter must exceed drill");
    const double boreLow = last == copperLayerCount ? 0 : low;
    const double boreHigh = first == 1 ? boardThickness : high;
    drills.push_back({.x = coordinate(via.at("x"), "via.x"),
                      .y = coordinate(via.at("y"), "via.y"),
                      .low = boreLow,
                      .high = boreHigh,
                      .diameter = drill,
                      .padDiameter = diameter,
                      .fromLayer = first,
                      .toLayer = last,
                      .net = via.value("net", "")});
  }
  for (const auto& hole : pads::unplated(placed)) {
    drills.push_back({.x = hole.center[0],
                      .y = hole.center[1],
                      .low = 0,
                      .high = boardThickness,
                      .diameter = hole.diameter,
                      .padDiameter = hole.diameter,
                      .fromLayer = 1,
                      .toLayer = copperLayerCount,
                      .net = hole.net,
                      .plated = false});
    if (hole.slot()) drills.back().slot = pads::bore(hole);
  }

  TopoDS_Compound boardModel;
  BRep_Builder().MakeCompound(boardModel);
  Json layerResults = Json::array();
  std::map<double, copper_detail::Artwork> byGauge;
  const double epsilon = Precision::Confusion() * 8;
  for (const auto& layer : zLayers) {
    const double low = layer.bottom, high = layer.bottom + layer.spec.thickness;
    TopoDS_Shape solid;
    if (layer.copperIndex > 0) {
      // Build each gauge once. Keep the exact drilled trace, pad, via ring
      // and plane geometry and translate the foil onto its physical layer.
      auto [it, fresh] = byGauge.try_emplace(layer.spec.thickness);
      if (fresh) {
        Json request{{"copperThicknessMm", layer.spec.thickness}};
        if (!assembly) request["project"] = args.at("project");
        if (args.contains("pours")) request["pours"] = args.at("pours");
        const auto checked = copper_detail::build(request, &it->second, assembly);
        if (!checked.at("valid").get<bool>())
          throw std::invalid_argument("Invalid copper artwork; run copper inspect before stackup");
      }
      TopoDS_Compound foil;
      BRep_Builder().MakeCompound(foil);
      for (const auto& part : it->second.foils)
        if (part.layer == layer.copperIndex) {
          gp_Trsf translation;
          translation.SetTranslation(gp_Vec(0, 0, low - part.bottom));
          add(foil, BRepBuilderAPI_Transform(part.shape, translation, true).Shape());
        }
      solid = foil;
    } else {
      const auto original =
        BRepPrimAPI_MakeBox(gp_Pnt(0, 0, low), boardWidth, boardHeight, layer.spec.thickness).Shape();
      solid = original;
      TopoDS_Compound cutters;
      BRep_Builder().MakeCompound(cutters);
      for (const auto& drill : drills) {
        const double boreLow = std::max(low, drill.low), boreHigh = std::min(high, drill.high);
        if (boreHigh <= boreLow) continue;
        // Pads and via annuli are already present in each etched foil.
        // Plate only the gap between foils, removing plating volume from the substrate.
        double bore = drill.diameter;
        if (drill.plated && (layer.spec.kind == "dielectric" || layer.spec.kind == "adhesive")) {
          bore = std::min(drill.padDiameter,
                          drill.diameter + 2 * copperByIndex.at(drill.fromLayer).spec.thickness);
          add(boardModel, drill.slot
                            ? copper_detail::barrel(*drill.slot, (bore - drill.diameter) / 2, boreLow,
                                                    boreHigh - boreLow)
                            : annulus(drill.x, drill.y, boreLow, boreHigh, bore, drill.diameter));
        }
        add(cutters, drill.slot
                       ? copper_detail::prism(*drill.slot, (bore - drill.diameter) / 2,
                                              boreLow - epsilon, boreHigh - boreLow + 2 * epsilon)
                       : BRepPrimAPI_MakeCylinder(
                           gp_Ax2(gp_Pnt(drill.x, drill.y, boreLow - epsilon), gp_Dir(0, 0, 1)),
                           bore / 2, boreHigh - boreLow + 2 * epsilon)
                           .Shape());
      }
      if (TopExp_Explorer(cutters, TopAbs_SOLID).More()) {
        BRepAlgoAPI_Cut cut(solid, cutters);
        cut.SetRunParallel(false);
        cut.Build();
        if (!cut.IsDone()) throw std::runtime_error("OCCT stackup layer drill boolean failed");
        solid = cut.Shape();
      }
    }
    add(boardModel, solid);
    GProp_GProps volume;
    BRepGProp::VolumeProperties(solid, volume);
    layerResults.push_back({{"name", layer.spec.name},
                            {"kind", layer.spec.kind},
                            {"material", layer.spec.material},
                            {"thicknessMm", layer.spec.thickness},
                            {"bottomMm", low},
                            {"topMm", high},
                            {"copperIndex", layer.copperIndex},
                            {"solidVolumeMm3", std::abs(volume.Mass())}});
  }

  std::vector<Body> components;
  Json packageCoverage = Json::array();
  const auto placements = board.value("placements", Json::array());
  bool withoutSolid = false;
  for (const auto& placement : placements) {
    const std::string footprint = requiredText(placement, "footprint");
    const bool own = placement.contains("land"), bottom = placement.value("side", Json()) == "bottom";
    const auto pose = [&] {
      return body::Pose{
        .x = coordinate(placement.at("x"), "placement.x"),
        .y = coordinate(placement.at("y"), "placement.y"),
        .rotation = coordinate(placement.value("rotation", Json(0)), "placement.rotation"),
        .bottom = bottom};
    };
    if (own) {
      const std::string name = requiredText(placement, "name");
      const auto& land = placement.at("land");
      if (land.contains("height") || land.contains("mesh")) {
        const auto part = mechanical_detail::customPart(placement, pose(), 0, boardThickness);
        components.push_back({.name = name, .shape = part.shape, .generated = true});
        packageCoverage.push_back({{"placement", name},
                                   {"footprint", footprint},
                                   {"precision", land.contains("mesh") ? "mesh" : "height"}});
        continue;
      }
      // Without height or mesh there is copper only. A housing check needs a solid.
      if (args.contains("housingStep"))
        throw std::invalid_argument("Placement " + name +
                                    ": a custom footprint has no package solid, so the housing fit "
                                    "cannot be checked. Set height or a mesh on its library component, "
                                    "or omit housingStep");
      withoutSolid = true;
      packageCoverage.push_back({{"placement", name}, {"footprint", footprint}, {"precision", "none"}});
      continue;
    }
    const std::string packageId{packageFor(footprint)};
    if (packageId.empty())
      throw std::invalid_argument("unsupported precision package footprint: " + footprint);
    const std::string name = requiredText(placement, "name");
    const auto package = precision_detail::buildPackage(packageId, "nominal");
    const auto shape = bottom
                         ? mechanical_detail::posed(package.shape, pose(), 0, boardThickness)
                         : precision_detail::place(
                             package.shape, coordinate(placement.at("x"), "placement.x"),
                             coordinate(placement.at("y"), "placement.y"), boardThickness,
                             coordinate(placement.value("rotation", Json(0)), "placement.rotation"));
    components.push_back({.name = name, .shape = shape});
    packageCoverage.push_back({{"placement", name},
                               {"footprint", footprint},
                               {"packageId", packageId},
                               {"precision", "nominal"}});
  }
  Json interferences = Json::array();
  const double volumeTolerance =
    Precision::Confusion() * Precision::Confusion() * Precision::Confusion();
  // Turned solids that only touch can share a sliver. For them it counts from 0.000001 mm3 on.
  const auto limit = [&](bool generated) { return generated ? 1e-6 : volumeTolerance; };
  for (const auto& part : components) {
    const double overlap = commonVolume(boardModel, part.shape);
    if (overlap > limit(part.generated))
      interferences.push_back({{"type", "component_board_interference"},
                               {"placement", part.name},
                               {"commonVolumeMm3", overlap}});
  }
  for (std::size_t i = 0; i < components.size(); ++i)
    for (std::size_t j = i + 1; j < components.size(); ++j) {
      const double overlap = commonVolume(components[i].shape, components[j].shape);
      if (overlap > limit(components[i].generated || components[j].generated))
        interferences.push_back({{"type", "component_interference"},
                                 {"first", components[i].name},
                                 {"second", components[j].name},
                                 {"commonVolumeMm3", overlap}});
    }
  TopoDS_Shape housing;
  Json housingBounds = nullptr;
  if (args.contains("housingStep")) {
    if (!args.at("housingStep").is_string())
      throw std::invalid_argument("housingStep must be inline text");
    housing =
      placedHousing(importHousing(args.at("housingStep").get<std::string>(), housingBounds), args);
    Bnd_Box placedBounds;
    BRepBndLib::Add(housing, placedBounds);
    double x1, y1, z1, x2, y2, z2;
    placedBounds.Get(x1, y1, z1, x2, y2, z2);
    housingBounds["min"] = {x1, y1, z1};
    housingBounds["max"] = {x2, y2, z2};
    housingBounds["size"] = {x2 - x1, y2 - y1, z2 - z1};
    const double overlap = commonVolume(boardModel, housing);
    if (overlap > volumeTolerance)
      interferences.push_back({{"type", "housing_board_interference"}, {"commonVolumeMm3", overlap}});
    for (const auto& part : components) {
      const double componentOverlap = commonVolume(part.shape, housing);
      if (componentOverlap > limit(part.generated))
        interferences.push_back({{"type", "housing_component_interference"},
                                 {"placement", part.name},
                                 {"commonVolumeMm3", componentOverlap}});
    }
  }
  TopoDS_Compound assemblyShape;
  BRep_Builder().MakeCompound(assemblyShape);
  add(assemblyShape, boardModel);
  for (const auto& part : components) add(assemblyShape, part.shape);
  if (!housing.IsNull()) add(assemblyShape, housing);
  const bool shapeValid = BRepCheck_Analyzer(assemblyShape, true).IsValid();
  const bool valid = interferences.empty() && shapeValid;
  Json result = metadata;
  result["backendAvailable"] = true;
  result["checksPerformed"] = true;
  result["valid"] = valid;
  result["layers"] = layerResults;
  result["componentCount"] = components.size();
  result["packageCoverage"] = packageCoverage;
  result["drillCount"] = drills.size();
  result["housingBoundsMm"] = housingBounds;
  result["interferences"] = interferences;
  result["shapeValid"] = shapeValid;
  result["modelLimits"] =
    Json::array({"Copper artwork follows routing and pours. Dielectric, adhesive, mask and legend use "
                 "full-board nominal layers. Package solids are precision-catalog nominal primitives, "
                 "not vendor exact solids."});
  if (withoutSolid)
    result["modelLimits"].push_back("Custom footprints have no package solid in this model.");
  if (std::ranges::any_of(components, &Body::generated))
    result["modelLimits"].push_back(
      "Custom footprint bodies are made from their height or mesh, not from vendor models.");
  if (valid && action == "step") {
    const Json roundtrip = precision_detail::exportStep(assemblyShape);
    result["stepRoundtrip"] = roundtrip;
    result["stepRoundtrip"].erase("text");
    if (roundtrip.at("imported").get<bool>()) result["step"] = roundtrip.at("text");
    else result["valid"] = false;
  }
  return result;
#endif
}
}  // namespace scadagent::eda
