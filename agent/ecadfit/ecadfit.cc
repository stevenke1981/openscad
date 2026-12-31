#include "agent.h"
#include "ecadfit.h"

#include "../finish/finish.h"
#include "../precision/detail.h"
#include "../streams.h"

#include <cmath>
#include <cstddef>
#include <iostream>
#include <mutex>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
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
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>
#endif

namespace scadagent::eda {
namespace {
constexpr std::size_t maxParts = 512;
constexpr std::size_t maxPartStepBytes = 16uz * 1024u * 1024u;
constexpr std::size_t maxBoardStepBytes = 32uz * 1024u * 1024u;

double number(const Json& value, const std::string& label, double minimum, double maximum)
{
  if (!value.is_number()) throw std::invalid_argument(label + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || result < minimum || result > maximum)
    throw std::invalid_argument(label + " is outside its permitted range");
  return result;
}

std::string partId(const Json& part)
{
  if (!part.is_object() || !part.contains("id") || !part.at("id").is_string() ||
      part.at("id").get_ref<const std::string&>().empty())
    throw std::invalid_argument("each part requires a non-empty id");
  return part.at("id").get<std::string>();
}

void checkArgs(const Json& args, const std::string& action)
{
  if (!args.is_object()) throw std::invalid_argument("ecadfit args must be an object");
  if (action != "inspect" && action != "step")
    throw std::invalid_argument("ecadfit action must be inspect or step");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "action" && key != "project" && key != "layers" && key != "parts" && key != "mask" &&
        key != "silk" && key != "zones" && key != "pours" && key != "housingStep" &&
        key != "housingTransform")
      throw std::invalid_argument("unsupported ecadfit field: " + key);
  }
  if (!args.contains("project") || !args.contains("layers") || !args.contains("parts"))
    throw std::invalid_argument("ecadfit requires project, layers and parts");
  if (!args.at("parts").is_array() || args.at("parts").size() > maxParts)
    throw std::invalid_argument("parts must be an array with at most 512 entries");
  std::set<std::string> ids;
  for (const auto& part : args.at("parts")) {
    const auto id = partId(part);
    if (!ids.insert(id).second) throw std::invalid_argument("part ids must be unique");
    if (part.contains("step") == part.contains("box"))
      throw std::invalid_argument("part " + id + " must provide exactly one of step or box");
    for (const auto& [key, value] : part.items()) {
      (void)value;
      if (key != "id" && key != "step" && key != "box" && key != "transform")
        throw std::invalid_argument(
          std::string("unsupported field in part ").append(id).append(": ").append(key));
    }
    if (part.contains("step") &&
        (!part.at("step").is_string() || part.at("step").get_ref<const std::string&>().empty() ||
         part.at("step").get_ref<const std::string&>().size() > maxPartStepBytes))
      throw std::invalid_argument("part step must be inline text up to 16 MiB");
    if (part.contains("box")) {
      const auto& size = part.at("box");
      if (!size.is_array() || size.size() != 3)
        throw std::invalid_argument("part.box must be [x,y,z] mm");
      for (std::size_t i = 0; i < 3; ++i) (void)number(size.at(i), "box dimension", 1e-6, 1000);
    }
    if (part.contains("transform")) {
      if (!part.at("transform").is_object())
        throw std::invalid_argument("part transform must be an object");
      for (const auto& [key, value] : part.at("transform").items()) {
        if (key == "x" || key == "y" || key == "z")
          (void)number(value, "transform coordinate", -1'000'000, 1'000'000);
        else if (key == "rotationX" || key == "rotationY" || key == "rotationZ")
          (void)number(value, "transform rotation", -36000, 36000);
        else throw std::invalid_argument("unsupported part transform field: " + key);
      }
    }
  }
}

#ifdef SCADAGENT_OCCT_AVAILABLE
struct Bounds {
  double x1, y1, z1, x2, y2, z2;
  Json json() const
  {
    return {{"min", {x1, y1, z1}}, {"max", {x2, y2, z2}}, {"size", {x2 - x1, y2 - y1, z2 - z1}}};
  }
};

struct Body {
  std::string id, source;
  TopoDS_Shape shape;
  std::size_t solidCount;
  double volume;
  Bounds bounds;
};

void add(TopoDS_Compound& compound, const TopoDS_Shape& shape)
{
  BRep_Builder().Add(compound, shape);
}

Bounds boundsOf(const TopoDS_Shape& shape)
{
  Bnd_Box box;
  BRepBndLib::Add(shape, box);
  if (box.IsVoid() || box.IsWhole()) throw std::invalid_argument("part geometry has invalid bounds");
  Bounds result{};
  box.Get(result.x1, result.y1, result.z1, result.x2, result.y2, result.z2);
  for (const double v : {result.x1, result.y1, result.z1, result.x2, result.y2, result.z2})
    if (!std::isfinite(v) || std::abs(v) > 1'000'000)
      throw std::invalid_argument("part bounds exceed +/-1000000 mm");
  if (result.x2 <= result.x1 || result.y2 <= result.y1 || result.z2 <= result.z1)
    throw std::invalid_argument("part bounds must have positive dimensions");
  return result;
}

