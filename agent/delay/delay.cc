#include "delay.h"

#include "../eda/project.h"
#include "../meander/meander.h"
#include "agent.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

using Point = std::array<double, 2>;

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::invalid_argument(message);
}

double finiteNumber(const Json& value, const std::string& label)
{
  require(value.is_number(), label + " must be numeric");
  const double number = value.get<double>();
  require(std::isfinite(number), label + " must be finite");
  return number;
}

double numericField(const Json& object, const char *key, double fallback, bool optional = false)
{
  if (!object.contains(key)) {
    require(optional, std::string("missing ") + key);
    return fallback;
  }
  return finiteNumber(object.at(key), key);
}

std::string identifier(const Json& object, const char *key)
{
  require(object.contains(key) && object.at(key).is_string(), std::string("missing string ") + key);
  const std::string value = object.at(key).get<std::string>();
  require(!value.empty() && value.size() <= 64 &&
            value.find_first_not_of(
              "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-") == std::string::npos,
          std::string(key) + " must be a 1-64 byte ASCII identifier");
  return value;
}

Point readPoint(const Json& value, const std::string& context)
{
  require(value.is_array() && value.size() == 2, context + " must be [x,y]");
  const Point result{finiteNumber(value[0], context), finiteNumber(value[1], context)};
  require(std::abs(result[0]) <= 1'000'000 && std::abs(result[1]) <= 1'000'000,
          context + " coordinate is outside +/-1000000");
  return result;
}

double distance(Point a, Point b)
{
  return std::hypot(a[0] - b[0], a[1] - b[1]);
}

struct Segment {
  std::string id;
  int order = 0;
  int layer = 0;
  double length = 0;
  Point first{};
  Point last{};
};

struct Via {
  std::string id;
  int order = 0;
  int from = 0;
  int to = 0;
  Point at{};
};

