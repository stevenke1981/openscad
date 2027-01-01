#include "assembly.h"

#include "../eda/project.h"
#include "../mechanical/custom.h"
#include "../precision/detail.h"
#include "agent.h"
#include "mechanical/detail.h"
#include "footprints/body.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <iterator>
#include <map>
#include <numbers>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Builder.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Precision.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#endif

namespace scadagent::eda {
namespace {
constexpr std::size_t maxPlacements = 512;
constexpr std::size_t maxVias = 2048;
constexpr double boardDrillEpsilon = 1e-6;

double numeric(const Json& object, const char *key, double fallback = 0)
{
  if (!object.contains(key)) return fallback;
  if (!object.at(key).is_number()) throw std::invalid_argument(std::string(key) + " must be numeric");
  const double value = object.at(key).get<double>();
  if (!std::isfinite(value) || std::abs(value) > 1'000'000)
    throw std::invalid_argument(std::string(key) + " must be finite and within +/-1000000 mm");
  return value;
}

std::string_view compatiblePackage(const std::string& footprint)
{
  if (footprint == "TO_92") return "TO92_2N3904";
  if (footprint == "SOT23") return "SOT23_PMBT3904";
  if (footprint == "DIP_8") return "DIP8_LM358P";
  if (footprint == "CHIP_0805") return "CHIP0805_RC0805FR_07100KL";
  return {};
}

bool packageFits(const std::string& footprint, const std::string& packageId)
{
  return compatiblePackage(footprint) == packageId;
}

Json resolveDesign(const Json& projectFile)
{
  if (!projectFile.is_object())
    throw std::invalid_argument("project must be an EDA project file object");
  return project(Json{{"action", "inspect"}, {"project", projectFile}}).at("design");
}

#ifdef SCADAGENT_OCCT_AVAILABLE
struct Resolved {
  std::string id, name, footprint, packageId;
  double x = 0, y = 0, rotation = 0;
  bool bottom = false;
  precision_detail::PackageShape model;
  TopoDS_Shape shape;
  Json own;  // the placement with its own footprint, null for a catalog package
  bool overhang = false;
  std::vector<TopoDS_Shape> solids{};  // of a custom footprint, checked one by one
};

void add(TopoDS_Compound& compound, const TopoDS_Shape& shape)
{
  BRep_Builder().Add(compound, shape);
}

double commonVolume(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
  BRepAlgoAPI_Common common(a, b);
  common.SetRunParallel(false);
  common.Build();
  if (!common.IsDone()) throw std::runtime_error("OCCT common-volume calculation failed");
  GProp_GProps props;
  BRepGProp::VolumeProperties(common.Shape(), props);
  return std::abs(props.Mass());
}

TopoDS_Shape drilledBoard(double width, double height, double thickness,
                          const std::vector<std::array<double, 5>>& holes)
{
  const auto board = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), width, height, thickness).Shape();
  if (holes.empty()) return board;
  TopoDS_Compound cutters;
  BRep_Builder().MakeCompound(cutters);
  const double epsilon = Precision::Confusion() * 10;
  for (const auto& hole : holes)
    add(cutters,
        BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(hole[0], hole[1], hole[3] - epsilon), gp_Dir(0, 0, 1)),
                                 hole[2] / 2, hole[4] - hole[3] + 2 * epsilon)
          .Shape());
  BRepAlgoAPI_Cut cut(board, cutters);
  cut.SetRunParallel(false);
  cut.Build();
  if (!cut.IsDone()) throw std::runtime_error("OCCT board drill boolean failed");
  return cut.Shape();
}

Bnd_Box boundsOf(const TopoDS_Shape& shape)
{
  Bnd_Box result;
  BRepBndLib::Add(shape, result);
  return result;
}

// Common volume of two parts when one of them has a custom footprint, solid by solid.
double sharedVolume(const Resolved& a, const Resolved& b)
{
  const auto solids = [](const Resolved& item) {
    return item.solids.empty() ? std::vector<TopoDS_Shape>{item.shape} : item.solids;
  };
  double volume = 0;
  for (const auto& first : solids(a)) {
    const auto area = boundsOf(first);
    for (const auto& second : solids(b))
      if (!area.IsOut(boundsOf(second))) volume += commonVolume(first, second);
  }
  return volume;
}

