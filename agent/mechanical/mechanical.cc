#include "mechanical.h"
#include "footprints/body.h"
#include "step.h"
#include "streams.h"
#include "detail.h"
#include "custom.h"
#include "agent.h"
#include <cstddef>
#include <system_error>
#include <utility>

#include "../eda/enclosure.h"
#include "../eda/project.h"
#include "../footprints/footprints.h"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <mutex>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <BRep_Builder.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Precision.hxx>
#include <STEPControl_Reader.hxx>
#include <STEPControl_Writer.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <STEPControl_StepModelType.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Ax2.hxx>
#include <gp_Trsf.hxx>
#endif

namespace scadagent::eda {
namespace {

double number(const Json& value, const char *field)
{
  if (!value.is_number()) throw std::invalid_argument(std::string(field) + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || std::abs(result) > 1'000'000.0)
    throw std::invalid_argument(std::string(field) + " must be finite and within +/-1000000 mm");
  return result;
}

[[maybe_unused]] double field(const Json& object, const char *key, double fallback)
{
  return object.contains(key) ? number(object.at(key), key) : fallback;
}

Json designFrom(const Json& projectFile)
{
  if (!projectFile.is_object())
    throw std::invalid_argument("project must be an EDA project file object");
  Json design = project(Json{{"action", "inspect"}, {"project", projectFile}}).at("design");
  const Json report = inspect(design);
  if (report.contains("assembly")) return {{"board", report.at("assembly")}};
  return design;
}

#ifdef SCADAGENT_OCCT_AVAILABLE
struct PlacedBody {
  std::string name;
  TopoDS_Shape shape;
  double x, y, halfX, halfY, bottom, top;
  // Set for custom footprints and parts on the bottom. Their solids are checked one by one.
  std::vector<TopoDS_Shape> solids{};
  TopoDS_Shape keepout{};
};

TopoDS_Shape box(double x, double y, double z, double width, double height, double depth)
{
  if (width <= 0 || height <= 0 || depth <= 0)
    throw std::invalid_argument("solid dimensions must be positive");
  return BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), width, height, depth).Shape();
}

double commonVolume(const TopoDS_Shape& first, const TopoDS_Shape& second)
{
  BRepAlgoAPI_Common common(first, second);
  common.SetRunParallel(false);
  common.Build();
  if (!common.IsDone()) throw std::runtime_error("OCCT BRep common operation failed");
  GProp_GProps props;
  BRepGProp::VolumeProperties(common.Shape(), props);
  return std::abs(props.Mass());
}

bool intersects(const TopoDS_Shape& first, const TopoDS_Shape& second)
{
  const double volume = commonVolume(first, second);
  return volume > Precision::Confusion() * Precision::Confusion() * Precision::Confusion();
}

bool boundsOverlap(const PlacedBody& a, const PlacedBody& b)
{
  const double tol = Precision::Confusion();
  return std::abs(a.x - b.x) <= a.halfX + b.halfX + tol &&
         std::abs(a.y - b.y) <= a.halfY + b.halfY + tol && a.bottom < b.top - tol &&
         b.bottom < a.top - tol;
}

void appendConflict(Json& violations, std::string type, Json detail = Json::object())
{
  detail["type"] = std::move(type);
  violations.push_back(std::move(detail));
}

Bnd_Box boundsOf(const TopoDS_Shape& shape)
{
  Bnd_Box box;
  BRepBndLib::Add(shape, box);
  return box;
}

// Turned solids that only touch can share a sliver. It counts from 0.000001 mm3 on.
bool overlaps(const TopoDS_Shape& first, const Bnd_Box& area, const TopoDS_Shape& second)
{
  return !area.IsOut(boundsOf(second)) && commonVolume(first, second) > 1e-6;
}

bool anyOverlap(const TopoDS_Shape& shape, const std::vector<TopoDS_Shape>& solids)
{
  const auto area = boundsOf(shape);
  return std::ranges::any_of(solids,
                             [&](const TopoDS_Shape& solid) { return overlaps(shape, area, solid); });
}

