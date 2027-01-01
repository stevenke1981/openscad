#include "artwork.h"
#include "copper.h"
#include "footprints/body.h"
#include "solid.h"

#include "../eda/project.h"
#include "../footprints/footprints.h"
#include "../mechanical/custom.h"
#include "../precision/detail.h"
#include "agent.h"
#include "pads/pads.h"

#include <algorithm>
#include <set>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRep_Builder.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Precision.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <gp_Ax2.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>
#endif

namespace scadagent::eda {
namespace {
constexpr std::size_t maxTraces = 4096;
constexpr std::size_t maxVias = 2048;
constexpr std::size_t maxPours = 128;

double number(const Json& value, const std::string& field)
{
  if (!value.is_number()) throw std::invalid_argument(field + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || std::abs(result) > 1'000'000)
    throw std::invalid_argument(field + " must be finite and within +/-1000000 mm");
  return result;
}

double field(const Json& object, const char *key, double fallback)
{
  return object.contains(key) ? number(object.at(key), key) : fallback;
}

std::string text(const Json& object, const char *key)
{
  if (!object.contains(key) || !object.at(key).is_string() ||
      object.at(key).get_ref<const std::string&>().empty())
    throw std::invalid_argument(std::string("expected non-empty string field: ") + key);
  return object.at(key).get<std::string>();
}

Json designFrom(const Json& projectFile)
{
  if (!projectFile.is_object())
    throw std::invalid_argument("project must be an EDA project file object");
  return project(Json{{"action", "inspect"}, {"project", projectFile}}).at("design");
}

#ifdef SCADAGENT_OCCT_AVAILABLE
int viaSpan(const Json& via, int layerCount)
{
  const std::string kind = via.value("kind", "through");
  const int from = via.value("fromLayer", 1);
  const int to = via.value("toLayer", layerCount);
  if (from < 1 || to > layerCount || from > to)
    throw std::invalid_argument("via layer span must be an inclusive 1-based range within board layers");
  if (kind == "through") {
    if (from != 1 || to != layerCount) throw std::invalid_argument("through via must span layers 1..N");
  } else if (kind == "blind") {
    if (!((from == 1 && to > 1 && to < layerCount) ||
          (from > 1 && from < layerCount && to == layerCount)))
      throw std::invalid_argument("blind via must connect one outer layer to an inner layer");
  } else if (kind == "buried") {
    if (from <= 1 || to >= layerCount || from == to)
      throw std::invalid_argument("buried via must connect two different inner layers");
  } else throw std::invalid_argument("via kind must be through, blind or buried");
  if ((via.contains("fromLayer") != via.contains("toLayer")))
    throw std::invalid_argument("via fromLayer and toLayer must be provided together");
  return (to - from + 1);
}

using LayerNet = std::pair<int, std::string>;
using ShapeMap = std::map<LayerNet, TopoDS_Compound>;
struct DrillSpan {
  double x, y, zLow, zHigh, diameter;
  std::optional<pads::Shape> slot{};  // set for a slot, diameter is then its width
};
struct Barrel {
  std::string net;
  int firstLayer, lastLayer;
  TopoDS_Shape shape;
};

void ensure(ShapeMap& shapes, const LayerNet& key)
{
  if (shapes.contains(key)) return;
  TopoDS_Compound compound;
  BRep_Builder().MakeCompound(compound);
  shapes.emplace(key, compound);
}

void add(ShapeMap& shapes, const LayerNet& key, const TopoDS_Shape& shape)
{
  ensure(shapes, key);
  BRep_Builder().Add(shapes.at(key), shape);
}

void add(TopoDS_Compound& target, const TopoDS_Shape& shape)
{
  BRep_Builder().Add(target, shape);
}

double layerCenter(int layer, int count, double boardThickness, double copperThickness)
{
  return boardThickness - copperThickness / 2 -
         static_cast<double>(layer - 1) * (boardThickness - copperThickness) /
           static_cast<double>(count - 1);
}

TopoDS_Shape disc(double x, double y, double z, double diameter, double copperThickness)
{
  return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), gp_Dir(0, 0, 1)), diameter / 2,
                                  copperThickness)
    .Shape();
}

TopoDS_Shape annulus(double x, double y, double zLow, double zHigh, double outerDiameter,
                     double drillDiameter)
{
  if (zHigh <= zLow || outerDiameter <= drillDiameter || drillDiameter < 0)
    throw std::invalid_argument("invalid copper annulus dimensions");
  const auto outer = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, zLow), gp_Dir(0, 0, 1)),
                                              outerDiameter / 2, zHigh - zLow)
                       .Shape();
  const double extra = Precision::Confusion() * 4;
  const auto bore = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, zLow - extra), gp_Dir(0, 0, 1)),
                                             drillDiameter / 2, zHigh - zLow + 2 * extra)
                      .Shape();
  BRepAlgoAPI_Cut cut(outer, bore);
  cut.SetRunParallel(false);
  cut.Build();
  if (!cut.IsDone()) throw std::runtime_error("OCCT copper annulus boolean failed");
  return cut.Shape();
}