bool broadPhaseOverlap(const Resolved& a, const Resolved& b)
{
  const auto half = [](const Resolved& item) {
    const double c = std::abs(std::cos(item.rotation * std::numbers::pi / 180.0));
    const double s = std::abs(std::sin(item.rotation * std::numbers::pi / 180.0));
    return std::pair{(item.model.envelopeX * c + item.model.envelopeY * s) / 2,
                     (item.model.envelopeX * s + item.model.envelopeY * c) / 2};
  };
  const auto [ax, ay] = half(a);
  const auto [bx, by] = half(b);
  return std::abs(a.x - b.x) < ax + bx && std::abs(a.y - b.y) < ay + by;
}
#endif
}  // namespace

Json assembly(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("assembly args must be an object");
  const std::string action = args.value("action", "inspect");
  if (action != "inspect" && action != "step")
    throw std::invalid_argument("assembly action must be inspect or step");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "action" && key != "project" && key != "packages" && key != "variant")
      throw std::invalid_argument("unsupported assembly argument: " + key);
  }
  if (!args.contains("project")) throw std::invalid_argument("assembly requires project");
  const std::string variant = args.value("variant", "nominal");
  if (variant != "minimum" && variant != "nominal" && variant != "maximum")
    throw std::invalid_argument("variant must be minimum, nominal or maximum");
  const Json design = resolveDesign(args.at("project"));
  if (!design.contains("board") || !design.at("board").is_object())
    throw std::invalid_argument("assembly project requires a board");
  const Json& board = design.at("board");
  const double width = numeric(board, "width"), height = numeric(board, "height");
  const double thickness = numeric(board, "thickness", 1.6);
  if (width <= 0 || height <= 0 || thickness <= 0)
    throw std::invalid_argument("board width, height and thickness must be positive");
  const Json placements = board.value("placements", Json::array());
  if (!placements.is_array() || placements.size() > maxPlacements)
    throw std::invalid_argument("board.placements must be an array with at most 512 entries");
  const Json supplied = args.value("packages", Json::object());
  if (!supplied.is_object())
    throw std::invalid_argument("packages must map placement id/name to packageId");

  std::map<std::string, std::string> partNames;
  if (design.contains("parts") && design.at("parts").is_array())
    for (const auto& part : design.at("parts"))
      if (part.contains("id") && part.contains("name") && part.at("id").is_string() &&
          part.at("name").is_string())
        partNames[part.at("id").get<std::string>()] = part.at("name").get<std::string>();
  // Parts with a library component bring their footprint, and their placement is laid out first.
  std::set<std::string> libraryParts;
  if (design.contains("parts") && design.at("parts").is_array())
    for (const auto& part : design.at("parts"))
      if (part.contains("component") && part.contains("id") && part.at("id").is_string())
        libraryParts.insert(part.at("id").get<std::string>());
  Json laidOut;
  std::set<std::string> acceptedKeys;
  Json violations = Json::array();
#ifdef SCADAGENT_OCCT_AVAILABLE
  std::vector<Resolved> resolved;
