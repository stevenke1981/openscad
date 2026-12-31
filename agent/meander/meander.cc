#include "meander.h"

#include "../eda/project.h"
#include "agent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

using Point = std::array<double, 2>;

double number(const Json& object, const char *key, double fallback, bool optional = false)
{
  if (!object.contains(key)) {
    if (optional) return fallback;
    throw std::invalid_argument(std::string("meander requires '") + key + "'");
  }
  if (!object.at(key).is_number())
    throw std::invalid_argument(std::string("meander.") + key + " must be numeric");
  const double value = object.at(key).get<double>();
  if (!std::isfinite(value))
    throw std::invalid_argument(std::string("meander.") + key + " must be finite");
  return value;
}

std::string token(const Json& object, const char *key)
{
  if (!object.contains(key) || !object.at(key).is_string())
    throw std::invalid_argument(std::string("meander requires string '") + key + "'");
  const auto value = object.at(key).get<std::string>();
  if (value.empty() || value.size() > 64 ||
      value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") !=
        std::string::npos)
    throw std::invalid_argument(std::string("meander.") + key + " must be a 1-64 byte ASCII identifier");
  return value;
}

Point point(const Json& value, const std::string& context)
{
  if (!value.is_array() || value.size() != 2 || !value[0].is_number() || !value[1].is_number())
    throw std::invalid_argument(context + " must be [x,y]");
  Point result{value[0].get<double>(), value[1].get<double>()};
  for (const double coordinate : result)
    if (!std::isfinite(coordinate) || std::abs(coordinate) > 1'000'000)
      throw std::invalid_argument(context + " coordinate is outside +/-1000000");
  return result;
}

Json jsonPoint(const Point& value)
{
  return Json::array({value[0], value[1]});
}

double distance(const Point& a, const Point& b)
{
  return std::hypot(b[0] - a[0], b[1] - a[1]);
}

double length(const std::vector<Point>& points)
{
  double result = 0;
  for (std::size_t i = 1; i < points.size(); ++i) result += distance(points[i - 1], points[i]);
  return result;
}