TopoDS_Shape route(const Json& points, double width, double z, double thickness)
{
  if (!points.is_array() || points.size() < 2 || points.size() > 4096 || width <= 0)
    throw std::invalid_argument("trace requires 2-4096 points and a positive width");
  std::vector<std::array<double, 2>> xy;
  for (const auto& point : points) {
    if (!point.is_array() || point.size() != 2)
      throw std::invalid_argument("trace points must be [x,y]");
    xy.push_back({number(point.at(0), "trace point x"), number(point.at(1), "trace point y")});
  }
  TopoDS_Compound parts;
  BRep_Builder().MakeCompound(parts);
  for (std::size_t i = 0; i + 1 < xy.size(); ++i) {
    const double dx = xy[i + 1][0] - xy[i][0], dy = xy[i + 1][1] - xy[i][1];
    const double length = std::hypot(dx, dy);
    if (length <= Precision::Confusion()) throw std::invalid_argument("trace has a zero-length segment");
    gp_Trsf transform;
    transform.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), std::atan2(dy, dx));
    transform.SetTranslationPart(gp_Vec(xy[i][0], xy[i][1], z));
    const auto segment =
      BRepPrimAPI_MakeBox(gp_Pnt(0, -width / 2, -thickness / 2), length, width, thickness).Shape();
    add(parts, BRepBuilderAPI_Transform(segment, transform, true).Shape());
  }
  for (const auto& point : xy) add(parts, disc(point[0], point[1], z - thickness / 2, width, thickness));
  return parts;
}

TopoDS_Shape polygon(const Json& points, double z, double thickness)
{
  if (!points.is_array() || points.size() < 3 || points.size() > 4096)
    throw std::invalid_argument("copper pour requires 3-4096 polygon points");
  BRepBuilderAPI_MakePolygon wire;
  for (const auto& point : points) {
    if (!point.is_array() || point.size() != 2) throw std::invalid_argument("pour points must be [x,y]");
    wire.Add(gp_Pnt(number(point.at(0), "pour point x"), number(point.at(1), "pour point y"), z));
  }
  wire.Close();
  if (!wire.IsDone()) throw std::invalid_argument("invalid copper pour polygon");
  const auto face = BRepBuilderAPI_MakeFace(wire.Wire()).Face();
  const auto solid = BRepPrimAPI_MakePrism(face, gp_Vec(0, 0, thickness)).Shape();
  if (!BRepCheck_Analyzer(solid, true).IsValid())
    throw std::invalid_argument("invalid copper pour polygon");
  return solid;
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
      if (!common.IsDone()) throw std::runtime_error("OCCT copper common-volume calculation failed");
      GProp_GProps props;
      BRepGProp::VolumeProperties(common.Shape(), props);
      volume += std::abs(props.Mass());
    }
  }
  return volume;
}

TopoDS_Shape transform(const TopoDS_Shape& shape, double x, double y, double z)
{
  gp_Trsf move;
  move.SetTranslation(gp_Vec(x, y, z));
  return BRepBuilderAPI_Transform(shape, move, true).Shape();
}

TopoDS_Shape drilledBoard(double width, double height, double thickness,
                          const std::vector<DrillSpan>& holes)
{
  const auto block = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), width, height, thickness).Shape();
  if (holes.empty()) return block;
  TopoDS_Compound cutters;
  BRep_Builder().MakeCompound(cutters);
  const double eps = Precision::Confusion() * 8;
  for (const auto& hole : holes)
    add(cutters,
        hole.slot
          ? copper_detail::prism(*hole.slot, 0, hole.zLow - eps, hole.zHigh - hole.zLow + 2 * eps)
          : BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(hole.x, hole.y, hole.zLow - eps), gp_Dir(0, 0, 1)),
                                     hole.diameter / 2, hole.zHigh - hole.zLow + 2 * eps)
              .Shape());
  BRepAlgoAPI_Cut cut(block, cutters);
  cut.SetRunParallel(false);
  cut.Build();
  if (!cut.IsDone()) throw std::runtime_error("OCCT drilled board boolean failed");
  return cut.Shape();
}

