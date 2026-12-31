#include "agent.h"
#include "motion.h"

#include "../finish/finish.h"
#include "../precision/detail.h"
#include "../streams.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <iostream>
#include <limits>
#include <mutex>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Tool.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Precision.hxx>
#include <STEPControl_Reader.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS.hxx>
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
constexpr std::size_t maxParts = 96;
constexpr std::size_t maxFrames = 32;
constexpr std::size_t maxSubdivisions = 16;
constexpr std::size_t maxStepBytes = 16uz * 1024u * 1024u;
constexpr std::size_t maxPosePairChecks = 4096;

double number(const Json& value, const std::string& label, double low, double high)
{
  if (!value.is_number()) throw std::invalid_argument(label + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || result < low || result > high)
    throw std::invalid_argument(label + " is outside its permitted range");
  return result;
}

std::string idOf(const Json& object, const char *key)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_string() ||
      object.at(key).get_ref<const std::string&>().empty())
    throw std::invalid_argument(std::string("expected non-empty string ") + key);
  return object.at(key).get<std::string>();
}

struct Pose {
  double x = 0, y = 0, z = 0, rx = 0, ry = 0, rz = 0;
};

Pose poseOf(const Json& value)
{
  if (!value.is_object()) throw std::invalid_argument("motion transform must be an object");
  for (const auto& [key, field] : value.items()) {
    (void)field;
    if (key != "x" && key != "y" && key != "z" && key != "rotationX" && key != "rotationY" &&
        key != "rotationZ")
      throw std::invalid_argument("unsupported motion transform field: " + key);
  }
  const auto get = [&](const char *key, double low, double high) {
    return value.contains(key) ? number(value.at(key), std::string("transform.") + key, low, high) : 0.0;
  };
  return {.x = get("x", -1'000'000, 1'000'000),
          .y = get("y", -1'000'000, 1'000'000),
          .z = get("z", -1'000'000, 1'000'000),
          .rx = get("rotationX", -36000, 36000),
          .ry = get("rotationY", -36000, 36000),
          .rz = get("rotationZ", -36000, 36000)};
}

Json jsonPose(const Pose& p)
{
  return {{"x", p.x},          {"y", p.y},          {"z", p.z},
          {"rotationX", p.rx}, {"rotationY", p.ry}, {"rotationZ", p.rz}};
}

Pose interpolate(const Pose& a, const Pose& b, double t)
{
  return {.x = a.x + (b.x - a.x) * t,
          .y = a.y + (b.y - a.y) * t,
          .z = a.z + (b.z - a.z) * t,
          .rx = a.rx + (b.rx - a.rx) * t,
          .ry = a.ry + (b.ry - a.ry) * t,
          .rz = a.rz + (b.rz - a.rz) * t};
}

void validateParts(const Json& parts)
{
  if (!parts.is_array() || parts.empty() || parts.size() > maxParts)
    throw std::invalid_argument("parts must contain 1..96 entries");
  std::set<std::string> ids;
  for (const auto& part : parts) {
    const std::string id = idOf(part, "id");
    if (!ids.insert(id).second) throw std::invalid_argument("part ids must be unique");
    if (part.contains("step") == part.contains("box"))
      throw std::invalid_argument("part " + id + " must supply exactly one of step or box");
    for (const auto& [key, field] : part.items()) {
      (void)field;
      if (key != "id" && key != "step" && key != "box" && key != "transform")
        throw std::invalid_argument("unsupported part field: " + key);
    }
    if (part.contains("step") &&
        (!part.at("step").is_string() || part.at("step").get_ref<const std::string&>().empty() ||
         part.at("step").get_ref<const std::string&>().size() > maxStepBytes))
      throw std::invalid_argument("part STEP must contain 1 byte to 16 MiB inline text");
    if (part.contains("box")) {
      const auto& box = part.at("box");
      if (!box.is_array() || box.size() != 3) throw std::invalid_argument("part box must be [x,y,z] mm");
      for (const auto& d : box) (void)number(d, "box dimension", 1e-6, 1000);
    }
    if (part.contains("transform")) (void)poseOf(part.at("transform"));
  }
}