double cross(const Point& a, const Point& b, const Point& c)
{
  return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

bool onSegment(const Point& a, const Point& b, const Point& p)
{
  constexpr double epsilon = 1e-10;
  return std::abs(cross(a, b, p)) <= epsilon && p[0] >= std::min(a[0], b[0]) - epsilon &&
         p[0] <= std::max(a[0], b[0]) + epsilon && p[1] >= std::min(a[1], b[1]) - epsilon &&
         p[1] <= std::max(a[1], b[1]) + epsilon;
}

bool intersects(const Point& a, const Point& b, const Point& c, const Point& d)
{
  constexpr double epsilon = 1e-10;
  const double abC = cross(a, b, c), abD = cross(a, b, d);
  const double cdA = cross(c, d, a), cdB = cross(c, d, b);
  if (((abC > epsilon && abD < -epsilon) || (abC < -epsilon && abD > epsilon)) &&
      ((cdA > epsilon && cdB < -epsilon) || (cdA < -epsilon && cdB > epsilon)))
    return true;
  return (std::abs(abC) <= epsilon && onSegment(a, b, c)) ||
         (std::abs(abD) <= epsilon && onSegment(a, b, d)) ||
         (std::abs(cdA) <= epsilon && onSegment(c, d, a)) ||
         (std::abs(cdB) <= epsilon && onSegment(c, d, b));
}

double pointSegmentDistance(const Point& p, const Point& a, const Point& b)
{
  const double dx = b[0] - a[0], dy = b[1] - a[1];
  const double lengthSquared = dx * dx + dy * dy;
  if (lengthSquared <= 1e-24) return distance(p, a);
  const double t = std::clamp(((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / lengthSquared, 0.0, 1.0);
  return distance(p, Point{a[0] + t * dx, a[1] + t * dy});
}

double segmentDistance(const Point& a, const Point& b, const Point& c, const Point& d)
{
  if (intersects(a, b, c, d)) return 0;
  return std::min({pointSegmentDistance(a, c, d), pointSegmentDistance(b, c, d),
                   pointSegmentDistance(c, a, b), pointSegmentDistance(d, a, b)});
}

std::vector<Point> readPoints(const Json& trace, const std::string& id)
{
  if (!trace.contains("points") || !trace.at("points").is_array() || trace.at("points").size() < 2 ||
      trace.at("points").size() > 256)
    throw std::invalid_argument("trace " + id + " requires 2-256 points");
  std::vector<Point> result;
  result.reserve(trace.at("points").size());
  for (std::size_t i = 0; i < trace.at("points").size(); ++i)
    result.push_back(point(trace.at("points")[i], "trace " + id + ".points[" + std::to_string(i) + "]"));
  for (std::size_t i = 1; i < result.size(); ++i)
    if (distance(result[i - 1], result[i]) <= 1e-12)
      throw std::invalid_argument("trace " + id + " has a zero-length segment");
  return result;
}

double traceLength(const Json& trace, const std::string& id)
{
  return length(readPoints(trace, id));
}

const Json& findTrace(const Json& traces, const std::string& id)
{
  const auto it = std::ranges::find_if(traces, [&](const Json& trace) {
    return trace.is_object() && trace.contains("id") && trace.at("id") == id;
  });
  if (it == traces.end()) throw std::invalid_argument("Missing trace: " + id);
  return *it;
}

void checkSelfClearance(const std::vector<Point>& points, double minimum)
{
  for (std::size_t first = 0; first + 1 < points.size(); ++first) {
    for (std::size_t second = first + 2; second + 1 < points.size(); ++second) {
      const double gap =
        segmentDistance(points[first], points[first + 1], points[second], points[second + 1]);
      if (gap + 1e-9 < minimum)
        throw std::invalid_argument("meander violates trace self-clearance at segments " +
                                    std::to_string(first) + " and " + std::to_string(second));
    }
  }
}

}  // namespace

Json meander(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("meander arguments must be an object");
  static const std::set<std::string> allowed{
    "action",  "project", "expectedRevision", "traceId",  "targetLength", "matchTraceId", "pitch",
    "segment", "side",    "maxAmplitude",     "tolerance"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (!allowed.contains(key)) throw std::invalid_argument("unexpected meander field: " + key);
  }
  if (!args.contains("action") || !args.at("action").is_string())
    throw std::invalid_argument("meander action is required");
  const auto action = args.at("action").get<std::string>();
  if (action != "preview" && action != "apply")
    throw std::invalid_argument("meander action must be preview or apply");
  if (!args.contains("project") || !args.at("project").is_object() ||
      !args.contains("expectedRevision") || !args.at("expectedRevision").is_number_integer())
    throw std::invalid_argument("meander requires project and expectedRevision");
  if (args.contains("targetLength") == args.contains("matchTraceId"))
    throw std::invalid_argument("provide exactly one of targetLength or matchTraceId");
  const std::string traceId = token(args, "traceId");
  const double pitch = number(args, "pitch", 0);
  if (pitch <= 0 || pitch > 1'000'000) throw std::invalid_argument("pitch must be in (0,1000000]");
  const double maxAmplitude = number(args, "maxAmplitude", 10.0, true);
  if (maxAmplitude <= 0 || maxAmplitude > 1'000'000)
    throw std::invalid_argument("maxAmplitude must be in (0,1000000]");
  const double tolerance = number(args, "tolerance", 1e-6, true);
  if (tolerance < 1e-9 || tolerance > 1e-2)
    throw std::invalid_argument("tolerance must be in [1e-9,0.01]");
  int side = 1;
  if (args.contains("side")) {
    if (!args.at("side").is_number_integer()) throw std::invalid_argument("side must be -1 or 1");
    side = args.at("side").get<int>();
    if (side != -1 && side != 1) throw std::invalid_argument("side must be -1 or 1");
  }

  const Json inspected = execute({{"action", "inspect"}, {"project", args.at("project")}});
  if (inspected.at("revision") != args.at("expectedRevision"))
    throw std::invalid_argument("Stale EDA revision. Inspect the latest project and preview again");
  if (inspected.at("valid") != true)
    throw std::invalid_argument("meander requires a project with clean DRC/ERC");
  const Json& board = inspected.at("design").at("board");
  const Json traces = board.value("traces", Json::array());
  const Json& trace = findTrace(traces, traceId);
  auto oldPoints = readPoints(trace, traceId);
  const double originalLength = length(oldPoints);

  double targetLength = 0;
  std::string matchedTraceId;
  if (args.contains("targetLength")) {
    targetLength = number(args, "targetLength", 0);
  } else {
    matchedTraceId = token(args, "matchTraceId");
    if (matchedTraceId == traceId)
      throw std::invalid_argument("matchTraceId must name a different trace");
    targetLength = traceLength(findTrace(traces, matchedTraceId), matchedTraceId);
  }
  if (targetLength <= originalLength + tolerance || targetLength > 1'000'000)
    throw std::invalid_argument("target length must exceed existing trace length and remain bounded");

  std::size_t segment = 0;
  double segmentLength = 0;
  if (args.contains("segment")) {
    if (!args.at("segment").is_number_integer())
      throw std::invalid_argument("segment must be an integer index");
    const auto index = args.at("segment").get<std::int64_t>();
    if (index < 0 || static_cast<std::uint64_t>(index) >= oldPoints.size() - 1)
      throw std::invalid_argument("segment index is outside the trace");
    segment = static_cast<std::size_t>(index);
    segmentLength = distance(oldPoints[segment], oldPoints[segment + 1]);
  } else {
    for (std::size_t i = 0; i + 1 < oldPoints.size(); ++i) {
      const double candidate = distance(oldPoints[i], oldPoints[i + 1]);
      if (candidate > segmentLength) segmentLength = candidate, segment = i;
    }
  }
  if (segmentLength <= 1e-9) throw std::invalid_argument("selected trace segment is too short");
  const double targetSegmentLength = targetLength - (originalLength - segmentLength);
  if (targetSegmentLength <= segmentLength + tolerance)
    throw std::invalid_argument("target length leaves no additional length for selected segment");
  const double rawPeriods = std::ceil(segmentLength / pitch);
  if (!std::isfinite(rawPeriods) || rawPeriods < 1 || rawPeriods > 127)
    throw std::invalid_argument("pitch creates more than 127 meander periods");
  const auto periods = static_cast<std::size_t>(rawPeriods);
  const std::size_t pointCount = oldPoints.size() + 2 * periods - 1;
  if (pointCount > 256) throw std::invalid_argument("meander exceeds the 256 point trace limit");
  const double halfRun = segmentLength / (2.0 * static_cast<double>(periods));
  const double halfPath = targetSegmentLength / (2.0 * static_cast<double>(periods));
  if (!(halfPath > halfRun)) throw std::invalid_argument("target segment length cannot be represented");
  const double amplitude = std::sqrt(std::max(0.0, halfPath * halfPath - halfRun * halfRun));
  if (!std::isfinite(amplitude) || amplitude <= 0 || amplitude > maxAmplitude + tolerance)
    throw std::invalid_argument("target length exceeds maxAmplitude for this segment and pitch");

  const Point start = oldPoints[segment], finish = oldPoints[segment + 1];
  const double ux = (finish[0] - start[0]) / segmentLength;
  const double uy = (finish[1] - start[1]) / segmentLength;
  const Point normal{-uy * static_cast<double>(side), ux * static_cast<double>(side)};
  std::vector<Point> newPoints;
  newPoints.reserve(pointCount);
  newPoints.insert(newPoints.end(), oldPoints.begin(),
                   oldPoints.begin() + static_cast<std::ptrdiff_t>(segment + 1));
  for (std::size_t step = 1; step < periods * 2; ++step) {
    const double t = static_cast<double>(step) / static_cast<double>(periods * 2);
    double offset = 0;
    if (step % 2 == 1) {
      const auto period = (step - 1) / 2;
      const double sign = period % 2 == 0 ? 1.0 : -1.0;
      offset = sign * amplitude;
    }
    newPoints.push_back({start[0] + ux * segmentLength * t + normal[0] * offset,
                         start[1] + uy * segmentLength * t + normal[1] * offset});
  }
  newPoints.push_back(finish);
  newPoints.insert(newPoints.end(), oldPoints.begin() + static_cast<std::ptrdiff_t>(segment + 2),
                   oldPoints.end());
  if (newPoints.size() != pointCount) throw std::logic_error("meander point count invariant failed");
  if (distance(newPoints.front(), oldPoints.front()) != 0 ||
      distance(newPoints.back(), oldPoints.back()) != 0)
    throw std::logic_error("meander endpoint invariant failed");

  const double width = trace.at("width").get<double>();
  const double clearance = board.value("clearance", 0.2);
  if (!std::isfinite(width) || !std::isfinite(clearance) || width <= 0 || clearance < 0)
    throw std::invalid_argument("trace width or board clearance is invalid");
  checkSelfClearance(newPoints, width + clearance);
  Json after = trace;
  after["points"] = Json::array();
  for (const auto& p : newPoints) after["points"].push_back(jsonPoint(p));
  const double actualLength = length(newPoints);
  if (std::abs(actualLength - targetLength) > tolerance)
    throw std::invalid_argument("generated meander does not meet target length within tolerance");
  Json const change = {{"collection", "traces"}, {"id", traceId}, {"after", after}};
  const Json changes = Json::array({change});
  Json result = execute({{"action", action},
                         {"project", args.at("project")},
                         {"expectedRevision", args.at("expectedRevision")},
                         {"changes", changes}});
  if (result.at("valid") != true)
    throw std::invalid_argument(
      "meander rejected by connectivity/ERC/DRC; endpoints and project were preserved");
  result["trace"] = after;
  result["changes"] = changes;
  Json metrics{{"traceId", traceId},
               {"originalLength", originalLength},
               {"targetLength", targetLength},
               {"actualLength", actualLength},
               {"addedLength", actualLength - originalLength},
               {"segment", segment},
               {"periods", periods},
               {"amplitude", amplitude},
               {"pitch", pitch},
               {"side", side},
               {"tolerance", tolerance}};
  if (!matchedTraceId.empty()) metrics["matchedTraceId"] = matchedTraceId;
  result["meander"] = std::move(metrics);
  return result;
}

}  // namespace scadagent::eda