TopoDS_Shape shell(const Json& housing, double boardWidth, double boardHeight)
{
  const double width = field(housing, "width", boardWidth + 2 * field(housing, "wall", 2));
  const double height = field(housing, "height", boardHeight + 2 * field(housing, "wall", 2));
  const double depth = field(housing, "depth", 10);
  const double wall = field(housing, "wall", 2), base = field(housing, "base", 2),
               lid = field(housing, "lid", 2);
  if (width <= 2 * wall || height <= 2 * wall || depth <= base + lid || wall <= 0 || base <= 0 ||
      lid < 0)
    throw std::invalid_argument("housing dimensions must leave a positive interior cavity");
  const auto outer = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), width, height, depth).Shape();
  const auto inside = BRepPrimAPI_MakeBox(gp_Pnt(wall, wall, base), width - 2 * wall, height - 2 * wall,
                                          depth - base - lid)
                        .Shape();
  BRepAlgoAPI_Cut cut(outer, inside);
  cut.SetRunParallel(false);
  cut.Build();
  if (!cut.IsDone()) throw std::runtime_error("OCCT housing shell boolean failed");
  return cut.Shape();
}
#endif
}  // namespace

Json copper(const Json& args)
{
  return copper_detail::build(args, nullptr);
}

Json copper_detail::build(const Json& args, [[maybe_unused]] Artwork *artwork, const Json *assembly)
{
  if (!args.is_object()) throw std::invalid_argument("copper args must be an object");
  const std::string action = args.value("action", "inspect");
  if (action != "inspect" && action != "step")
    throw std::invalid_argument("copper action must be inspect or step");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "action" && key != "project" && key != "copperThicknessMm" && key != "clearanceMm" &&
        key != "pours" && key != "housing")
      throw std::invalid_argument("unsupported copper argument: " + key);
  }
  Json report{{"components", Json::array()}};
  if (assembly) report["assembly"] = *assembly;
  else {
    if (!args.contains("project")) throw std::invalid_argument("copper requires project");
    const Json design = designFrom(args.at("project"));
    if (!design.contains("board") || !design.at("board").is_object())
      throw std::invalid_argument("copper project requires a board");
    report = inspect(design);
  }
  const auto& board = report.at("assembly");
  std::set<std::string> nets, pourIds;
  if (assembly)
    for (const auto& pad : board.value("pads", Json::array())) nets.insert(text(pad, "net"));
  for (const auto& component : report.at("components")) {
    for (const auto *pin : {"a", "b"}) nets.insert(text(component, pin));
  }
  for (const auto& part : report.value("custom", Json::array()))
    for (const auto& pin : part.at("pins")) nets.insert(pin.at("net").get<std::string>());
  const int layers = board.value("layers", 2);
  if (layers < 2 || layers > 32)
    throw std::invalid_argument("board.layers must be an integer from 2 to 32");
  const double boardWidth = number(board.at("width"), "board.width");
  const double boardHeight = number(board.at("height"), "board.height");
  const double boardThickness = field(board, "thickness", 1.6);
  const double copperThickness = field(args, "copperThicknessMm", 0.035);
  const double clearance = field(args, "clearanceMm", field(board, "clearance", 0.2));
  if (boardWidth <= 0 || boardHeight <= 0 || boardThickness <= 0 || copperThickness <= 0 ||
      copperThickness >= boardThickness / static_cast<double>(layers) || clearance < 0)
    throw std::invalid_argument("invalid board, copper thickness, or clearance dimensions");
  const Json emptyArray = Json::array();
  const Json traces = board.value("traces", emptyArray);
  const Json vias = board.value("vias", emptyArray);
  const Json planes = board.value("planes", emptyArray);
  const Json pours = args.value("pours", emptyArray);
  if (!traces.is_array() || traces.size() > maxTraces)
    throw std::invalid_argument("board.traces exceeds limit");
  if (!vias.is_array() || vias.size() > maxVias) throw std::invalid_argument("board.vias exceeds limit");
  if (!planes.is_array() || planes.size() > maxPours || !pours.is_array() || pours.size() > maxPours)
    throw std::invalid_argument("copper planes/pours exceed limit");
  for (const auto& plane : planes) {
    const double value = field(plane, "clearance", clearance);
    if (value < 0) throw std::invalid_argument("plane clearance cannot be negative");
  }
  for (const auto& pour : pours) {
    if (!nets.contains(text(pour, "net"))) throw std::invalid_argument("Unknown pour net");
    if (!pourIds.insert(text(pour, "id")).second) throw std::invalid_argument("Duplicate pour id");
    const double value = field(pour, "clearance", clearance);
    if (value < 0) throw std::invalid_argument("pour clearance cannot be negative");
  }

#ifndef SCADAGENT_OCCT_AVAILABLE
  return {{"available", false},
          {"valid", false},
          {"backendAvailable", false},
          {"checksPerformed", false},
          {"reason", "OpenCASCADE ModelingAlgorithms and DataExchange were not found at configure time"},
          {"layerCount", layers},
          {"traceCount", traces.size()},
          {"viaCount", vias.size()}};