void checkArgs(const Json& args, const std::string& action)
{
  if (!args.is_object()) throw std::invalid_argument("motion args must be an object");
  if (action != "inspect" && action != "step")
    throw std::invalid_argument("motion action must be inspect or step");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "action" && key != "project" && key != "layers" && key != "mask" && key != "silk" &&
        key != "zones" && key != "pours" && key != "housingStep" && key != "housingTransform" &&
        key != "parts" && key != "motion")
      throw std::invalid_argument("unsupported motion argument: " + key);
  }
  if (!args.contains("project") || !args.contains("layers") || !args.contains("parts") ||
      !args.contains("motion"))
    throw std::invalid_argument("motion requires project, layers, parts and motion");
  validateParts(args.at("parts"));
  const auto& request = args.at("motion");
  if (!request.is_object()) throw std::invalid_argument("motion must be an object");
  for (const auto& [key, value] : request.items()) {
    (void)value;
    if (key != "partId" && key != "samples" && key != "subdivisions" && key != "toleranceMm")
      throw std::invalid_argument("unsupported motion field: " + key);
  }
  const std::string partId = idOf(request, "partId");
  bool found = false;
  for (const auto& part : args.at("parts")) found = found || part.at("id") == partId;
  if (!found) throw std::invalid_argument("motion.partId must identify an entry in parts");
  const auto& samples = request.at("samples");
  if (!samples.is_array() || samples.size() < 1 || samples.size() > maxFrames)
    throw std::invalid_argument("motion.samples must contain 1..32 keyframes");
  std::set<std::string> sampleIds;
  for (const auto& sample : samples) {
    const auto sampleId = idOf(sample, "id");
    if (!sampleIds.insert(sampleId).second)
      throw std::invalid_argument("motion sample ids must be unique");
    if (!sample.contains("transform"))
      throw std::invalid_argument("each motion sample requires transform");
    (void)poseOf(sample.at("transform"));
  }
  if (request.contains("subdivisions")) {
    const auto& n = request.at("subdivisions");
    if (!n.is_number_integer() || n < 1 || n > maxSubdivisions)
      throw std::invalid_argument("motion.subdivisions must be an integer from 1 to 16");
  }
  if (request.contains("toleranceMm"))
    (void)number(request.at("toleranceMm"), "motion.toleranceMm", 0, 1000);
  const std::size_t sampleCount =
    1 + (samples.size() - 1) * request.value("subdivisions", std::size_t{4});
  if (sampleCount > maxPosePairChecks / args.at("parts").size())
    throw std::invalid_argument("motion sample and part count exceed the 4096 pose-pair budget");
}

#ifdef SCADAGENT_OCCT_AVAILABLE
struct Body {
  std::string id;
  TopoDS_Shape local;
  Pose nominal;
};

struct Bounds {
  double x1, y1, z1, x2, y2, z2;
};

void add(TopoDS_Compound& compound, const TopoDS_Shape& shape)
{
  BRep_Builder().Add(compound, shape);
}

TopoDS_Shape readStep(const std::string& text, std::size_t maxBytes, std::size_t& solids)
{
  if (text.empty() || text.size() > maxBytes)
    throw std::invalid_argument("STEP input exceeds size bounds");
  std::istringstream input(text);
  const std::scoped_lock guard(streamMutex);
  std::stringbuf sink;
  auto *oldOut = std::cout.rdbuf(&sink);
  auto *oldErr = std::cerr.rdbuf(&sink);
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
  if (reader.ReadStream("motion.step", input) != IFSelect_RetDone || reader.TransferRoots() <= 0)
    throw std::invalid_argument("cannot import motion STEP geometry");
  const TopoDS_Shape shape = reader.OneShape();
  solids = 0;
  for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) ++solids;
  if (shape.IsNull() || solids == 0 || !BRepCheck_Analyzer(shape, true).IsValid())
    throw std::invalid_argument("motion STEP must contain valid solids");
  return shape;
}