TopoDS_Shape readStep(const std::string& text, std::size_t byteLimit, std::size_t& solidCount)
{
  if (text.empty() || text.size() > byteLimit)
    throw std::invalid_argument("STEP text size is outside its permitted range");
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
  } const restore{.out = oldOut, .err = oldErr};
  STEPControl_Reader reader;
  if (reader.ReadStream("ecadfit.step", input) != IFSelect_RetDone || reader.TransferRoots() <= 0)
    throw std::invalid_argument("STEP input could not be imported");
  const TopoDS_Shape shape = reader.OneShape();
  solidCount = 0;
  for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) ++solidCount;
  if (shape.IsNull() || solidCount == 0 || !BRepCheck_Analyzer(shape, true).IsValid())
    throw std::invalid_argument("STEP input must contain valid solid geometry");
  return shape;
}

TopoDS_Shape applyTransform(const TopoDS_Shape& shape, const Json& transform)
{
  if (!transform.is_object()) throw std::invalid_argument("part transform must be an object");
  for (const auto& [key, value] : transform.items()) {
    (void)value;
    if (key != "x" && key != "y" && key != "z" && key != "rotationX" && key != "rotationY" &&
        key != "rotationZ")
      throw std::invalid_argument("unsupported part transform field: " + key);
  }
  const auto get = [&](const char *key, double low, double high) {
    return transform.contains(key)
             ? number(transform.at(key), std::string("transform.") + key, low, high)
             : 0.0;
  };
  gp_Trsf rotation, step;
  const double rx = get("rotationX", -36000, 36000), ry = get("rotationY", -36000, 36000),
               rz = get("rotationZ", -36000, 36000);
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
  rotation.SetTranslationPart(gp_Vec(get("x", -1'000'000, 1'000'000), get("y", -1'000'000, 1'000'000),
                                     get("z", -1'000'000, 1'000'000)));
  const TopoDS_Shape placed = BRepBuilderAPI_Transform(shape, rotation, true).Shape();
  if (placed.IsNull() || !BRepCheck_Analyzer(placed, true).IsValid())
    throw std::invalid_argument("transformed part is not valid");
  return placed;
}

Body makeBody(const Json& part)
{
  const std::string id = partId(part);
  if (part.contains("step") == part.contains("box"))
    throw std::invalid_argument("part " + id + " must provide exactly one of step or box");
  for (const auto& [key, value] : part.items()) {
    (void)value;
    if (key != "id" && key != "step" && key != "box" && key != "transform")
      throw std::invalid_argument(
        std::string("unsupported field in part ").append(id).append(": ").append(key));
  }
  TopoDS_Shape local;
  std::size_t solids = 0;
  std::string source;
  if (part.contains("step")) {
    if (!part.at("step").is_string()) throw std::invalid_argument("part.step must be inline text");
    local = readStep(part.at("step").get<std::string>(), maxPartStepBytes, solids);
    source = "step";
  } else {
    const Json& size = part.at("box");
    if (!size.is_array() || size.size() != 3) throw std::invalid_argument("part.box must be [x,y,z] mm");
    const double x = number(size.at(0), "box.x", 1e-6, 1000);
    const double y = number(size.at(1), "box.y", 1e-6, 1000);
    const double z = number(size.at(2), "box.z", 1e-6, 1000);
    local = BRepPrimAPI_MakeBox(gp_Pnt(-x / 2, -y / 2, -z / 2), x, y, z).Shape();
    source = "box";
  }
  const auto shape = applyTransform(local, part.value("transform", Json::object()));
  double volume = 0;
  solids = 0;
  for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
    ++solids;
    GProp_GProps props;
    BRepGProp::VolumeProperties(it.Current(), props);
    volume += std::abs(props.Mass());
  }
  if (solids == 0 || volume <= Precision::Confusion() * Precision::Confusion() * Precision::Confusion())
    throw std::invalid_argument("part " + id + " has no positive solid volume");
  return {.id = id,
          .source = source,
          .shape = shape,
          .solidCount = solids,
          .volume = volume,
          .bounds = boundsOf(shape)};
}

bool disjoint(const Bounds& a, const Bounds& b)
{
  return a.x2 <= b.x1 || b.x2 <= a.x1 || a.y2 <= b.y1 || b.y2 <= a.y1 || a.z2 <= b.z1 || b.z2 <= a.z1;
}

double commonVolume(const TopoDS_Shape& first, const TopoDS_Shape& second)
{
  double volume = 0;
  for (TopExp_Explorer a(first, TopAbs_SOLID); a.More(); a.Next()) {
    const Bounds aBounds = boundsOf(a.Current());
    for (TopExp_Explorer b(second, TopAbs_SOLID); b.More(); b.Next()) {
      if (disjoint(aBounds, boundsOf(b.Current()))) continue;
      BRepAlgoAPI_Common common(a.Current(), b.Current());
      common.SetRunParallel(false);
      common.Build();
      if (!common.IsDone()) throw std::runtime_error("OCCT common-volume operation failed");
      GProp_GProps props;
      BRepGProp::VolumeProperties(common.Shape(), props);
      volume += std::abs(props.Mass());
    }
  }
  return volume;
}