int suffixIndex(const std::string& id, const std::string& prefix)
{
  require(id.starts_with(prefix), "route item does not match branch ID");
  const auto suffix = id.substr(prefix.size());
  require(!suffix.empty() && suffix.size() <= 8 &&
            std::ranges::all_of(suffix, [](unsigned char c) { return c >= '0' && c <= '9'; }),
          "pairroute IDs need a numeric segment/via suffix");
  int index = 0;
  for (const char digit : suffix) {
    require(index <= 100'000, "pairroute ID suffix is too large");
    index = index * 10 + (digit - '0');
  }
  return index;
}

bool segmentOrder(const std::string& id, const std::string& base, int& order)
{
  if (id == base) {
    order = 0;
    return true;
  }
  const auto prefix = base + "_s";
  if (!id.starts_with(prefix)) return false;
  order = suffixIndex(id, prefix);
  return true;
}

bool viaOrder(const std::string& id, const std::string& base, int& order)
{
  const auto prefix = base + "_v";
  if (!id.starts_with(prefix)) return false;
  order = suffixIndex(id, prefix);
  return true;
}

std::vector<Point> tracePoints(const Json& trace, const std::string& id)
{
  require(trace.contains("points") && trace.at("points").is_array() && trace.at("points").size() >= 2 &&
            trace.at("points").size() <= 256,
          "trace " + id + " requires 2-256 points");
  std::vector<Point> result;
  for (const auto& item : trace.at("points")) result.push_back(readPoint(item, "trace " + id));
  double length = 0;
  for (std::size_t i = 1; i < result.size(); ++i) length += distance(result[i - 1], result[i]);
  require(std::isfinite(length) && length > 0 && length <= 1'000'000,
          "trace " + id + " has invalid or unbounded length");
  return result;
}

struct Branch {
  std::string id;
  std::string net;
  double packagePs = 0;
  std::vector<Segment> segments;
  std::vector<Via> vias;
  double copperMm = 0;
  double viaPs = 0;
  double totalPs = 0;
};

Branch readBranch(const Json& request, const Json& board, int boardLayers,
                  const std::map<int, double>& speed, double viaDelayPs)
{
  Branch branch;
  branch.id = identifier(request, "id");
  branch.net = identifier(request, "net");
  branch.packagePs = numericField(request, "packageDelayPs", 0, true);
  require(branch.packagePs >= 0 && branch.packagePs <= 1e9, "packageDelayPs must be in [0,1e9]");
  for (const auto& trace : board.value("traces", Json::array())) {
    if (!trace.is_object() || !trace.contains("id") || !trace.at("id").is_string()) continue;
    int order = 0;
    if (!segmentOrder(trace.at("id").get<std::string>(), branch.id, order)) continue;
    require(trace.contains("net") && trace.at("net") == branch.net,
            "pair branch trace has a different net");
    require(trace.contains("layer") && trace.at("layer").is_number_integer(),
            "pair branch trace is missing its layer");
    const int layer = trace.at("layer").get<int>();
    require(layer >= 1 && layer <= boardLayers && speed.contains(layer),
            "layerPropagation must define every routed copper layer");
    const auto points = tracePoints(trace, trace.at("id").get<std::string>());
    Segment segment{.id = trace.at("id").get<std::string>(),
                    .order = order,
                    .layer = layer,
                    .length = 0,
                    .first = points.front(),
                    .last = points.back()};
    for (std::size_t i = 1; i < points.size(); ++i) segment.length += distance(points[i - 1], points[i]);
    branch.copperMm += segment.length;
    branch.segments.push_back(std::move(segment));
  }
  require(!branch.segments.empty(), "no routed traces found for branch " + branch.id);
  std::ranges::sort(branch.segments,
                    [](const Segment& a, const Segment& b) { return a.order < b.order; });
  for (std::size_t i = 0; i < branch.segments.size(); ++i)
    require(std::cmp_equal(branch.segments[i].order, i), "pair branch segment IDs are not contiguous");

  for (const auto& item : board.value("vias", Json::array())) {
    if (!item.is_object() || !item.contains("id") || !item.at("id").is_string()) continue;
    int order = 0;
    if (!viaOrder(item.at("id").get<std::string>(), branch.id, order)) continue;
    require(item.contains("net") && item.at("net") == branch.net, "pair branch via has a different net");
    int from = 1, to = boardLayers;
    const bool hasFrom = item.contains("fromLayer"), hasTo = item.contains("toLayer");
    require(hasFrom == hasTo, "via must specify both fromLayer and toLayer");
    if (hasFrom) {
      require(item.at("fromLayer").is_number_integer() && item.at("toLayer").is_number_integer(),
              "via layer span must use integers");
      from = item.at("fromLayer").get<int>();
      to = item.at("toLayer").get<int>();
    }
    require(from >= 1 && to >= 1 && from <= boardLayers && to <= boardLayers && from != to,
            "via has an invalid layer span");
    const Point at{finiteNumber(item.at("x"), "via.x"), finiteNumber(item.at("y"), "via.y")};
    branch.vias.push_back(
      {.id = item.at("id").get<std::string>(), .order = order, .from = from, .to = to, .at = at});
  }
  std::ranges::sort(branch.vias, [](const Via& a, const Via& b) { return a.order < b.order; });
  require(branch.vias.size() + 1 == branch.segments.size(),
          "pair branch via/segment sequence is incomplete");
  for (std::size_t i = 0; i < branch.vias.size(); ++i) {
    const auto& via = branch.vias[i];
    const auto& before = branch.segments[i];
    const auto& after = branch.segments[i + 1];
    // Via suffixes are centerline vertex indices and may skip vertices.
    require(via.order > 0 && (i == 0 || via.order > branch.vias[i - 1].order),
            "pair branch via indices must increase");
    require(distance(before.last, after.first) <= 1e-6 && distance(via.at, before.last) <= 1e-6,
            "pair branch traces and via do not form a continuous route");
    require(before.layer >= std::min(via.from, via.to) && before.layer <= std::max(via.from, via.to) &&
              after.layer >= std::min(via.from, via.to) && after.layer <= std::max(via.from, via.to),
            "via layer span does not connect its adjacent traces");
    require(before.layer != after.layer, "via does not change the signal layer");
    // A through barrel can extend beyond the signal path. The unused stub
    // is not an additional series delay in this propagation model.
    branch.viaPs += static_cast<double>(std::abs(after.layer - before.layer)) * viaDelayPs;
  }
  branch.totalPs = branch.packagePs + branch.viaPs;
  for (const auto& segment : branch.segments) branch.totalPs += segment.length * speed.at(segment.layer);
  require(std::isfinite(branch.totalPs) && branch.totalPs <= 1e12,
          "calculated branch delay is unbounded");
  return branch;
}

Json branchJson(const Branch& branch)
{
  Json layers = Json::array();
  for (const auto& segment : branch.segments)
    layers.push_back({{"traceId", segment.id}, {"layer", segment.layer}, {"lengthMm", segment.length}});
  return {{"id", branch.id},
          {"net", branch.net},
          {"copperLengthMm", branch.copperMm},
          {"viaDelayPs", branch.viaPs},
          {"packageDelayPs", branch.packagePs},
          {"totalDelayPs", branch.totalPs},
          {"segments", std::move(layers)}};
}

}  // namespace