TopoDS_Shape placed(const TopoDS_Shape& shape, const Pose& pose)
{
  gp_Trsf rotation, step;
  if (pose.rx != 0) {
    step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0)), pose.rx * std::numbers::pi / 180);
    rotation.Multiply(step);
  }
  if (pose.ry != 0) {
    step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0)), pose.ry * std::numbers::pi / 180);
    rotation.Multiply(step);
  }
  if (pose.rz != 0) {
    step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), pose.rz * std::numbers::pi / 180);
    rotation.Multiply(step);
  }
  rotation.SetTranslationPart(gp_Vec(pose.x, pose.y, pose.z));
  const auto result = BRepBuilderAPI_Transform(shape, rotation, true).Shape();
  if (result.IsNull() || !BRepCheck_Analyzer(result, true).IsValid())
    throw std::invalid_argument("motion transform produced invalid B-Rep");
  return result;
}

Body makeBody(const Json& part)
{
  std::size_t solidCount = 0;
  TopoDS_Shape local;
  if (part.contains("step"))
    local = readStep(part.at("step").get<std::string>(), maxStepBytes, solidCount);
  else {
    const auto& b = part.at("box");
    const double x = b.at(0).get<double>(), y = b.at(1).get<double>(), z = b.at(2).get<double>();
    local = BRepPrimAPI_MakeBox(gp_Pnt(-x / 2, -y / 2, -z / 2), x, y, z).Shape();
  }
  return {.id = part.at("id").get<std::string>(),
          .local = local,
          .nominal = part.contains("transform") ? poseOf(part.at("transform")) : Pose{}};
}

Bounds boundsOf(const TopoDS_Shape& shape)
{
  Bnd_Box box;
  BRepBndLib::Add(shape, box);
  if (box.IsVoid() || box.IsWhole()) throw std::runtime_error("motion shape has invalid bounds");
  Bounds b{};
  box.Get(b.x1, b.y1, b.z1, b.x2, b.y2, b.z2);
  return b;
}

bool disjoint(const Bounds& a, const Bounds& b)
{
  return a.x2 <= b.x1 || b.x2 <= a.x1 || a.y2 <= b.y1 || b.y2 <= a.y1 || a.z2 <= b.z1 || b.z2 <= a.z1;
}

double commonVolume(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
  if (disjoint(boundsOf(a), boundsOf(b))) return 0;
  double total = 0;
  for (TopExp_Explorer first(a, TopAbs_SOLID); first.More(); first.Next()) {
    const Bounds firstBounds = boundsOf(first.Current());
    for (TopExp_Explorer second(b, TopAbs_SOLID); second.More(); second.Next()) {
      if (disjoint(firstBounds, boundsOf(second.Current()))) continue;
      BRepAlgoAPI_Common common(first.Current(), second.Current());
      common.SetRunParallel(false);
      common.Build();
      if (!common.IsDone()) throw std::runtime_error("OCCT motion common-volume failed");
      GProp_GProps props;
      BRepGProp::VolumeProperties(common.Shape(), props);
      total += std::abs(props.Mass());
    }
  }
  return total;
}

double exactDistance(const TopoDS_Shape& a, const TopoDS_Shape& b)
{
  BRepExtrema_DistShapeShape distance(a, b);
  distance.Perform();
  if (!distance.IsDone()) throw std::runtime_error("OCCT exact shape distance failed");
  return distance.Value();
}

double maxTolerance(const TopoDS_Shape& shape)
{
  double tolerance = 0;
  for (TopExp_Explorer it(shape, TopAbs_VERTEX); it.More(); it.Next())
    tolerance = std::max(tolerance, BRep_Tool::Tolerance(TopoDS::Vertex(it.Current())));
  return tolerance;
}

Json boxJson(const Bounds& b)
{
  return {{"min", {b.x1, b.y1, b.z1}},
          {"max", {b.x2, b.y2, b.z2}},
          {"size", {b.x2 - b.x1, b.y2 - b.y1, b.z2 - b.z1}}};
}
#endif
}  // namespace

