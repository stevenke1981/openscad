#include "pairroute.h"
#include "../impedance/impedance.h"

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

std::string idField(const Json& object, const char *key)
{
  require(object.is_object() && object.contains(key) && object.at(key).is_string(),
          std::string("expected string field: ") + key);
  const auto value = object.at(key).get<std::string>();
  require(!value.empty() && value.size() <= 64, std::string("invalid ID: ") + key);
  for (const unsigned char c : value)
    require(
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-',
      std::string("invalid ID: ") + key);
  return value;
}

double number(const Json& value, const std::string& name)
{
  require(value.is_number(), name + " must be numeric");
  const double result = value.get<double>();
  require(std::isfinite(result) && std::abs(result) <= 1'000'000, name + " must be finite and bounded");
  return result;
}

scadagent::Point point(const Json& value)
{
  require(value.is_array() && value.size() == 2, "centerline points must be [x,y]");
  return {number(value.at(0), "point.x"), number(value.at(1), "point.y")};
}

scadagent::Point add(scadagent::Point a, scadagent::Point b)
{
  return {a[0] + b[0], a[1] + b[1]};
}

scadagent::Point sub(scadagent::Point a, scadagent::Point b)
{
  return {a[0] - b[0], a[1] - b[1]};
}

scadagent::Point mul(scadagent::Point a, double factor)
{
  return {a[0] * factor, a[1] * factor};
}

double dot(scadagent::Point a, scadagent::Point b)
{
  return a[0] * b[0] + a[1] * b[1];
}

double norm(scadagent::Point a)
{
  return std::hypot(a[0], a[1]);
}

std::vector<scadagent::Point> offset(const std::vector<scadagent::Point>& center, double distance)
{
  std::vector<scadagent::Point> tangent;
  for (std::size_t i = 1; i < center.size(); ++i) {
    const auto direction = sub(center[i], center[i - 1]);
    const double length = norm(direction);
    require(length > epsilon, "centerline contains a zero-length segment");
    tangent.push_back(mul(direction, 1.0 / length));
  }
  const auto normal = [](scadagent::Point d) { return scadagent::Point{-d[1], d[0]}; };
  std::vector<scadagent::Point> out;
  out.reserve(center.size());
  out.push_back(add(center.front(), mul(normal(tangent.front()), distance)));
  for (std::size_t i = 1; i + 1 < center.size(); ++i) {
    const auto n0 = normal(tangent[i - 1]);
    const auto n1 = normal(tangent[i]);
    const auto sum = add(n0, n1);
    const double sumNorm = norm(sum);
    require(sumNorm > 1e-6, "centerline reverses at a bend");
    const auto miter = mul(sum, 1.0 / sumNorm);
    const double denominator = dot(miter, n0);
    require(denominator > 0.125, "centerline bend exceeds the miter limit");
    const double scale = distance / denominator;
    require(std::abs(scale) <= std::abs(distance) * 8, "centerline miter is too long");
    out.push_back(add(center[i], mul(miter, scale)));
  }
  out.push_back(add(center.back(), mul(normal(tangent.back()), distance)));
  return out;
}

Json jsonPoints(const std::vector<scadagent::Point>& points)
{
  Json result = Json::array();
  for (const auto& p : points) result.push_back({p[0], p[1]});
  return result;
}

double polyLength(const std::vector<scadagent::Point>& points)
{
  double length = 0;
  for (std::size_t i = 1; i < points.size(); ++i) length += norm(sub(points[i], points[i - 1]));
  return length;
}

double minRunSpacing(const std::vector<std::vector<scadagent::Point>>& positive,
                     const std::vector<std::vector<scadagent::Point>>& negative)
{
  double spacing = std::numeric_limits<double>::infinity();
  for (std::size_t run = 0; run < positive.size(); ++run)
    for (std::size_t i = 1; i < positive[run].size(); ++i)
      for (std::size_t j = 1; j < negative[run].size(); ++j)
        spacing = std::min(spacing, scadagent::segmentDistance(positive[run][i - 1], positive[run][i],
                                                               negative[run][j - 1], negative[run][j]));
  return spacing;
}

