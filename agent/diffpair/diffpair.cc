#include "diffpair.h"

#include "../eda/project.h"
#include "agent.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace scadagent::eda {
namespace {

constexpr double epsilon = 1e-8;
constexpr double endpointTolerance = 1e-4;

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

std::string identifier(const Json& object, const char *key)
{
  require(object.is_object() && object.contains(key) && object.at(key).is_string(),
          std::string("expected string field: ") + key);
  const auto value = object.at(key).get<std::string>();
  require(!value.empty() && value.size() <= 128, std::string("invalid ID: ") + key);
  for (const unsigned char c : value)
    require(
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-',
      std::string("invalid ID: ") + key);
  return value;
}

double numeric(const Json& value, const std::string& name)
{
  require(value.is_number(), name + " must be numeric");
  const double result = value.get<double>();
  require(std::isfinite(result) && std::abs(result) <= 1'000'000, name + " must be finite and bounded");
  return result;
}

scadagent::Point point(const Json& value)
{
  require(value.is_array() && value.size() == 2, "centerline points must be [x,y]");
  return {numeric(value.at(0), "point.x"), numeric(value.at(1), "point.y")};
}

scadagent::Point add(scadagent::Point a, scadagent::Point b)
{
  return {a[0] + b[0], a[1] + b[1]};
}

scadagent::Point subtract(scadagent::Point a, scadagent::Point b)
{
  return {a[0] - b[0], a[1] - b[1]};
}

scadagent::Point multiply(scadagent::Point a, double scale)
{
  return {a[0] * scale, a[1] * scale};
}

double dot(scadagent::Point a, scadagent::Point b)
{
  return a[0] * b[0] + a[1] * b[1];
}

double length(scadagent::Point a)
{
  return std::hypot(a[0], a[1]);
}

bool same(scadagent::Point a, scadagent::Point b)
{
  return a[0] == b[0] && a[1] == b[1];
}

double polylineLength(const std::vector<scadagent::Point>& points)
{
  double result = 0;
  for (std::size_t i = 1; i < points.size(); ++i) result += length(subtract(points[i], points[i - 1]));
  return result;
}

std::vector<scadagent::Point> offsetPolyline(const std::vector<scadagent::Point>& centerline,
                                             double offset)
{
  std::vector<scadagent::Point> result;
  result.reserve(centerline.size());
  std::vector<scadagent::Point> directions;
  directions.reserve(centerline.size() - 1);
  for (std::size_t i = 1; i < centerline.size(); ++i) {
    const auto delta = subtract(centerline[i], centerline[i - 1]);
    const double segmentLength = length(delta);
    require(segmentLength > epsilon, "centerline has a zero-length segment");
    directions.push_back(multiply(delta, 1.0 / segmentLength));
  }
  const auto normal = [](scadagent::Point tangent) { return scadagent::Point{-tangent[1], tangent[0]}; };
  result.push_back(add(centerline.front(), multiply(normal(directions.front()), offset)));
  for (std::size_t i = 1; i + 1 < centerline.size(); ++i) {
    const auto before = normal(directions[i - 1]);
    const auto after = normal(directions[i]);
    const auto sum = add(before, after);
    const double sumLength = length(sum);
    require(sumLength > 1e-6, "centerline reverses direction at a bend");
    const auto miter = multiply(sum, 1.0 / sumLength);
    const double denominator = dot(miter, before);
    require(denominator > 0.125, "centerline bend is too sharp for a bounded miter");
    const double factor = offset / denominator;
    require(std::abs(factor) <= std::abs(offset) * 8, "centerline miter exceeds the supported limit");
    result.push_back(add(centerline[i], multiply(miter, factor)));
  }
  result.push_back(add(centerline.back(), multiply(normal(directions.back()), offset)));
  return result;
}

Json pointsJson(const std::vector<scadagent::Point>& points)
{
  Json result = Json::array();
  for (const auto& p : points) result.push_back({p[0], p[1]});
  return result;
}

double minimumPairSpacing(const std::vector<scadagent::Point>& positive,
                          const std::vector<scadagent::Point>& negative)
{
  double result = std::numeric_limits<double>::infinity();
  for (std::size_t i = 1; i < positive.size(); ++i)
    for (std::size_t j = 1; j < negative.size(); ++j)
      result = std::min(
        result, scadagent::segmentDistance(positive[i - 1], positive[i], negative[j - 1], negative[j]));
  return result;
}

void requirePadEndpoint(const Json& pads, const std::string& net, scadagent::Point endpoint)
{
  for (const auto& pad : pads) {
    if (pad.at("net") != net) continue;
    const scadagent::Point center{numeric(pad.at("x"), "pad.x"), numeric(pad.at("y"), "pad.y")};
    if (length(subtract(center, endpoint)) <= endpointTolerance) return;
  }
  throw std::invalid_argument("differential trace endpoint must land on a same-net pad: " + net);
}

void rejectUnknown(const Json& value, const std::set<std::string>& allowed, const std::string& context)
{
  require(value.is_object(), context + " must be an object");
  for (const auto& [key, unused] : value.items()) {
    (void)unused;
    if (!allowed.contains(key))
      throw std::invalid_argument(
        std::string("unexpected ").append(context).append(" field: ").append(key));
  }
}

}  // namespace