#endif
  Json placementResult = Json::array();
  for (std::size_t index = 0; index < placements.size(); ++index) {
    const auto& item = placements.at(index);
    const bool custom = item.is_object() && libraryParts.contains(item.value("part", ""));
    if (!custom &&
        (!item.is_object() || !item.contains("footprint") || !item.at("footprint").is_string()))
      throw std::invalid_argument("each board placement needs a string footprint");
    const std::string id = item.value("id", item.value("part", ""));
    const std::string part = item.value("part", "");
    const std::string name = item.value("name", partNames.contains(part) ? partNames.at(part) : id);
    const std::string key = id.empty() ? name : id;
    const Json side = item.value("side", Json("top"));
    if (side != "top" && side != "bottom")
      throw std::invalid_argument("side of " + name + " must be top or bottom");
    const bool bottom = side == "bottom";
    if (custom) {
      if (laidOut.is_null()) laidOut = inspect(design).at("assembly").at("placements");
      const Json& own = laidOut.at(index);
      const std::string footprint = own.at("footprint").get<std::string>();
      const Json& land = own.at("land");
      const bool mapped = supplied.contains(key) || supplied.contains(name);
      if (supplied.contains(key)) acceptedKeys.insert(key);
      if (supplied.contains(name)) acceptedKeys.insert(name);
      if (mapped) {
        violations.push_back({{"type", "package_footprint_mismatch"},
                              {"placement", name},
                              {"footprint", footprint},
                              {"packageId", supplied.at(supplied.contains(key) ? key : name)}});
        continue;
      }
      if (!land.contains("height") && !land.contains("mesh")) {
        violations.push_back(
          {{"type", "unsupported_footprint"}, {"placement", name}, {"footprint", footprint}});
        continue;
      }
      const double x = numeric(item, "x"), y = numeric(item, "y"), rotation = numeric(item, "rotation");
      placementResult.push_back({{"id", key},
                                 {"name", name},
                                 {"footprint", footprint},
                                 {"x", x},
                                 {"y", y},
                                 {"rotation", rotation}});
      if (bottom) placementResult.back()["side"] = "bottom";
#ifdef SCADAGENT_OCCT_AVAILABLE
      Resolved body;
      body.name = name;
      body.x = x;
      body.y = y;
      body.rotation = rotation;
      body.bottom = bottom;
      body.own = own;
      body.overhang = own.value("overhang", false);
      resolved.push_back(std::move(body));
#endif
      continue;
    }
    const std::string footprint = item.at("footprint").get<std::string>();
    const std::string defaultPackage(compatiblePackage(footprint));
    const bool hasIdMapping = supplied.contains(key);
    const bool hasNameMapping = supplied.contains(name);
    if (hasIdMapping && hasNameMapping && key != name && supplied.at(key) != supplied.at(name)) {
      acceptedKeys.insert(key);
      acceptedKeys.insert(name);
      violations.push_back({{"type", "ambiguous_package_mapping"},
                            {"placement", name},
                            {"placementId", key},
                            {"idPackageId", supplied.at(key)},
                            {"namePackageId", supplied.at(name)}});
      continue;
    }
    const Json selectedMapping = hasIdMapping     ? supplied.at(key)
                                 : hasNameMapping ? supplied.at(name)
                                                  : Json(defaultPackage);
    if (!selectedMapping.is_string())
      throw std::invalid_argument("package mapping values must be package ID strings");
    const std::string packageId = selectedMapping.get<std::string>();
    if (packageId.empty()) {
      violations.push_back(
        {{"type", "unsupported_footprint"}, {"placement", name}, {"footprint", footprint}});
      continue;
    }
    acceptedKeys.insert(key);
    if (hasNameMapping) acceptedKeys.insert(name);
    if (!packageFits(footprint, packageId)) {
      violations.push_back({{"type", "package_footprint_mismatch"},
                            {"placement", name},
                            {"footprint", footprint},
                            {"packageId", packageId}});
      continue;
    }
    const double x = numeric(item, "x"), y = numeric(item, "y"), rotation = numeric(item, "rotation");
    placementResult.push_back({{"id", key},
                               {"name", name},
                               {"footprint", footprint},
                               {"packageId", packageId},
                               {"x", x},
                               {"y", y},
                               {"rotation", rotation}});
    if (bottom) placementResult.back()["side"] = "bottom";
#ifdef SCADAGENT_OCCT_AVAILABLE
    Resolved body;
    body.id = key;
    body.name = name;
    body.footprint = footprint;
    body.packageId = packageId;
    body.x = x;
    body.y = y;
    body.rotation = rotation;
    body.bottom = bottom;
    resolved.push_back(std::move(body));
#endif
  }
  for (const auto& [key, value] : supplied.items()) {
    (void)value;
    if (!acceptedKeys.contains(key))
      violations.push_back({{"type", "unknown_package_mapping"}, {"placement", key}});
  }
  Json result{{"available", true},
              {"backendAvailable", false},
              {"action", action},
              {"variant", variant},
              {"board", {{"width", width}, {"height", height}, {"thickness", thickness}}},
              {"placements", placementResult},
              {"conflicts", Json::array()},
              {"violations", violations},
              {"modelLimits", Json::array({"Board substrate and drill/via bores are modeled; copper "
                                           "traces and planes are excluded from B-Rep solids."})}};