#else
  ShapeMap actual, clearanceShapes;
  std::vector<DrillSpan> physicalHoles;
  std::vector<Barrel> barrels;
  Json violations = Json::array();
  struct Package {
    std::string name;
    TopoDS_Shape shape;
    bool generated = false;  // from the height or mesh of a custom footprint
  };
  std::vector<Package> components;
  const auto packageFor = [](const std::string& footprint) -> std::string {
    if (footprint == "TO_92") return "TO92_2N3904";
    if (footprint == "SOT23") return "SOT23_PMBT3904";
    if (footprint == "DIP_8") return "DIP8_LM358P";
    if (footprint == "CHIP_0805") return "CHIP0805_RC0805FR_07100KL";
    return {};
  };
  const double housingWall = args.contains("housing") ? field(args.at("housing"), "wall", 2.0) : 0;
  const double housingBase = args.contains("housing") ? field(args.at("housing"), "base", 2.0) : 0;
  const auto layer = [&](const Json& object, int fallback) {
    const Json value = object.value("layer", Json(fallback));
    if (!value.is_number_integer())
      throw std::invalid_argument("copper layer must be a 1-based integer");
    if (value < 1 || value > layers) throw std::invalid_argument("Invalid copper layer");
    return value.get<int>();
  };
  for (const auto& trace : traces) {
    const std::string net = text(trace, "net");
    const int selectedLayer = layer(trace, 1);
    const double width = number(trace.at("width"), "trace.width");
    if (width <= 0) throw std::invalid_argument("trace width must be positive");
    const Json& points = trace.at("points");
    const double center = layerCenter(selectedLayer, layers, boardThickness, copperThickness);
    const double z = center - copperThickness / 2;
    add(actual, {selectedLayer, net}, route(points, width, center, copperThickness));
    add(clearanceShapes, {selectedLayer, net},
        route(points, width + clearance, center, copperThickness));
    for (const auto& p : points) {
      const double x = number(p.at(0), "trace point x"), y = number(p.at(1), "trace point y");
      if (x < width / 2 || y < width / 2 || x > boardWidth - width / 2 || y > boardHeight - width / 2)
        violations.push_back(
          {{"type", "trace_outside_board"}, {"id", trace.value("id", "")}, {"net", net}});
    }
    (void)z;
  }
  const Json placed = scadagent::place(board).at("board");
  const auto unplated = pads::unplated(placed);
  Json withoutSolid = Json::array();
  for (const auto& placement : board.at("placements")) {
    const std::string name = text(placement, "name");
    const bool own = placement.contains("land"), bottom = placement.value("side", Json()) == "bottom";
    // On the board as it lies in the housing.
    const auto pose = [&] {
      return body::Pose{.x = number(placement.at("x"), "placement.x") + housingWall,
                        .y = number(placement.at("y"), "placement.y") + housingWall,
                        .rotation = field(placement, "rotation", 0),
                        .bottom = bottom};
    };
    if (own && (placement.at("land").contains("height") || placement.at("land").contains("mesh"))) {
      const auto part = mechanical_detail::customPart(placement, pose(), housingBase, boardThickness);
      components.push_back({.name = name, .shape = part.shape, .generated = true});
      continue;
    }
    const std::string packageId = own ? std::string{} : packageFor(text(placement, "footprint"));
    if (packageId.empty()) {
      // A custom footprint without height or mesh brings its copper only. A housing check needs a solid.
      if (own && !args.contains("housing")) {
        withoutSolid.push_back(name);
        continue;
      }
      violations.push_back({{"type", "unsupported_precision_component"},
                            {"placement", name},
                            {"footprint", placement.at("footprint")}});
      continue;
    }
    const auto package = precision_detail::buildPackage(packageId, "nominal");
    components.push_back(
      {.name = name,
       .shape =
         bottom ? mechanical_detail::posed(package.shape, pose(), housingBase, boardThickness)
                : precision_detail::place(
                    package.shape, number(placement.at("x"), "placement.x") + housingWall,
                    number(placement.at("y"), "placement.y") + housingWall, boardThickness + housingBase,
                    number(placement.at("rotation"), "placement.rotation"))});
  }
  for (const auto& pad : placed.at("pads")) {
    const std::string net = text(pad, "net");
    const double x = number(pad.at("x"), "pad.x"), y = number(pad.at("y"), "pad.y");
    const double diameter = number(pad.at("diameter"), "pad.diameter");
    const auto outline = pads::outline(pad);
    const bool through = pad.contains("drill") && pad.at("drill").is_number();
    const auto bore = through ? pads::hole(pad) : std::nullopt;
    // Plain discs with round holes keep their cylinders, every other pad is built from its shapes.
    const bool plain = outline.round() && !(bore && bore->slot());
    if (plain ? x - diameter / 2 < 0 || y - diameter / 2 < 0 || x + diameter / 2 > boardWidth ||
                  y + diameter / 2 > boardHeight
              : !pads::inBounds(outline, boardWidth, boardHeight))
      violations.push_back(
        {{"type", "pad_outside_board"}, {"name", pad.value("name", "")}, {"net", net}});
    if (!plain) {
      const auto shapes = pads::shapes(outline);
      const auto addShapes = [&](int selected) {
        const double low =
          layerCenter(selected, layers, boardThickness, copperThickness) - copperThickness / 2;
        for (const auto& shape : shapes) {
          add(actual, {selected, net}, copper_detail::prism(shape, 0, low, copperThickness));
          add(clearanceShapes, {selected, net},
              copper_detail::prism(shape, clearance / 2, low, copperThickness));
        }
      };
      if (!through) {
        addShapes(layer(pad, 1));
        continue;
      }
      const double drill = number(pad.at("drill"), "pad.drill");
      if (!bore) throw std::invalid_argument("through-hole pad ring is invalid");
      const auto hole = pads::bore(*bore);
      const double depth = pads::depth(shapes, bore->axis());
      if (depth <= drill / 2 && !copper_detail::surrounds(shapes, hole))
        throw std::invalid_argument("Pad " + pad.value("name", std::string("?")) +
                                    ": the hole breaks out of its copper. Enlarge the pad or reduce "
                                    "the drill");
      physicalHoles.push_back({.x = x, .y = y, .zLow = 0, .zHigh = boardThickness, .diameter = drill});
      if (bore->slot()) physicalHoles.back().slot = hole;
      const double plating =
        depth > drill / 2 ? std::min(copperThickness, depth - drill / 2) : copperThickness;
      barrels.push_back({.net = net,
                         .firstLayer = 1,
                         .lastLayer = layers,
                         .shape = copper_detail::barrel(hole, plating, 0, boardThickness)});
      for (int selected = 1; selected <= layers; ++selected) addShapes(selected);
      continue;
    }
    if (through) {
      const double drill = number(pad.at("drill"), "pad.drill");
      if (drill <= 0 || diameter <= drill)
        throw std::invalid_argument("through-hole pad ring is invalid");
      physicalHoles.push_back({.x = x, .y = y, .zLow = 0, .zHigh = boardThickness, .diameter = drill});
      barrels.push_back({.net = net,
                         .firstLayer = 1,
                         .lastLayer = layers,
                         .shape = annulus(x, y, 0, boardThickness,
                                          std::min(diameter, drill + 2 * copperThickness), drill)});
      for (int selected = 1; selected <= layers; ++selected) {
        const double center = layerCenter(selected, layers, boardThickness, copperThickness);
        add(actual, {selected, net},
            annulus(x, y, center - copperThickness / 2, center + copperThickness / 2, diameter, drill));
        add(clearanceShapes, {selected, net},
            disc(x, y, center - copperThickness / 2, diameter + clearance, copperThickness));
      }
    } else {
      const int selected = layer(pad, 1);
      const double center = layerCenter(selected, layers, boardThickness, copperThickness);
      add(actual, {selected, net}, disc(x, y, center - copperThickness / 2, diameter, copperThickness));
      add(clearanceShapes, {selected, net},
          disc(x, y, center - copperThickness / 2, diameter + clearance, copperThickness));
    }
  }
  for (const auto& via : vias) {
    const std::string net = text(via, "net");
    const double x = number(via.at("x"), "via.x"), y = number(via.at("y"), "via.y");
    const double diameter = number(via.at("diameter"), "via.diameter");
    const double drill = number(via.at("drill"), "via.drill");
    if (diameter <= drill || drill <= 0)
      throw std::invalid_argument("via diameter must exceed positive drill");
    if ((via.contains("fromLayer") != via.contains("toLayer")))
      throw std::invalid_argument("via fromLayer and toLayer must be provided together");
    const int from = via.value("fromLayer", 1), to = via.value("toLayer", layers);
    (void)viaSpan(via, layers);
    const double zLow = layerCenter(to, layers, boardThickness, copperThickness) - copperThickness / 2;
    const double zHigh =
      layerCenter(from, layers, boardThickness, copperThickness) + copperThickness / 2;
    physicalHoles.push_back({.x = x, .y = y, .zLow = zLow, .zHigh = zHigh, .diameter = drill});
    barrels.push_back(
      {.net = net,
       .firstLayer = from,
       .lastLayer = to,
       .shape = annulus(x, y, zLow, zHigh, std::min(diameter, drill + 2 * copperThickness), drill)});
    for (int selected = from; selected <= to; ++selected) {
      const double center = layerCenter(selected, layers, boardThickness, copperThickness);
      add(actual, {selected, net},
          annulus(x, y, center - copperThickness / 2, center + copperThickness / 2, diameter, drill));
      add(clearanceShapes, {selected, net},
          disc(x, y, center - copperThickness / 2, diameter + clearance, copperThickness));
    }
    if (x - (diameter + clearance) / 2 < 0 || y - (diameter + clearance) / 2 < 0 ||
        x + (diameter + clearance) / 2 > boardWidth || y + (diameter + clearance) / 2 > boardHeight)
      violations.push_back({{"type", "via_outside_board"}, {"id", via.value("id", "")}, {"net", net}});
  }

  struct Pour {
    int layer;
    std::string net;
    std::string id;
    double clearance;
    Json points;
  };
  std::vector<Pour> allPours;
  for (const auto& plane : planes) {
    const int selected = layer(plane, 1);
    const std::string net = text(plane, "net");
    const double planeClearance = field(plane, "clearance", clearance);
    allPours.push_back(
      {.layer = selected,
       .net = net,
       .id = plane.value("id", "plane"),
       .clearance = planeClearance,
       .points = Json::array({Json::array({0, 0}), Json::array({boardWidth, 0}),
                              Json::array({boardWidth, boardHeight}), Json::array({0, boardHeight})})});
  }
  for (const auto& pour : pours) {
    const int selected = layer(pour, 1);
    allPours.push_back({.layer = selected,
                        .net = text(pour, "net"),
                        .id = text(pour, "id"),
                        .clearance = field(pour, "clearance", clearance),
                        .points = pour.at("points")});
  }
  for (const auto& pour : allPours) {
    const double z =
      layerCenter(pour.layer, layers, boardThickness, copperThickness) - copperThickness / 2;
    TopoDS_Shape fill = polygon(pour.points, z, copperThickness);
    for (const auto& point : pour.points)
      if (number(point.at(0), "pour x") < 0 || number(point.at(0), "pour x") > boardWidth ||
          number(point.at(1), "pour y") < 0 || number(point.at(1), "pour y") > boardHeight)
        violations.push_back({{"type", "pour_outside_board"}, {"id", pour.id}, {"net", pour.net}});
    TopoDS_Compound keepouts;
    BRep_Builder().MakeCompound(keepouts);
    const double cutEpsilon = Precision::Confusion() * 12;
    const double centerZ = layerCenter(pour.layer, layers, boardThickness, copperThickness);
    for (const auto& trace : traces) {
      if (text(trace, "net") == pour.net || layer(trace, 1) != pour.layer) continue;
      const double width = number(trace.at("width"), "trace.width") + 2 * pour.clearance;
      add(keepouts, route(trace.at("points"), width, centerZ, copperThickness + 2 * cutEpsilon));
    }
    for (const auto& pad : placed.at("pads")) {
      if (text(pad, "net") == pour.net) continue;
      const bool through = pad.contains("drill") && pad.at("drill").is_number();
      if (!through && layer(pad, 1) != pour.layer) continue;
      if (const auto outline = pads::outline(pad); !outline.round()) {
        for (const auto& shape : pads::shapes(outline))
          add(keepouts,
              copper_detail::prism(shape, pour.clearance, centerZ - copperThickness / 2 - cutEpsilon,
                                   copperThickness + 2 * cutEpsilon));
        continue;
      }
      add(keepouts, disc(number(pad.at("x"), "pad.x"), number(pad.at("y"), "pad.y"),
                         centerZ - copperThickness / 2 - cutEpsilon,
                         number(pad.at("diameter"), "pad.diameter") + 2 * pour.clearance,
                         copperThickness + 2 * cutEpsilon));
    }
    for (const auto& via : vias) {
      if (text(via, "net") == pour.net) continue;
      if ((via.contains("fromLayer") != via.contains("toLayer")))
        throw std::invalid_argument("via fromLayer and toLayer must be provided together");
      const int from = via.value("fromLayer", 1), to = via.value("toLayer", layers);
      (void)viaSpan(via, layers);
      if (pour.layer < from || pour.layer > to) continue;
      add(keepouts, disc(number(via.at("x"), "via.x"), number(via.at("y"), "via.y"),
                         centerZ - copperThickness / 2 - cutEpsilon,
                         number(via.at("diameter"), "via.diameter") + 2 * pour.clearance,
                         copperThickness + 2 * cutEpsilon));
    }
    // The hole itself is drilled out of every conductor below. Other nets also keep their distance.
    for (const auto& hole : unplated) {
      if (!hole.net.empty() && hole.net == pour.net) continue;
      add(keepouts, copper_detail::prism(pads::bore(hole), pour.clearance,
                                         centerZ - copperThickness / 2 - cutEpsilon,
                                         copperThickness + 2 * cutEpsilon));
    }
    for (const auto& other : allPours) {
      if (other.layer != pour.layer || other.net == pour.net) continue;
      add(keepouts, polygon(other.points, z - cutEpsilon, copperThickness + 2 * cutEpsilon));
      Json boundary = other.points;
      boundary.push_back(other.points.at(0));
      const double separation = std::max(other.clearance, pour.clearance);
      if (separation > 0)
        add(keepouts, route(boundary, 2 * separation, centerZ, copperThickness + 2 * cutEpsilon));
    }
    if (!keepouts.IsNull()) {
      for (TopExp_Explorer obstacle(keepouts, TopAbs_SOLID); obstacle.More(); obstacle.Next()) {
        BRepAlgoAPI_Cut cut(fill, obstacle.Current());
        cut.SetRunParallel(false);
        cut.Build();
        if (!cut.IsDone()) throw std::runtime_error("OCCT polygon pour clearance cut failed");
        fill = cut.Shape();
      }
    }
    add(actual, {pour.layer, pour.net}, fill);
    add(clearanceShapes, {pour.layer, pour.net}, fill);
  }

  // Unplated holes cut every layer. Only copper of the net that the hole names may reach it.
  for (const auto& item : unplated) {
    physicalHoles.push_back({.x = item.center[0],
                             .y = item.center[1],
                             .zLow = 0,
                             .zHigh = boardThickness,
                             .diameter = item.diameter});
    const auto hole = pads::bore(item);
    if (item.slot()) physicalHoles.back().slot = hole;
    if (std::ranges::any_of(hole.points, [&](const Point& p) {
          return p[0] < hole.radius || p[1] < hole.radius || p[0] + hole.radius > boardWidth ||
                 p[1] + hole.radius > boardHeight;
        }))
      violations.push_back({{"type", "hole_outside_board"}, {"hole", item.name}});
    const auto keep = [&](const std::string& net, const std::vector<pads::Shape>& shapes,
                          const std::string& name) {
      if (!item.net.empty() && net == item.net) return;
      const double gap = pads::gap({hole}, shapes);
      if (gap + 1e-9 >= clearance) return;
      violations.push_back({{"type", "hole_clearance"},
                            {"hole", item.name},
                            {"item", name},
                            {"net", net},
                            {"actualMm", gap},
                            {"requiredMm", clearance}});
    };
    for (const auto& pad : placed.at("pads"))
      keep(text(pad, "net"), pads::shapes(pads::outline(pad)), pad.value("name", ""));
    for (const auto& via : vias)
      keep(text(via, "net"),
           {{.points = {{number(via.at("x"), "via.x"), number(via.at("y"), "via.y")}},
             .radius = number(via.at("diameter"), "via.diameter") / 2}},
           via.value("id", "via"));
    for (const auto& trace : traces) {
      const auto points = trace.at("points").get<std::vector<Point>>();
      for (std::size_t i = 1; i < points.size(); ++i)
        keep(text(trace, "net"),
             {{.points = {points[i - 1], points[i]}, .radius = number(trace.at("width"), "width") / 2}},
             trace.value("id", "trace"));
    }
  }

  Json conflicts = Json::array();
  const double tolerance = Precision::Confusion() * Precision::Confusion() * Precision::Confusion();
  for (auto a = clearanceShapes.begin(); a != clearanceShapes.end(); ++a)
    for (auto b = std::next(a); b != clearanceShapes.end(); ++b) {
      if (a->first.first != b->first.first || a->first.second == b->first.second) continue;
      const double overlap = commonVolume(a->second, b->second);
      if (overlap > tolerance)
        conflicts.push_back({{"type", "clearance"},
                             {"firstNet", a->first.second},
                             {"secondNet", b->first.second},
                             {"layer", a->first.first},
                             {"clearanceOverlapMm3", overlap}});
    }
  Json copperByLayer = Json::array();
  Json barrelVolumes = Json::array();
  // Count overlapping caps, tracks, pads and pours once per layer and net.
  // Remove drilled material even where a same-net pour crosses the bore.
  std::map<LayerNet, TopoDS_Shape> conductors;
  for (const auto& [key, pieces] : actual) {
    TopoDS_Shape shape;
    for (TopExp_Explorer part(pieces, TopAbs_SOLID); part.More(); part.Next()) {
      if (shape.IsNull()) shape = part.Current();
      else {
        BRepAlgoAPI_Fuse join(shape, part.Current());
        if (!join.IsDone()) throw std::runtime_error("OCCT conductor union failed");
        shape = join.Shape();
      }
    }
    if (shape.IsNull()) continue;
    const double center = layerCenter(key.first, layers, boardThickness, copperThickness);
    for (const auto& hole : physicalHoles) {
      if (center < hole.zLow || center > hole.zHigh) continue;
      BRepAlgoAPI_Cut cut(
        shape, hole.slot
                 ? copper_detail::prism(*hole.slot, 0, center - copperThickness, 2 * copperThickness)
                 : disc(hole.x, hole.y, center - copperThickness, hole.diameter, 2 * copperThickness));
      if (!cut.IsDone()) throw std::runtime_error("OCCT copper drill failed");
      shape = cut.Shape();
    }
    conductors.emplace(key, shape);
    if (artwork)
      artwork->foils.push_back(
        {.layer = key.first, .bottom = center - copperThickness / 2, .shape = shape});
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    copperByLayer.push_back(
      {{"layer", key.first}, {"net", key.second}, {"volumeMm3", std::abs(props.Mass())}});
  }
  for (const auto& barrel : barrels) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(barrel.shape, props);
    barrelVolumes.push_back({{"net", barrel.net},
                             {"fromLayer", barrel.firstLayer},
                             {"toLayer", barrel.lastLayer},
                             {"volumeMm3", std::abs(props.Mass())}});
  }
  const auto substrate = drilledBoard(boardWidth, boardHeight, boardThickness, physicalHoles);
  TopoDS_Shape housingShell;
  double shiftX = 0, shiftY = 0, shiftZ = 0;
  Json housingConflicts = Json::array();
  if (args.contains("housing")) {
    if (!args.at("housing").is_object()) throw std::invalid_argument("housing must be an object");
    const Json& h = args.at("housing");
    const double wall = field(h, "wall", 2), base = field(h, "base", 2);
    shiftX = wall;
    shiftY = wall;
    shiftZ = base;
    housingShell = shell(h, boardWidth, boardHeight);
    const double boardOverlap = commonVolume(housingShell, transform(substrate, shiftX, shiftY, shiftZ));
    if (boardOverlap > tolerance)
      housingConflicts.push_back(
        {{"type", "housing_board_interference"}, {"commonVolumeMm3", boardOverlap}});
    for (const auto& [key, shape] : conductors) {
      const double overlap = commonVolume(housingShell, transform(shape, shiftX, shiftY, shiftZ));
      if (overlap > tolerance)
        housingConflicts.push_back({{"type", "housing_copper_interference"},
                                    {"net", key.second},
                                    {"layer", key.first},
                                    {"commonVolumeMm3", overlap}});
    }
    for (const auto& barrel : barrels) {
      const double overlap = commonVolume(housingShell, transform(barrel.shape, shiftX, shiftY, shiftZ));
      if (overlap > tolerance)
        housingConflicts.push_back({{"type", "housing_copper_interference"},
                                    {"net", barrel.net},
                                    {"fromLayer", barrel.firstLayer},
                                    {"toLayer", barrel.lastLayer},
                                    {"commonVolumeMm3", overlap}});
    }
    for (const auto& component : components) {
      const double overlap = commonVolume(housingShell, component.shape);
      // Turned solids that only touch can share a sliver. It counts from 0.000001 mm3 on.
      if (overlap > (component.generated ? 1e-6 : tolerance))
        housingConflicts.push_back({{"type", "housing_component_interference"},
                                    {"placement", component.name},
                                    {"commonVolumeMm3", overlap}});
    }
  }
  TopoDS_Compound resultShape;
  BRep_Builder().MakeCompound(resultShape);
  add(resultShape, transform(substrate, shiftX, shiftY, shiftZ));
  for (const auto& [key, shape] : conductors) {
    (void)key;
    add(resultShape, transform(shape, shiftX, shiftY, shiftZ));
  }
  for (const auto& barrel : barrels) add(resultShape, transform(barrel.shape, shiftX, shiftY, shiftZ));
  for (const auto& component : components) add(resultShape, component.shape);
  if (!housingShell.IsNull()) add(resultShape, housingShell);
  const bool shapeValid = BRepCheck_Analyzer(resultShape, true).IsValid();
  const bool valid = violations.empty() && conflicts.empty() && housingConflicts.empty() && shapeValid;
  Json result{
    {"available", true},
    {"backendAvailable", true},
    {"checksPerformed", true},
    {"valid", valid},
    {"layerCount", layers},
    {"copperThicknessMm", copperThickness},
    {"clearanceMm", clearance},
    {"traceCount", traces.size()},
    {"viaCount", vias.size()},
    {"physicalDrillCount", physicalHoles.size()},
    {"conductorsByLayer", copperByLayer},
    {"platedBarrels", barrelVolumes},
    {"clearanceConflicts", conflicts},
    {"housingConflicts", housingConflicts},
    {"violations", violations},
    {"shapeValid", shapeValid},
    {"modelLimits",
     Json::array(
       {"Nominal B-Rep traces/pads/vias; polygon pours use clearance subtraction. Copper thickness, "
        "plated barrel finish, roughness and fabrication tolerances are not vendor exact."})}};
  if (!withoutSolid.empty()) {
    result["componentsWithoutSolid"] = std::move(withoutSolid);
    result["modelLimits"].push_back("Custom footprints have no package solid in this model.");
  }
  if (std::ranges::any_of(components, &Package::generated))
    result["modelLimits"].push_back(
      "Custom footprint bodies are made from their height or mesh, not from vendor models.");
  if (valid && action == "step") {
    const Json roundtrip = precision_detail::exportStep(resultShape);
    result["stepRoundtrip"] = roundtrip;
    result["stepRoundtrip"].erase("text");
    if (roundtrip.at("imported").get<bool>()) result["step"] = roundtrip.at("text");
    else result["valid"] = false;
  }
  return result;
#endif
}
}  // namespace scadagent::eda