bool bodiesIntersect(const PlacedBody& a, const PlacedBody& b)
{
  if (a.solids.empty() && b.solids.empty()) return intersects(a.shape, b.shape);
  const auto first = a.solids.empty() ? std::vector<TopoDS_Shape>{a.shape} : a.solids;
  const auto second = b.solids.empty() ? std::vector<TopoDS_Shape>{b.shape} : b.solids;
  return std::ranges::any_of(first,
                             [&](const TopoDS_Shape& solid) { return anyOverlap(solid, second); });
}

PlacedBody placedBody(std::string name, TopoDS_Shape shape, std::vector<TopoDS_Shape> solids)
{
  const auto box = boundsOf(shape);
  const gp_Pnt low = box.CornerMin(), high = box.CornerMax();
  return {.name = std::move(name),
          .shape = std::move(shape),
          .x = (low.X() + high.X()) / 2,
          .y = (low.Y() + high.Y()) / 2,
          .halfX = (high.X() - low.X()) / 2,
          .halfY = (high.Y() - low.Y()) / 2,
          .bottom = low.Z(),
          .top = high.Z(),
          .solids = std::move(solids)};
}

bool onBottom(const Json& placement)
{
  if (!placement.contains("side")) return false;
  const auto& side = placement.at("side");
  if (side != "top" && side != "bottom")
    throw std::invalid_argument("placement.side must be top or bottom");
  return side == "bottom";
}

#endif
}  // namespace

#ifdef SCADAGENT_OCCT_AVAILABLE
Json exportAndRead(const TopoDS_Shape& model)
{
  // The OCCT writers share process-wide stream printers.
  const std::scoped_lock lock(streamMutex);
  static std::random_device random;
  std::filesystem::path directory;
  {
    for (int attempt = 0; attempt < 32; ++attempt) {
      directory =
        std::filesystem::temp_directory_path() /
        ("openscad-agent-mechanical-" + std::to_string(random()) + "-" + std::to_string(random()));
      std::error_code ec;
      if (std::filesystem::create_directory(directory, ec)) break;
      directory.clear();
    }
  }
  if (directory.empty()) throw std::runtime_error("cannot allocate unique STEP temporary directory");
  const auto base = directory / "assembly.step";
  const struct Cleanup {
    std::filesystem::path path;
    ~Cleanup()
    {
      std::error_code ec;
      std::filesystem::remove_all(path, ec);
    }
  } cleanup{directory};
  // STEPControl reports progress through OCCT's default stdio printers. Keep
  // those messages out of the JSON-RPC stdout stream and restore on exceptions.
  const struct QuietOutput {
    std::ostringstream sink;
    std::streambuf *const out = std::cout.rdbuf(sink.rdbuf());
    std::streambuf *const err = std::cerr.rdbuf(sink.rdbuf());
    ~QuietOutput()
    {
      std::cout.rdbuf(out);
      std::cerr.rdbuf(err);
    }
  } quiet;
  STEPControl_Writer writer;
  writer.SetTolerance(Precision::Confusion());
  if (writer.Transfer(model, STEPControl_AsIs) != IFSelect_RetDone ||
      writer.Write(base.string().c_str()) != IFSelect_RetDone)
    throw std::runtime_error("OCCT STEP export failed");
  const std::ifstream input(base, std::ios::binary);
  if (!input) throw std::runtime_error("cannot read exported STEP file");
  std::ostringstream contents;
  contents << input.rdbuf();
  STEPControl_Reader reader;
  if (reader.ReadFile(base.string().c_str()) != IFSelect_RetDone || reader.TransferRoots() <= 0)
    throw std::runtime_error("OCCT STEP import failed");
  const TopoDS_Shape imported = reader.OneShape();
  const bool valid = !imported.IsNull() && BRepCheck_Analyzer(imported, true).IsValid();
  int expected = 0;
  for (TopExp_Explorer it(model, TopAbs_SOLID); it.More(); it.Next()) ++expected;
  int solids = 0;
  for (TopExp_Explorer it(imported, TopAbs_SOLID); it.More(); it.Next()) ++solids;
  GProp_GProps before, after;
  BRepGProp::VolumeProperties(model, before);
  BRepGProp::VolumeProperties(imported, after);
  const double volumeError = std::abs(before.Mass() - after.Mass());
  const double volumeTolerance =
    std::max(Precision::Confusion() * Precision::Confusion() * Precision::Confusion(),
             std::abs(before.Mass()) * 1e-9);
  return Json{{"text", contents.str()},
              {"imported", valid && solids == expected && solids > 0 && volumeError <= volumeTolerance},
              {"solid_count", solids},
              {"expected_solid_count", expected},
              {"volume_mm3", after.Mass()},
              {"volume_error_mm3", volumeError},
              {"volume_tolerance_mm3", volumeTolerance}};
}
#endif