Json diffpair(const Json& args)
{
  rejectUnknown(args,
                {"action", "project", "expectedRevision", "positive", "negative", "centerline", "width",
                 "gap", "layer", "maxSkew"},
                "differential pair");
  require(args.contains("action") && args.at("action").is_string(), "action is required");
  const auto action = args.at("action").get<std::string>();
  require(action == "preview" || action == "apply", "action must be preview or apply");
  require(args.contains("project") && args.contains("expectedRevision"),
          "project and expectedRevision are required");
  require(args.contains("positive") && args.contains("negative"),
          "positive and negative traces are required");
  rejectUnknown(args.at("positive"), {"id", "net"}, "positive trace");
  rejectUnknown(args.at("negative"), {"id", "net"}, "negative trace");
  const auto positiveId = identifier(args.at("positive"), "id");
  const auto positiveNet = identifier(args.at("positive"), "net");
  const auto negativeId = identifier(args.at("negative"), "id");
  const auto negativeNet = identifier(args.at("negative"), "net");
  require(positiveId != negativeId, "positive and negative trace IDs must differ");
  require(positiveNet != negativeNet, "positive and negative nets must differ");

  require(args.contains("centerline") && args.at("centerline").is_array() &&
            args.at("centerline").size() >= 2 && args.at("centerline").size() <= 64,
          "centerline must contain 2-64 points");
  std::vector<scadagent::Point> centerline;
  for (const auto& item : args.at("centerline")) {
    const auto p = point(item);
    require(centerline.empty() || !same(centerline.back(), p),
            "centerline has consecutive duplicate points");
    centerline.push_back(p);
  }
  require(args.contains("width") && args.contains("gap") && args.contains("maxSkew"),
          "width, gap, and maxSkew are required");
  require(args.contains("layer"), "layer is required");
  const double width = numeric(args.at("width"), "width");
  const double gap = numeric(args.at("gap"), "gap");
  const double maxSkew = numeric(args.at("maxSkew"), "maxSkew");
  require(width > 0 && width <= 1000, "width must be in (0,1000]");
  require(gap > 0 && gap <= 1000, "gap must be in (0,1000]");
  require(maxSkew >= 0 && maxSkew <= 1'000'000, "maxSkew must be non-negative and bounded");
  require(args.at("layer").is_number_integer() && args.at("layer") >= 1 && args.at("layer") <= 8,
          "layer must be an integer from 1 to 8");
  const int layer = args.at("layer").get<int>();

  const double centerOffset = (width + gap) / 2;
  const auto positivePoints = offsetPolyline(centerline, centerOffset);
  const auto negativePoints = offsetPolyline(centerline, -centerOffset);
  const double positiveLength = polylineLength(positivePoints);
  const double negativeLength = polylineLength(negativePoints);
  const double skew = std::abs(positiveLength - negativeLength);
  require(skew <= maxSkew + epsilon, "differential pair exceeds maxSkew");
  const double spacing = minimumPairSpacing(positivePoints, negativePoints);
  require(spacing + epsilon >= width + gap, "miter geometry does not preserve requested pair spacing");
  Json positiveTrace{{"id", positiveId},
                     {"net", positiveNet},
                     {"width", width},
                     {"layer", layer},
                     {"points", pointsJson(positivePoints)}};
  Json negativeTrace{{"id", negativeId},
                     {"net", negativeNet},
                     {"width", width},
                     {"layer", layer},
                     {"points", pointsJson(negativePoints)}};

  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  const auto& board = state.at("design").at("board");
  if (board.contains("layers")) {
    const auto& layers = board.at("layers");
    require(layers.is_number_integer() && layers >= 2 && layers <= 8,
            "board layer count must be an integer from 2 to 8");
    require(layer <= layers.get<int>(), "layer exceeds board layer count");
  }
  const auto expanded = scadagent::pcb(state.at("report").at("assembly")).at("expanded");
  const auto& pads = expanded.at("pads");
  requirePadEndpoint(pads, positiveNet, positivePoints.front());
  requirePadEndpoint(pads, positiveNet, positivePoints.back());
  requirePadEndpoint(pads, negativeNet, negativePoints.front());
  requirePadEndpoint(pads, negativeNet, negativePoints.back());

  const Json changes =
    Json::array({{{"collection", "traces"}, {"id", positiveId}, {"after", positiveTrace}},
                 {{"collection", "traces"}, {"id", negativeId}, {"after", negativeTrace}}});
  const auto result = execute({{"action", action},
                               {"project", args.at("project")},
                               {"expectedRevision", args.at("expectedRevision")},
                               {"changes", changes}});
  auto output = result;
  output["changes"] = changes;
  output["positive"] = positiveTrace;
  output["negative"] = negativeTrace;
  output["metrics"] = {{"positiveLength", positiveLength},
                       {"negativeLength", negativeLength},
                       {"skew", skew},
                       {"spacing", spacing},
                       {"gap", spacing - width},
                       {"requestedGap", gap}};
  return output;
}

}  // namespace scadagent::eda