double shapeVolume(const TopoDS_Shape& shape)
{
  double volume = 0;
  for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(it.Current(), props);
    volume += std::abs(props.Mass());
  }
  return volume;
}

Json report(const Body& body)
{
  return {{"id", body.id},
          {"source", body.source},
          {"solidCount", body.solidCount},
          {"volumeMm3", body.volume},
          {"boundsMm", body.bounds.json()}};
}
#endif
}  // namespace

Json ecadfit(const Json& args)
{
  const std::string action = args.is_object() ? args.value("action", "inspect") : "";
  checkArgs(args, action);
  Json finishArgs = args;
  finishArgs.erase("parts");
  finishArgs["action"] = "step";
  const Json finished = finish(finishArgs);
  Json result{{"action", action},
              {"backendAvailable", finished.value("backendAvailable", false)},
              {"checksPerformed", false},
              {"shapeValid", false},
              {"valid", false},
              {"parts", Json::array()},
              {"interferences", Json::array()},
              {"partCount", args.at("parts").size()}};
  if (!finished.value("backendAvailable", false)) {
    result["reason"] = finished.value("reason", "OCCT finish backend unavailable");
    return result;
  }
  if (!finished.value("valid", false) || !finished.contains("step")) {
    result["checksPerformed"] = true;
    result["reason"] = "finished board is invalid";
    result["finish"] = finished;
    return result;
  }
#ifndef SCADAGENT_OCCT_AVAILABLE
  return result;
#else
  std::set<std::string> ids;
  std::vector<Body> parts;
  for (const auto& part : args.at("parts")) {
    const std::string id = partId(part);
    if (!ids.insert(id).second) throw std::invalid_argument("part ids must be unique");
    parts.push_back(makeBody(part));
  }
  std::size_t boardSolids = 0;
  const TopoDS_Shape boardShape =
    readStep(finished.at("step").get<std::string>(), maxBoardStepBytes, boardSolids);
  const Bounds boardBounds = boundsOf(boardShape);
  Json conflicts = Json::array();
  const double volumeTolerance =
    Precision::Confusion() * Precision::Confusion() * Precision::Confusion();
  for (const auto& part : parts) {
    const double overlap = commonVolume(boardShape, part.shape);
    if (overlap > volumeTolerance)
      conflicts.push_back(
        {{"first", "finished_board"}, {"second", part.id}, {"commonVolumeMm3", overlap}});
  }
  for (std::size_t i = 0; i < parts.size(); ++i)
    for (std::size_t j = i + 1; j < parts.size(); ++j) {
      const double overlap = commonVolume(parts[i].shape, parts[j].shape);
      if (overlap > volumeTolerance)
        conflicts.push_back(
          {{"first", parts[i].id}, {"second", parts[j].id}, {"commonVolumeMm3", overlap}});
    }
  TopoDS_Compound assembly;
  BRep_Builder().MakeCompound(assembly);
  add(assembly, boardShape);
  for (const auto& part : parts) add(assembly, part.shape);
  const bool shapeValid = BRepCheck_Analyzer(assembly, true).IsValid();
  const bool valid = conflicts.empty() && shapeValid;
  Json partReports = Json::array();
  for (const auto& part : parts) partReports.push_back(report(part));
  result["checksPerformed"] = true;
  result["shapeValid"] = shapeValid;
  result["valid"] = valid;
  result["boardSolidCount"] = boardSolids;
  result["boardVolumeMm3"] = shapeVolume(boardShape);
  result["boardBoundsMm"] = boardBounds.json();
  result["parts"] = std::move(partReports);
  result["interferences"] = conflicts;
  result["finishSummary"] = {{"layers", finished.value("layers", Json::array())},
                             {"maskOpeningCount", finished.value("maskOpeningCount", 0)},
                             {"silkStrokeCount", finished.value("silkStrokeCount", 0)},
                             {"thermalReliefCount", finished.value("thermalReliefCount", 0)}};
  result["modelLimits"] =
    Json::array({"Board geometry is the finished stackup STEP. Parts are supplied STEP solids or "
                 "centered box proxies. OCCT computes the exact common volume for the supplied B-Reps; "
                 "this does not establish vendor or manufacturing accuracy."});
  if (valid && action == "step") {
    const Json roundtrip = precision_detail::exportStep(assembly);
    result["stepRoundtrip"] = roundtrip;
    result["stepRoundtrip"].erase("text");
    if (roundtrip.value("imported", false)) result["step"] = roundtrip.at("text");
    else result["valid"] = false;
  }
  return result;
#endif
}
}  // namespace scadagent::eda