Json motion(const Json& args)
{
  const std::string action = args.is_object() ? args.value("action", "inspect") : "";
  checkArgs(args, action);
  Json finishArgs = args;
  finishArgs.erase("parts");
  finishArgs.erase("motion");
  finishArgs["action"] = "step";
  const Json finished = finish(finishArgs);
  const Json& request = args.at("motion");
  const std::size_t subdivisions = request.value("subdivisions", std::size_t{4});
  const double uncertainty = request.value("toleranceMm", 0.0);
#ifndef SCADAGENT_OCCT_AVAILABLE
  (void)subdivisions;
  (void)uncertainty;
#endif
  Json result{{"action", action},
              {"backendAvailable", finished.value("backendAvailable", false)},
              {"valid", false},
              {"checksPerformed", false},
              {"continuousMotionProven", false},
              {"sampleCount", 0},
              {"samples", Json::array()}};
  if (!finished.value("backendAvailable", false)) {
    result["reason"] = finished.value("reason", "OCCT finish backend unavailable");
    return result;
  }
  if (!finished.value("valid", false) || !finished.contains("step")) {
    result["checksPerformed"] = true;
    result["reason"] = "finished board geometry is invalid";
    return result;
  }
#ifndef SCADAGENT_OCCT_AVAILABLE
  return result;
#else
  const std::string movingId = request.at("partId").get<std::string>();
  std::vector<Body> bodies;
  bodies.reserve(args.at("parts").size());
  std::size_t movingIndex = args.at("parts").size();
  for (const auto& part : args.at("parts")) {
    if (part.at("id") == movingId) movingIndex = bodies.size();
    bodies.push_back(makeBody(part));
  }
  if (movingIndex >= bodies.size()) throw std::invalid_argument("motion target does not exist");
  std::size_t boardSolids = 0;
  const auto board = readStep(finished.at("step").get<std::string>(), 32uz * 1024u * 1024u, boardSolids);
  std::vector<Pose> keyframes;
  std::vector<std::string> frameIds;
  for (const auto& sample : request.at("samples")) {
    keyframes.push_back(poseOf(sample.at("transform")));
    frameIds.push_back(sample.at("id").get<std::string>());
  }
  struct Sample {
    std::string id, from, to;
    double fraction;
    bool interpolated;
    Pose pose;
  };
  std::vector<Sample> samples;
  samples.push_back({.id = frameIds.front(),
                     .from = frameIds.front(),
                     .to = frameIds.front(),
                     .fraction = 0,
                     .interpolated = false,
                     .pose = keyframes.front()});
  for (std::size_t segment = 1; segment < keyframes.size(); ++segment) {
    for (std::size_t step = 1; step <= subdivisions; ++step) {
      const double fraction = static_cast<double>(step) / static_cast<double>(subdivisions);
      const bool endpoint = step == subdivisions;
      samples.push_back({.id = endpoint ? frameIds[segment]
                                        : frameIds[segment - 1] + "_to_" + frameIds[segment] + "_" +
                                            std::to_string(step),
                         .from = frameIds[segment - 1],
                         .to = frameIds[segment],
                         .fraction = fraction,
                         .interpolated = !endpoint,
                         .pose = interpolate(keyframes[segment - 1], keyframes[segment], fraction)});
    }
  }
  double storedTolerance = maxTolerance(board);
  for (const auto& body : bodies) storedTolerance = std::max(storedTolerance, maxTolerance(body.local));
  const double kernelAllowance = Precision::Confusion() * 16 + 2 * storedTolerance;
  const double volumeTolerance =
    Precision::Confusion() * Precision::Confusion() * Precision::Confusion();
  Json sampleReports = Json::array();
  Json staticInterferences = Json::array();
  Json staticUncertainPairs = Json::array();
  for (std::size_t i = 0; i < bodies.size(); ++i) {
    if (i == movingIndex) continue;
    const auto staticShape = placed(bodies[i].local, bodies[i].nominal);
    const double distance = exactDistance(staticShape, board);
    const double overlap = commonVolume(staticShape, board);
    if (overlap > volumeTolerance)
      staticInterferences.push_back(
        {{"first", "finished_board"}, {"second", bodies[i].id}, {"commonVolumeMm3", overlap}});
    else if (distance <= uncertainty + kernelAllowance)
      staticUncertainPairs.push_back({{"partId", bodies[i].id}, {"distanceMm", distance}});
  }
  Json minDistance = nullptr;
  bool safe = staticInterferences.empty() && staticUncertainPairs.empty();
  for (const auto& sample : samples) {
    const auto moved = placed(bodies[movingIndex].local, sample.pose);
    Json collisions = Json::array();
    Json uncertainPairs = Json::array();
    double closest = std::numeric_limits<double>::infinity();
    const double boardDistance = exactDistance(moved, board);
    closest = std::min(closest, boardDistance);
    const double boardCommon = commonVolume(moved, board);
    if (boardCommon > volumeTolerance)
      collisions.push_back(
        {{"other", "finished_board"}, {"commonVolumeMm3", boardCommon}, {"distanceMm", 0.0}});
    else if (boardDistance <= uncertainty + kernelAllowance)
      uncertainPairs.push_back({{"other", "finished_board"}, {"distanceMm", boardDistance}});
    for (std::size_t i = 0; i < bodies.size(); ++i) {
      if (i == movingIndex) continue;
      const auto other = placed(bodies[i].local, bodies[i].nominal);
      const double distance = exactDistance(moved, other);
      closest = std::min(closest, distance);
      const double common = commonVolume(moved, other);
      if (common > volumeTolerance)
        collisions.push_back(
          {{"other", bodies[i].id}, {"commonVolumeMm3", common}, {"distanceMm", 0.0}});
      else if (distance <= uncertainty + kernelAllowance)
        uncertainPairs.push_back({{"other", bodies[i].id}, {"distanceMm", distance}});
    }
    const double lowerBound = closest - uncertainty - kernelAllowance;
    if (collisions.size() != 0 || lowerBound <= 0) safe = false;
    minDistance =
      minDistance.is_null() ? Json(closest) : Json(std::min(minDistance.get<double>(), closest));
    sampleReports.push_back({{"id", sample.id},
                             {"from", sample.from},
                             {"to", sample.to},
                             {"fraction", sample.fraction},
                             {"interpolated", sample.interpolated},
                             {"transform", jsonPose(sample.pose)},
                             {"minimumDistanceMm", closest},
                             {"valid", collisions.empty() && lowerBound > 0},
                             {"uncertaintyMm", uncertainty + kernelAllowance},
                             {"clearanceLowerBoundMm", lowerBound},
                             {"interferences", collisions},
                             {"uncertainPairs", uncertainPairs}});
  }
  result["checksPerformed"] = true;
  result["valid"] = safe;
  result["sampleCount"] = samples.size();
  result["samples"] = sampleReports;
  result["staticInterferences"] = staticInterferences;
  result["staticUncertainPairs"] = staticUncertainPairs;
  result["minimumDistanceMm"] = minDistance;
  result["uncertaintyMm"] = uncertainty + kernelAllowance;
  result["inputToleranceMm"] = uncertainty;
  result["kernelAllowanceMm"] = kernelAllowance;
  result["sampling"] = {{"keyframeCount", keyframes.size()},
                        {"subdivisionsPerSegment", subdivisions},
                        {"translation", "linear"},
                        {"rotation", "linear Euler degrees"}};
  result["boardSolidCount"] = boardSolids;
  result["finishSummary"] = {{"maskOpeningCount", finished.value("maskOpeningCount", 0)},
                             {"silkStrokeCount", finished.value("silkStrokeCount", 0)},
                             {"thermalReliefCount", finished.value("thermalReliefCount", 0)}};
  result["modelLimits"] =
    Json::array({"Each reported pose uses OCCT B-Rep distance and common-volume operations on finished "
                 "board and supplied part solids.",
                 "Only explicit keyframes and configured linear interpolation samples were checked; "
                 "motion between samples is not proven collision-free.",
                 "The conservative clearance lower bound subtracts the supplied tolerance and OCCT "
                 "confusion allowance; it does not include unknown manufacturing deviations."});
  if (safe && action == "step") {
    TopoDS_Compound assembly;
    BRep_Builder().MakeCompound(assembly);
    add(assembly, board);
    for (std::size_t i = 0; i < bodies.size(); ++i)
      add(assembly, placed(bodies[i].local, i == movingIndex ? samples.back().pose : bodies[i].nominal));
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