void endpointPad(const Json& pads, const std::string& net, scadagent::Point position)
{
  for (const auto& pad : pads) {
    if (pad.at("net") != net) continue;
    const scadagent::Point center{number(pad.at("x"), "pad.x"), number(pad.at("y"), "pad.y")};
    if (norm(sub(center, position)) <= endpointTolerance) return;
  }
  throw std::invalid_argument("pair endpoint does not land on a same-net pad: " + net);
}

void fields(const Json& object, const std::set<std::string>& allowed, const std::string& context)
{
  require(object.is_object(), context + " must be an object");
  for (const auto& [key, unused] : object.items()) {
    (void)unused;
    if (!allowed.contains(key))
      throw std::invalid_argument(
        std::string("unexpected ").append(context).append(" field: ").append(key));
  }
}
}  // namespace

Json pairroute(const Json& args)
{
  fields(args,
         {"action", "project", "expectedRevision", "positive", "negative", "centerline", "width", "gap",
          "layer", "maxSkew", "transitions", "diameter", "drill", "impedance"},
         "pairroute");
  require(args.contains("action") && args.at("action").is_string(), "action is required");
  const auto action = args.at("action").get<std::string>();
  require(action == "preview" || action == "apply", "action must be preview or apply");
  require(args.contains("project") && args.contains("expectedRevision"),
          "project and expectedRevision are required");
  fields(args.at("positive"), {"id", "net"}, "positive route");
  fields(args.at("negative"), {"id", "net"}, "negative route");
  const auto pId = idField(args.at("positive"), "id");
  const auto pNet = idField(args.at("positive"), "net");
  const auto nId = idField(args.at("negative"), "id");
  const auto nNet = idField(args.at("negative"), "net");
  require(pId != nId && pNet != nNet, "positive and negative IDs/nets must be distinct");
  require(args.contains("centerline") && args.at("centerline").is_array() &&
            args.at("centerline").size() >= 2 && args.at("centerline").size() <= 64,
          "centerline must contain 2-64 points");
  std::vector<scadagent::Point> center;
  for (const auto& raw : args.at("centerline")) {
    const auto value = point(raw);
    require(center.empty() || center.back() != value, "centerline has consecutive duplicate points");
    center.push_back(value);
  }
  for (const auto *key : {"width", "gap", "layer", "maxSkew", "transitions"})
    require(args.contains(key), std::string("missing field: ") + key);
  const double width = number(args.at("width"), "width");
  const double gap = number(args.at("gap"), "gap");
  const double maxSkew = number(args.at("maxSkew"), "maxSkew");
  require(width > 0 && width <= 1000 && gap > 0 && gap <= 1000 && maxSkew >= 0,
          "invalid width, gap, or maxSkew");
  require(args.at("layer").is_number_integer() && args.at("layer") >= 1 && args.at("layer") <= 8,
          "layer must be an integer from 1 to 8");
  const int startLayer = args.at("layer").get<int>();
  const auto& transitionsJson = args.at("transitions");
  require(transitionsJson.is_array() && transitionsJson.size() <= 8,
          "transitions must have at most 8 items");
  require(transitionsJson.empty() || (args.contains("diameter") && args.contains("drill")),
          "transitions require via diameter and drill");
  double diameter = 0, drill = 0;
  if (!transitionsJson.empty()) {
    diameter = number(args.at("diameter"), "diameter");
    drill = number(args.at("drill"), "drill");
    require(diameter > 0 && drill > 0 && drill < diameter, "via requires 0 < drill < diameter");
  }

  struct Transition {
    std::size_t index;
    int layer;
    std::string kind;
  };
  std::vector<Transition> transitions;
  for (const auto& value : transitionsJson) {
    fields(value, {"index", "layer", "kind"}, "transition");
    require(value.contains("index") && value.at("index").is_number_integer(),
            "transition.index must be an integer");
    require(value.contains("layer") && value.at("layer").is_number_integer() && value.at("layer") >= 1 &&
              value.at("layer") <= 8,
            "transition.layer must be an integer from 1 to 8");
    require(value.at("index") >= 1 && value.at("index") <= center.size() - 2,
            "transition index must be an interior centerline point");
    const auto index = value.at("index").get<std::size_t>();
    require(transitions.empty() || transitions.back().index < index, "transition indexes must increase");
    const auto before = sub(center[index], center[index - 1]);
    const auto after = sub(center[index + 1], center[index]);
    require(
      std::abs(before[0] * after[1] - before[1] * after[0]) <= epsilon * norm(before) * norm(after) &&
        dot(before, after) > 0,
      "transition must be at a straight centerline point");
    const int targetLayer = value.at("layer").get<int>();
    const int currentLayer = transitions.empty() ? startLayer : transitions.back().layer;
    require(targetLayer != currentLayer, "transition must change copper layer");
    const std::string kind = value.value("kind", std::string("through"));
    require(kind == "through" || kind == "blind" || kind == "buried",
            "transition.kind must be through, blind or buried");
    transitions.push_back({.index = index, .layer = targetLayer, .kind = kind});
  }

  const double offsetDistance = (width + gap) / 2;
  const auto positive = offset(center, offsetDistance);
  const auto negative = offset(center, -offsetDistance);
  std::vector<std::vector<scadagent::Point>> posRuns, negRuns;
  std::vector<int> runLayers;
  std::size_t begin = 0;
  int currentLayer = startLayer;
  for (const auto& transition : transitions) {
    posRuns.emplace_back(positive.begin() + static_cast<std::ptrdiff_t>(begin),
                         positive.begin() + static_cast<std::ptrdiff_t>(transition.index + 1));
    negRuns.emplace_back(negative.begin() + static_cast<std::ptrdiff_t>(begin),
                         negative.begin() + static_cast<std::ptrdiff_t>(transition.index + 1));
    runLayers.push_back(currentLayer);
    begin = transition.index;
    currentLayer = transition.layer;
  }
  posRuns.emplace_back(positive.begin() + static_cast<std::ptrdiff_t>(begin), positive.end());
  negRuns.emplace_back(negative.begin() + static_cast<std::ptrdiff_t>(begin), negative.end());
  runLayers.push_back(currentLayer);
  const double spacing = minRunSpacing(posRuns, negRuns);
  require(spacing + epsilon >= width + gap, "pair spacing falls below width plus gap");

  const auto state = execute({{"action", "inspect"}, {"project", args.at("project")}});
  const auto& board = state.at("design").at("board");
  require(board.contains("layers") && board.at("layers").is_number_integer() &&
            board.at("layers") >= 2 && board.at("layers") <= 8,
          "pairroute requires a 2-8 layer board");
  const int layers = board.at("layers").get<int>();
  require(layers % 2 == 0, "pairroute requires an even layer count");
  require(startLayer <= layers, "start layer exceeds board layers");
  int priorSpanLayer = startLayer;
  for (const auto& transition : transitions) {
    require(transition.layer <= layers, "transition layer exceeds board");
    const int low = std::min(priorSpanLayer, transition.layer);
    const int high = std::max(priorSpanLayer, transition.layer);
    if (transition.kind == "blind")
      require((low == 1 && high < layers) || (low > 1 && high == layers),
              "blind transition must connect an outer layer to an inner layer");
    if (transition.kind == "buried")
      require(low > 1 && high < layers, "buried transition endpoints must both be inner layers");
    priorSpanLayer = transition.layer;
  }
  const auto expanded = scadagent::pcb(state.at("report").at("assembly")).at("expanded");
  const auto& pads = expanded.at("pads");
  endpointPad(pads, pNet, positive.front());
  endpointPad(pads, pNet, positive.back());
  endpointPad(pads, nNet, negative.front());
  endpointPad(pads, nNet, negative.back());

  const double thickness = board.value("thickness", 1.6);
  const double copperThickness = 0.035;
  const auto z = [&](int copperLayer) {
    if (copperLayer == 1) return thickness;
    if (copperLayer == layers) return -copperThickness;
    return thickness -
           static_cast<double>(copperLayer - 1) * thickness / static_cast<double>(layers - 1);
  };
  double verticalLength = 0;
  int priorLayer = startLayer;
  for (const auto& transition : transitions) {
    verticalLength +=
      transition.kind == "through" ? thickness : std::abs(z(transition.layer) - z(priorLayer));
    priorLayer = transition.layer;
  }
  const double positivePlanar = polyLength(positive);
  const double negativePlanar = polyLength(negative);
  const double positiveLength = positivePlanar + verticalLength;
  const double negativeLength = negativePlanar + verticalLength;
  const double skew = std::abs(positiveLength - negativeLength);
  require(skew <= maxSkew + epsilon, "differential pair exceeds maxSkew");

  std::set<std::string> desiredTraceIds, desiredViaIds;
  Json changes = Json::array();
  for (int lane = 0; lane < 2; ++lane) {
    const std::string& base = lane == 0 ? pId : nId;
    const std::string& net = lane == 0 ? pNet : nNet;
    const auto& runs = lane == 0 ? posRuns : negRuns;
    for (std::size_t i = 0; i < runs.size(); ++i) {
      const std::string traceId = i == 0 ? base : base + "_s" + std::to_string(i);
      require(traceId.size() <= 64, "generated trace ID exceeds 64 characters");
      require(desiredTraceIds.insert(traceId).second, "generated pair trace IDs collide");
      const Json trace{{"id", traceId},
                       {"net", net},
                       {"width", width},
                       {"layer", runLayers[i]},
                       {"points", jsonPoints(runs[i])}};
      changes.push_back({{"collection", "traces"}, {"id", traceId}, {"after", trace}});
    }
    for (std::size_t i = 0; i < transitions.size(); ++i) {
      const auto& transition = transitions[i];
      const std::string viaId = base + "_v" + std::to_string(transition.index);
      require(viaId.size() <= 64, "generated via ID exceeds 64 characters");
      require(desiredViaIds.insert(viaId).second, "generated pair via IDs collide");
      const auto position = runs[i].back();
      const int fromLayer =
        transition.kind == "through"
          ? 1
          : std::min(i == 0 ? startLayer : transitions[i - 1].layer, transition.layer);
      const int toLayer = transition.kind == "through"
                            ? layers
                            : std::max(i == 0 ? startLayer : transitions[i - 1].layer, transition.layer);
      const Json via{
        {"id", viaId},          {"net", net},     {"x", position[0]},        {"y", position[1]},
        {"diameter", diameter}, {"drill", drill}, {"kind", transition.kind}, {"fromLayer", fromLayer},
        {"toLayer", toLayer}};
      changes.push_back({{"collection", "vias"}, {"id", viaId}, {"after", via}});
    }
  }
  require(desiredTraceIds.size() == runLayers.size() * 2, "pair trace IDs collide");
  std::set<std::string> existingTraceIds, existingViaIds;
  for (const auto& item : board.value("traces", Json::array()))
    existingTraceIds.insert(idField(item, "id"));
  for (const auto& item : board.value("vias", Json::array())) existingViaIds.insert(idField(item, "id"));
  for (const auto& generated : desiredTraceIds)
    require(!existingTraceIds.contains(generated), "generated trace ID already exists: " + generated);
  for (const auto& generated : desiredViaIds)
    require(!existingViaIds.contains(generated), "generated via ID already exists: " + generated);

  double viaSpacing = std::numeric_limits<double>::infinity();
  for (const auto& transition : transitions) {
    const auto p = positive[transition.index];
    const auto n = negative[transition.index];
    viaSpacing = std::min(viaSpacing, norm(sub(p, n)) - diameter);
  }
  const double measuredGap = spacing - width;
  const double boardClearance = board.value("clearance", 0.2);
  if (!transitions.empty())
    require(viaSpacing + epsilon >= boardClearance, "paired via annular gap violates board clearance");

  const Json checks = args.contains("impedance") ? checkPairImpedance(args) : Json::array();
  auto output = execute({{"action", action},
                         {"project", args.at("project")},
                         {"expectedRevision", args.at("expectedRevision")},
                         {"changes", changes}});
  output["impedance"] = checks;
  output["changes"] = changes;
  output["transitions"] = transitionsJson;
  output["metrics"] = {{"positivePlanarLength", positivePlanar},
                       {"negativePlanarLength", negativePlanar},
                       {"verticalLength", verticalLength},
                       {"positiveLength", positiveLength},
                       {"negativeLength", negativeLength},
                       {"skew", skew},
                       {"spacing", spacing},
                       {"gap", measuredGap},
                       {"viaGap", transitions.empty() ? Json(nullptr) : Json(viaSpacing)},
                       {"vias", transitions.size() * 2}};
  return output;
}
}  // namespace scadagent::eda