Json mechanical(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("mechanical args must be an object");
  const std::string action = args.value("action", "check");
  if (action == "status") {
#ifdef SCADAGENT_OCCT_AVAILABLE
    return {{"available", true}, {"valid", true}, {"backend", "OpenCASCADE BRep + STEP"}};
#else
    return {
      {"available", false},
      {"valid", false},
      {"backend", "unavailable"},
      {"reason", "OpenCASCADE ModelingAlgorithms and DataExchange were not found at configure time"}};
#endif
  }
  if (action != "check") throw std::invalid_argument("mechanical action must be status or check");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "action" && key != "project" && key != "housing" && key != "stepRoundtrip" &&
        key != "detailed" && key != "mountingHoles")
      throw std::invalid_argument("unsupported mechanical argument: " + key);
  }
  if (!args.contains("project")) throw std::invalid_argument("mechanical needs an EDA project file");
  const Json design = designFrom(args.at("project"));
  if (!design.contains("board") || !design.at("board").is_object())
    throw std::invalid_argument("mechanical requires a board in the resolved EDA design");

  return mechanicalBoard(design.at("board"), args);
}

Json mechanicalBoard(const Json& board, const Json& args)
{
#ifndef SCADAGENT_OCCT_AVAILABLE
  (void)board;
  (void)args;
  return {{"available", false},
          {"valid", false},
          {"backend", "unavailable"},
          {"reason", "OpenCASCADE ModelingAlgorithms and DataExchange were not found at configure time"},
          {"violations", Json::array()}};
#else
  const double width = number(board.at("width"), "board.width");
  const double height = number(board.at("height"), "board.height");
  const double thickness = field(board, "thickness", 1.6);
  if (width <= 0 || height <= 0 || thickness <= 0)
    throw std::invalid_argument("board dimensions must be positive");
  const bool detailed = args.value("detailed", false);
  const Json empty = Json::array();
  const Json& mountingHoles = args.value("mountingHoles", empty);
  if (!mountingHoles.is_array() || mountingHoles.size() > 256)
    throw std::invalid_argument("mountingHoles must contain at most 256 entries");
  for (const auto& hole : mountingHoles)
    if (!hole.is_object() || !hole.contains("x") || !hole.contains("y") || !hole.contains("diameter") ||
        number(hole.at("diameter"), "mountingHoles.diameter") <= 0)
      throw std::invalid_argument("each mounting hole needs numeric x, y, and positive diameter");
  double offsetX = 0, offsetY = 0, offsetZ = 0;
  Json violations = Json::array();
  Json generated;
  if (args.contains("housing")) {
    generated = enclosure({{"board", board}, {"housing", args.at("housing")}});
    offsetX = generated.at("board_offset").at("x").get<double>();
    offsetY = generated.at("board_offset").at("y").get<double>();
    offsetZ = generated.at("board_offset").at("z").get<double>();
    for (const auto& item : generated.at("violations"))
      appendConflict(violations, "housing_constraint", item);
  }
  TopoDS_Compound assembly;
  const BRep_Builder builder;
  builder.MakeCompound(assembly);
  const TopoDS_Shape pcbBlock = box(offsetX, offsetY, offsetZ, width, height, thickness);
  TopoDS_Shape housingShell;
  if (args.contains("housing")) {
    const Json& dimensions = generated.at("constraint_preview").at("actual_outer");
    const double outerWidth = dimensions.at("width").get<double>();
    const double outerHeight = dimensions.at("height").get<double>();
    const double outerDepth = dimensions.at("depth").get<double>();
    const auto& house = args.at("housing");
    const double wall = field(house, "wall", 2.0);
    const double base = field(house, "base", 2.0);
    const double lid = field(house, "lid", 2.0);
    const double trayDepth = outerDepth - lid;
    if (outerWidth > 2 * wall && outerHeight > 2 * wall && trayDepth > base) {
      const auto outer = box(0, 0, 0, outerWidth, outerHeight, outerDepth);
      const auto cavity = box(wall, wall, base, outerWidth - 2 * wall, outerHeight - 2 * wall,
                              trayDepth - base + Precision::Confusion());
      BRepAlgoAPI_Cut shell(outer, cavity);
      shell.SetRunParallel(false);
      shell.Build();
      if (!shell.IsDone()) throw std::runtime_error("OCCT housing shell boolean failed");
      housingShell = shell.Shape();
      // The wall openings of the case. They belong to the tray, the lid above it stays whole.
      for (const auto& opening : generated.at("constraint_preview").value("openings", Json::array())) {
        const auto at = [&](const char *axis, std::size_t end) {
          return opening.at(axis).at(end).get<double>();
        };
        const double x = at("x", 0), y = at("y", 0), z = at("z", 0),
                     top = std::min(at("z", 1), trayDepth);
        if (at("x", 1) <= x || at("y", 1) <= y || top <= z) continue;
        BRepAlgoAPI_Cut cut(housingShell, box(x, y, z, at("x", 1) - x, at("y", 1) - y, top - z));
        cut.SetRunParallel(false);
        cut.Build();
        if (!cut.IsDone()) throw std::runtime_error("OCCT housing opening boolean failed");
        housingShell = cut.Shape();
      }
      builder.Add(assembly, housingShell);
    }
  }
  std::vector<PlacedBody> bodies;
  std::vector<mechanical_detail::Drill> drillList;
  bool custom = false;
  const auto checkHousing = [&](const PlacedBody& body) {
    if (!housingShell.IsNull() && anyOverlap(housingShell, body.solids))
      appendConflict(violations, "component_housing_interference", {{"item", body.name}});
  };
  const Json all = footprints(Json::object()).at("footprints");
  const Json& placements = board.value("placements", empty);
  if (!placements.is_array() || placements.size() > 512)
    throw std::invalid_argument("board.placements must contain at most 512 items");
  for (const auto& place : placements) {
    if (!place.is_object() || !place.contains("name") || !place.contains("footprint"))
      throw std::invalid_argument("placement needs name and footprint");
    const auto name = place.at("name").get<std::string>();
    const auto footprintId = place.at("footprint").get<std::string>();
    const bool own = place.contains("land"), bottom = onBottom(place);
    const auto fp =
      std::ranges::find_if(all, [&](const Json& item) { return item.at("id") == footprintId; });
    if (!own && fp == all.end()) throw std::invalid_argument("unknown footprint: " + footprintId);
    const double angle = field(place, "rotation", 0.0);
    if (angle < -360000 || angle > 360000)
      throw std::invalid_argument("placement rotation is out of range");
    const double x = number(place.at("x"), "placement.x") + offsetX;
    const double y = number(place.at("y"), "placement.y") + offsetY;
    const body::Pose at{.x = x, .y = y, .rotation = angle, .bottom = bottom};
    if (own) {
      const auto& land = place.at("land");
      if (!land.contains("height") && !land.contains("mesh"))
        throw std::invalid_argument("Set height in mm or a mesh on the library component of " + name +
                                    " before a mechanical check");
      custom = true;
      const auto part = mechanical_detail::customPart(place, at, offsetZ, thickness);
      drillList.insert(drillList.end(), part.drills.begin(), part.drills.end());
      builder.Add(assembly, part.shape);
      bodies.push_back(placedBody(name, part.shape, part.solids));
      bodies.back().keepout = part.keepout;
      checkHousing(bodies.back());
      continue;
    }
    if (bottom) {
      // Built at the origin on the board surface, then turned below the board.
      auto local = place;
      local["rotation"] = 0;
      const auto built = mechanical_detail::component(*fp, local, 0, 0, 0, detailed);
      for (auto drill : built.drills) {
        const Point centre = mechanical_detail::posed({drill.x, drill.y}, at);
        drill.x = centre[0];
        drill.y = centre[1];
        drillList.push_back(std::move(drill));
      }
      const auto shape = mechanical_detail::posed(built.shape, at, offsetZ, thickness);
      builder.Add(assembly, shape);
      bodies.push_back(placedBody(name, shape, {shape}));
      checkHousing(bodies.back());
      continue;
    }
    const auto built = mechanical_detail::component(*fp, place, x, y, offsetZ + thickness, detailed);
    const TopoDS_Shape& component = built.shape;
    const double hx = built.halfX;
    const double hy = built.halfY;
    drillList.insert(drillList.end(), built.drills.begin(), built.drills.end());
    builder.Add(assembly, component);
    bodies.push_back({.name = name,
                      .shape = component,
                      .x = x,
                      .y = y,
                      .halfX = hx,
                      .halfY = hy,
                      .bottom = offsetZ + thickness,
                      .top = built.top});
    if (intersects(pcbBlock, component))
      appendConflict(violations, "component_board_interference", {{"item", name}});
    if (!housingShell.IsNull() && intersects(housingShell, component))
      appendConflict(violations, "component_housing_interference", {{"item", name}});
  }
  for (std::size_t i = 0; i < bodies.size(); ++i)
    for (std::size_t j = i + 1; j < bodies.size(); ++j)
      if (boundsOverlap(bodies[i], bodies[j]) && bodiesIntersect(bodies[i], bodies[j]))
        appendConflict(violations, "component_interference",
                       {{"first", bodies[i].name}, {"second", bodies[j].name}});
  Json drills = Json::array();
  Json holeList = board.value("holes", empty);
  if (!holeList.is_array()) throw std::invalid_argument("board.holes must be an array");
  if (board.contains("vias")) {
    if (!board.at("vias").is_array() || board.at("vias").size() > 512)
      throw std::invalid_argument("board.vias must contain at most 512 items");
    for (const auto& via : board.at("vias")) {
      if (via.value("kind", "through") != "through" || via.value("fromLayer", 1) != 1 ||
          via.value("toLayer", board.value("layers", 2)) != board.value("layers", 2))
        throw std::invalid_argument("Use assembly or copper for depth-limited via drills");
      holeList.push_back(via);
    }
  }
  if (!holeList.is_array() || holeList.size() > 1024)
    throw std::invalid_argument("board drill keepouts must contain at most 1024 items");
  for (std::size_t i = 0; i < holeList.size(); ++i) {
    const auto& hole = holeList[i];
    // On vias diameter is the outer copper land. Only drill removes laminate.
    const double diameter = hole.contains("drill") ? number(hole.at("drill"), "hole.drill")
                                                   : number(hole.at("diameter"), "hole.diameter");
    if (diameter <= 0) throw std::invalid_argument("hole drill must be positive");
    const double x = number(hole.at("x"), "hole.x") + offsetX;
    const double y = number(hole.at("y"), "hole.y") + offsetY;
    drillList.push_back({.x = x,
                         .y = y,
                         .diameter = diameter,
                         .owner = hole.value("id", std::string("drill") + std::to_string(i))});
  }
  for (std::size_t i = 0; i < mountingHoles.size(); ++i) {
    const auto& hole = mountingHoles[i];
    const double x = number(hole.at("x"), "mountingHoles.x");
    const double y = number(hole.at("y"), "mountingHoles.y");
    const double diameter = number(hole.at("diameter"), "mountingHoles.diameter");
    if (x - diameter / 2 < 0 || y - diameter / 2 < 0 || x + diameter / 2 > width ||
        y + diameter / 2 > height)
      appendConflict(violations, "mounting_hole_outside_board",
                     {{"index", i}, {"x", x}, {"y", y}, {"diameter", diameter}});
    drillList.push_back({.x = x + offsetX, .y = y + offsetY, .diameter = diameter, .owner = "mounting"});
  }
  for (std::size_t i = 0; i < drillList.size(); ++i) {
    const auto& hole = drillList[i];
    const double x = hole.x;
    const double y = hole.y;
    const double diameter = hole.diameter;
    const auto drill = mechanical_detail::holeSolid(hole, offsetZ - 0.1, thickness + 0.2);
    drills.push_back({{"index", i},
                      {"x", x - offsetX},
                      {"y", y - offsetY},
                      {"diameter", diameter},
                      {"owner", hole.owner}});
    if (hole.length > 0)
      drills.back()["oblong"] = {{"length", hole.length}, {"rotation", hole.rotation}};
    const double reach = std::max(diameter, hole.length) / 2;
    for (const auto& body : bodies) {
      if (hole.owner.starts_with(body.name + ".pin") ||
          (custom && hole.owner.starts_with(body.name + ".hole")))
        continue;
      const double dx = std::max(std::abs(body.x - x) - body.halfX, 0.0);
      const double dy = std::max(std::abs(body.y - y) - body.halfY, 0.0);
      if (dx * dx + dy * dy > reach * reach + Precision::Confusion()) continue;
      bool hit = false;
      if (body.solids.empty())
        hit = body.bottom < offsetZ + thickness + 0.1 && intersects(drill, body.shape);
      else
        hit = anyOverlap(drill, body.solids) ||
              (!body.keepout.IsNull() && anyOverlap(drill, {body.keepout}));
      if (hit)
        appendConflict(violations, "drill_component_interference", {{"hole", i}, {"item", body.name}});
    }
  }
  const TopoDS_Shape pcb =
    mechanical_detail::drilledBoard(pcbBlock, drillList, offsetZ, thickness, custom);
  builder.Add(assembly, pcb);
  // Pins pass through their holes, so these parts are compared with the drilled board.
  for (const auto& body : bodies)
    if (std::ranges::any_of(body.solids, [&](const TopoDS_Shape& solid) {
          const auto box = boundsOf(solid);
          return box.CornerMin().Z() < offsetZ + thickness - 1e-5 &&
                 box.CornerMax().Z() > offsetZ + 1e-5 && commonVolume(solid, pcb) > 1e-6;
        }))
      appendConflict(violations, "component_board_interference", {{"item", body.name}});
  if (!housingShell.IsNull() && intersects(housingShell, pcb))
    appendConflict(violations, "board_housing_interference");
  const bool solidValid = BRepCheck_Analyzer(assembly, true).IsValid();
  Json result{{"available", true},
              {"backend", "OpenCASCADE BRep boolean"},
              {"tolerance_mm", Precision::Confusion()},
              {"valid", violations.empty() && solidValid},
              {"violations", violations},
              {"drills", drills},
              {"solid_valid", solidValid},
              {"components_checked", bodies.size()},
              {"detailed", detailed},
              {"geometry_scope",
               detailed ? "catalog footprint primitives and pad leads" : "footprint body envelopes"},
              {"geometry_note",
               "Nominal catalog-derived primitives; component internals and manufacturing tolerances "
               "are not modeled."}};
  if (custom) {
    result["geometry_scope"] =
      result.at("geometry_scope").get<std::string>() + ", custom footprint bodies and meshes";
    result["geometry_note"] =
      "Custom parts are nominal bodies generated from their pads and height, or their mesh; component "
      "internals and manufacturing tolerances are not modeled.";
  }
  if (args.value("stepRoundtrip", false)) {
    const Json stepped = exportAndRead(assembly);
    result["step"] = stepped.at("text");
    result["step_roundtrip"] = {{"imported_valid", stepped.at("imported")},
                                {"solid_count", stepped.at("solid_count")},
                                {"volume_mm3", stepped.at("volume_mm3")},
                                {"volume_error_mm3", stepped.at("volume_error_mm3")},
                                {"volume_tolerance_mm3", stepped.at("volume_tolerance_mm3")}};
    result["valid"] = result.at("valid").get<bool>() && stepped.at("imported").get<bool>();
  }
  return result;
#endif
}

}  // namespace scadagent::eda