Json delay(const Json& args)
{
  require(args.is_object(), "delay arguments must be an object");
  const std::set<std::string> allowed{"action",     "project",     "expectedRevision",
                                      "positive",   "negative",    "layerPropagation",
                                      "viaDelayPs", "tolerancePs", "pitch",
                                      "side",       "segment",     "maxAmplitude"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    require(allowed.contains(key), "unexpected delay field: " + key);
  }
  require(args.contains("action") && args.at("action").is_string(), "delay action is required");
  const std::string action = args.at("action").get<std::string>();
  require(action == "preview" || action == "apply", "delay action must be preview or apply");
  require(args.contains("project") && args.at("project").is_object() &&
            args.contains("expectedRevision") && args.at("expectedRevision").is_number_integer(),
          "delay requires project and expectedRevision");
  require(args.contains("positive") && args.at("positive").is_object() && args.contains("negative") &&
            args.at("negative").is_object(),
          "delay requires positive and negative branch objects");
  const auto expected = args.at("expectedRevision").get<std::int64_t>();
  require(expected >= 0, "expectedRevision must be nonnegative");
  require(args.contains("layerPropagation") && args.at("layerPropagation").is_array() &&
            !args.at("layerPropagation").empty() && args.at("layerPropagation").size() <= 8,
          "layerPropagation must contain 1-8 layer speed entries");
  std::map<int, double> speed;
  for (const auto& entry : args.at("layerPropagation")) {
    require(entry.is_object() && entry.contains("layer") && entry.at("layer").is_number_integer(),
            "each layerPropagation entry requires integer layer and psPerMm");
    const int layer = entry.at("layer").get<int>();
    const double value = numericField(entry, "psPerMm", 0);
    require(layer >= 1 && layer <= 8 && value > 0 && value <= 1e6,
            "layerPropagation layer or psPerMm is outside its bounded range");
    require(speed.emplace(layer, value).second, "layerPropagation contains a duplicate layer");
  }
  const double viaDelayPs = numericField(args, "viaDelayPs", 0);
  const double tolerancePs = numericField(args, "tolerancePs", 0);
  const double pitch = numericField(args, "pitch", 0);
  require(viaDelayPs >= 0 && viaDelayPs <= 1e6, "viaDelayPs must be in [0,1000000]");
  require(tolerancePs > 0 && tolerancePs <= 1e6, "tolerancePs must be in (0,1000000]");
  require(pitch > 0 && pitch <= 1000, "pitch must be in (0,1000]");
  const std::string positiveId = identifier(args.at("positive"), "id");
  const std::string negativeId = identifier(args.at("negative"), "id");
  const std::string positiveNet = identifier(args.at("positive"), "net");
  const std::string negativeNet = identifier(args.at("negative"), "net");
  require(positiveId != negativeId && positiveNet != negativeNet,
          "differential branches must have distinct IDs and nets");

  const Json inspected = execute({{"action", "inspect"}, {"project", args.at("project")}});
  require(inspected.at("revision") == expected,
          "stale EDA revision; inspect the latest project and preview again");
  require(inspected.at("valid") == true, "delay requires a project with clean DRC/ERC");
  const Json& board = inspected.at("design").at("board");
  require(board.contains("layers") && board.at("layers").is_number_integer(),
          "board layer count is missing");
  const int boardLayers = board.at("layers").get<int>();
  require(boardLayers >= 1 && boardLayers <= 8, "board layer count must be 1-8");
  Branch positive = readBranch(args.at("positive"), board, boardLayers, speed, viaDelayPs);
  Branch negative = readBranch(args.at("negative"), board, boardLayers, speed, viaDelayPs);
  const double beforeSkew = positive.totalPs - negative.totalPs;

  Json result = inspected;
  Json resultChanges = Json::array();
  std::string adjustedSide;
  std::string adjustedTrace;
  double addedLength = 0;
  Json meanderMetrics = nullptr;
  if (std::abs(beforeSkew) > tolerancePs) {
    const Branch& fast = beforeSkew > 0 ? negative : positive;
    std::vector<Segment> candidates = fast.segments;
    std::ranges::sort(candidates,
                      [](const Segment& a, const Segment& b) { return a.length > b.length; });
    bool found = false;
    std::string lastError;
    for (const auto& candidate : candidates) {
      const double need = std::abs(beforeSkew) / speed.at(candidate.layer);
      const double currentLength = candidate.length;
      const double targetLength = currentLength + need;
      Json request{{"action", "preview"},          {"project", args.at("project")},
                   {"expectedRevision", expected}, {"traceId", candidate.id},
                   {"targetLength", targetLength}, {"pitch", pitch}};
      for (const auto *optional : {"side", "segment", "maxAmplitude"})
        if (args.contains(optional)) request[optional] = args.at(optional);
      try {
        const Json preview = meander(request);
        const Json& afterTrace = preview.at("trace");
        double afterLength = 0;
        const auto points = tracePoints(afterTrace, candidate.id);
        for (std::size_t i = 1; i < points.size(); ++i)
          afterLength += distance(points[i - 1], points[i]);
        const double actualAddedDelay = (afterLength - currentLength) * speed.at(candidate.layer);
        if (std::abs(actualAddedDelay - std::abs(beforeSkew)) > tolerancePs) {
          lastError = "meander length quantization exceeds tolerancePs";
          continue;
        }
        const Json& changes = preview.at("changes");
        require(changes.is_array() && changes.size() == 1,
                "meander preview must contain one trace change");
        if (action == "apply") {
          result = execute({{"action", "apply"},
                            {"project", args.at("project")},
                            {"expectedRevision", expected},
                            {"changes", changes}});
          require(result.at("valid") == true, "delay adjustment rejected by final DRC/ERC");
        } else {
          result = preview;
        }
        resultChanges = changes;
        adjustedSide = fast.id == positive.id ? "positive" : "negative";
        adjustedTrace = candidate.id;
        addedLength = afterLength - currentLength;
        meanderMetrics = preview.at("meander");
        found = true;
        break;
      } catch (const std::exception& error) {
        lastError = error.what();
      }
    }
    require(found, "delay target is unreachable on available pair traces: " + lastError);
    Branch& adjusted = adjustedSide == "positive" ? positive : negative;
    const auto segment = std::ranges::find_if(
      adjusted.segments, [&](const Segment& item) { return item.id == adjustedTrace; });
    require(segment != adjusted.segments.end(), "internal delay trace selection failed");
    segment->length += addedLength;
    adjusted.copperMm += addedLength;
    adjusted.totalPs += addedLength * speed.at(segment->layer);
  }
  const double afterSkew = positive.totalPs - negative.totalPs;
  require(std::abs(afterSkew) <= tolerancePs + 1e-8,
          "delay adjustment cannot meet requested tolerancePs");
  Json metrics{
    {"positive", branchJson(positive)}, {"negative", branchJson(negative)},
    {"skewBeforePs", beforeSkew},       {"skewAfterPs", afterSkew},
    {"tolerancePs", tolerancePs},       {"adjustedSide", adjustedSide.empty() ? "none" : adjustedSide},
    {"traceId", adjustedTrace},         {"addedLengthMm", addedLength}};
  if (!meanderMetrics.is_null()) metrics["meander"] = std::move(meanderMetrics);
  result["changes"] = std::move(resultChanges);
  result["delay"] = std::move(metrics);
  return result;
}

}  // namespace scadagent::eda