#ifndef SCADAGENT_OCCT_AVAILABLE
  if (action == "step")
    return {
      {"available", false},
      {"valid", false},
      {"backend", "unavailable"},
      {"reason", "OpenCASCADE ModelingAlgorithms and DataExchange were not found at configure time"},
      {"violations", violations}};
  result["available"] = false;
  result["valid"] = false;
  result["mappingValid"] = violations.empty();
  result["checksPerformed"] = false;
  return result;
#else
  result["backendAvailable"] = true;
  result["mappingValid"] = violations.empty();
  result["checksPerformed"] = false;
  if (!violations.empty()) {
    result["valid"] = false;
    return result;
  }
  std::vector<std::array<double, 5>> holes;
  std::vector<mechanical_detail::Drill> ownDrills;
  for (auto& item : resolved) {
    const body::Pose pose{.x = item.x, .y = item.y, .rotation = item.rotation, .bottom = item.bottom};
    if (!item.own.is_null()) {
      auto part = mechanical_detail::customPart(item.own, pose, 0, thickness);
      item.shape = std::move(part.shape);
      item.solids = std::move(part.solids);
      std::ranges::move(part.drills, std::back_inserter(ownDrills));
      double x1, y1, z1, x2, y2, z2;
      boundsOf(item.shape).Get(x1, y1, z1, x2, y2, z2);
      if (!item.overhang && (x1 < -1e-5 || y1 < -1e-5 || x2 > width + 1e-5 || y2 > height + 1e-5))
        violations.push_back(
          {{"type", "component_outside_board"}, {"placement", item.name}, {"bounds", {x1, y1, x2, y2}}});
      continue;
    }
    item.model = precision_detail::buildPackage(item.packageId, variant);
    item.shape = item.bottom
                   ? mechanical_detail::posed(item.model.shape, pose, 0, thickness)
                   : precision_detail::place(item.model.shape, item.x, item.y, thickness, item.rotation);
    const double c = std::abs(std::cos(item.rotation * std::numbers::pi / 180.0));
    const double s = std::abs(std::sin(item.rotation * std::numbers::pi / 180.0));
    const double halfX = (item.model.envelopeX * c + item.model.envelopeY * s) / 2;
    const double halfY = (item.model.envelopeX * s + item.model.envelopeY * c) / 2;
    if (item.x - halfX < 0 || item.y - halfY < 0 || item.x + halfX > width || item.y + halfY > height)
      violations.push_back(
        {{"type", "component_outside_board"},
         {"placement", item.name},
         {"bounds", {item.x - halfX, item.y - halfY, item.x + halfX, item.y + halfY}}});
    const double radians = item.rotation * std::numbers::pi / 180.0;
    if (item.model.holeDiameter > 0)
      for (const auto& [px, py] : item.model.pins) {
        // A part on the bottom is mirrored before it turns.
        const double lx = item.bottom ? -px : px;
        holes.push_back({item.x + lx * std::cos(radians) - py * std::sin(radians),
                         item.y + lx * std::sin(radians) + py * std::cos(radians),
                         item.model.holeDiameter, -boardDrillEpsilon, thickness + boardDrillEpsilon});
      }
  }
  const Json vias = board.value("vias", Json::array());
  if (!vias.is_array() || vias.size() > maxVias)
    throw std::invalid_argument("board.vias must be an array with at most 2048 entries");
  for (const auto& via : vias) {
    if (!via.is_object()) throw std::invalid_argument("each via must be an object");
    const double drill = numeric(via, "drill");
    if (drill <= 0) throw std::invalid_argument("via drill must be positive");
    const int layerCount = board.value("layers", 2);
    const int from = via.value("fromLayer", 1);
    const int to = via.value("toLayer", layerCount);
    const auto z = [&](int layer) {
      if (layer <= 1) return thickness;
      if (layer >= layerCount) return 0.0;
      return thickness * static_cast<double>(layerCount - layer) / static_cast<double>(layerCount - 1);
    };
    holes.push_back({numeric(via, "x"), numeric(via, "y"), drill, z(to), z(from)});
  }
  for (const auto& hole : holes)
    if (hole[0] - hole[2] / 2 < 0 || hole[1] - hole[2] / 2 < 0 || hole[0] + hole[2] / 2 > width ||
        hole[1] + hole[2] / 2 > height)
      violations.push_back(
        {{"type", "drill_outside_board"}, {"x", hole[0]}, {"y", hole[1]}, {"diameter", hole[2]}});
  for (const auto& drill : ownDrills) {
    // A slot reaches half its straight part further along its axis.
    const double half = std::max(drill.length - drill.diameter, 0.0) / 2,
                 angle = drill.rotation * std::numbers::pi / 180.0;
    const double reachX = std::abs(std::cos(angle)) * half + drill.diameter / 2,
                 reachY = std::abs(std::sin(angle)) * half + drill.diameter / 2;
    if (drill.x - reachX < 0 || drill.y - reachY < 0 || drill.x + reachX > width ||
        drill.y + reachY > height)
      violations.push_back(
        {{"type", "drill_outside_board"}, {"x", drill.x}, {"y", drill.y}, {"diameter", drill.diameter}});
  }
  if (!violations.empty()) {
    result["valid"] = false;
    result["violations"] = violations;
    return result;
  }
  auto drilled = drilledBoard(width, height, thickness, holes);
  // Holes of custom footprints may overlap each other.
  if (!ownDrills.empty())
    drilled = mechanical_detail::drilledBoard(drilled, ownDrills, 0, thickness, true);
  Json conflicts = Json::array();
  const double volumeTolerance =
    Precision::Confusion() * Precision::Confusion() * Precision::Confusion();
  // Turned solids that only touch can share a sliver. For custom ones it counts from 0.000001 mm3 on.
  constexpr double sliver = 1e-6;
  for (const auto& item : resolved) {
    double volume = 0;
    if (item.own.is_null()) volume = commonVolume(drilled, item.shape);
    else
      for (const auto& solid : item.solids) volume += commonVolume(drilled, solid);
    if (volume > (item.own.is_null() ? volumeTolerance : sliver))
      conflicts.push_back({{"type", "board_component_interference"},
                           {"placement", item.name},
                           {"commonVolumeMm3", volume}});
  }
  for (std::size_t i = 0; i < resolved.size(); ++i)
    for (std::size_t j = i + 1; j < resolved.size(); ++j) {
      const bool custom = !resolved[i].own.is_null() || !resolved[j].own.is_null();
      if (!custom && !broadPhaseOverlap(resolved[i], resolved[j])) continue;
      const double volume = custom ? sharedVolume(resolved[i], resolved[j])
                                   : commonVolume(resolved[i].shape, resolved[j].shape);
      if (volume > (custom ? sliver : volumeTolerance))
        conflicts.push_back({{"type", "component_interference"},
                             {"first", resolved[i].name},
                             {"second", resolved[j].name},
                             {"commonVolumeMm3", volume}});
    }
  TopoDS_Compound model;
  BRep_Builder().MakeCompound(model);
  add(model, drilled);
  for (const auto& item : resolved) add(model, item.shape);
  const bool shapeValid = BRepCheck_Analyzer(model, true).IsValid();
  result["conflicts"] = conflicts;
  result["drills"] = holes.size() + ownDrills.size();
  if (std::ranges::any_of(resolved, [](const Resolved& item) { return !item.own.is_null(); }))
    result["modelLimits"].push_back(
      "Custom footprint bodies are made from their height or mesh, not from vendor models.");
  result["shapeValid"] = shapeValid;
  result["valid"] = conflicts.empty() && shapeValid;
  result["mappingValid"] = true;
  result["checksPerformed"] = true;
  if (!result.at("valid").get<bool>()) return result;
  if (action == "step") {
    Json roundtrip = precision_detail::exportStep(model);
    const bool imported = roundtrip.at("imported").get<bool>();
    const std::string stepText = imported ? roundtrip.at("text").get<std::string>() : std::string{};
    roundtrip.erase("text");
    result["stepRoundtrip"] = roundtrip;
    result["valid"] = imported;
    if (imported) result["step"] = stepText;
  }
  return result;
#endif
}
}  // namespace scadagent::eda
