#include "eda/convex.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>
#include "agent.h"
#include "pads/pads.h"

namespace scadagent::eda {
namespace {

constexpr double pi = std::numbers::pi;
constexpr double turn = 2 * pi;
constexpr double reach = 500;  // mm, keeps cross products of grid points inside 64 bits
constexpr std::size_t shapePoints = 128;
constexpr std::size_t outlinePoints = 4096;
// Twice the area in square nanometres below which a piece is rounding noise.
constexpr std::int64_t sliver = 4000;

double wrap(double angle)
{
  angle = std::fmod(angle, turn);
  return angle < 0 ? angle + turn : angle;
}

Point polar(Point center, double radius, double angle)
{
  return {center[0] + radius * std::cos(angle), center[1] + radius * std::sin(angle)};
}

// Largest angle of one segment if its ends lie `over` outside of a circle and its middle as far inside.
double segmentAngle(double radius, double over)
{
  const double ratio = std::clamp((radius - over) / (radius + over), -1.0, 1.0);
  return std::min(pi / 2, 2 * std::acos(ratio));
}
// Largest angle of a chord that leaves the circle by at most `error`.
double chordAngle(double radius, double error)
{
  return radius <= error ? pi / 2 : std::min(pi / 2, 2 * std::acos(1 - error / radius));
}
// Largest angle between two tangent points whose corner stays within `error` of the circle.
double tangentAngle(double radius, double error)
{
  return std::min(pi / 2, 2 * std::acos(radius / (radius + error)));
}
int steps(double sweep, double limit)
{
  return std::max(1, static_cast<int>(std::ceil(std::abs(sweep) / limit - 1e-9)));
}

// Grid points. Predicates on them are exact.
struct Dot {
  std::int64_t x = 0, y = 0;
  auto operator<=>(const Dot&) const = default;
};
using Ring = std::vector<Dot>;

Dot snap(Point p)
{
  if (!(std::abs(p[0]) <= reach && std::abs(p[1]) <= reach))
    throw std::invalid_argument("the copper reaches farther than 500 mm from the pad");
  return {.x = std::llround(p[0] * 1e6), .y = std::llround(p[1] * 1e6)};
}
Point metric(Dot p)
{
  return {static_cast<double>(p.x) / 1e6, static_cast<double>(p.y) / 1e6};
}

std::int64_t orient(Dot a, Dot b, Dot c)
{
  return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
}
int sign(std::int64_t value)
{
  return (value > 0) - (value < 0);
}

// Twice the signed area. Partial sums may wrap, the result fits.
std::int64_t area(const Ring& ring)
{
  std::uint64_t sum = 0;
  for (std::size_t i = 2; i < ring.size(); ++i)
    sum += static_cast<std::uint64_t>(orient(ring[0], ring[i - 1], ring[i]));
  return static_cast<std::int64_t>(sum);
}

bool crosses(Dot a, Dot b, Dot c, Dot d)
{
  return sign(orient(a, b, c)) * sign(orient(a, b, d)) < 0 &&
         sign(orient(c, d, a)) * sign(orient(c, d, b)) < 0;
}

// The segment a-b enters the inside of the counterclockwise triangle.
bool enters(Dot a, Dot b, const std::array<Dot, 3>& t)
{
  for (std::size_t i = 0; i < 3; ++i)
    if (orient(t.at(i), t.at((i + 1) % 3), a) <= 0 && orient(t.at(i), t.at((i + 1) % 3), b) <= 0)
      return false;
  bool left = false, right = false;
  for (const auto& corner : t) {
    const auto side = orient(a, b, corner);
    left = left || side > 0;
    right = right || side < 0;
  }
  return left && right;
}

// Ear clipping of a counterclockwise weakly simple polygon.
std::vector<Ring> triangles(const Ring& ring)
{
  const std::size_t size = ring.size();
  std::vector<std::size_t> next(size), previous(size);
  for (std::size_t i = 0; i < size; ++i) {
    next[i] = (i + 1) % size;
    previous[i] = (i + size - 1) % size;
  }
  std::size_t left = size, at = 0, idle = 0;
  const auto drop = [&](std::size_t i) {
    next[previous[i]] = next[i];
    previous[next[i]] = previous[i];
    --left;
  };
  std::vector<Ring> result;
  std::uint64_t covered = 0;
  while (left >= 3) {
    const std::size_t p = previous[at], n = next[at];
    const std::array<Dot, 3> ear{ring[p], ring[at], ring[n]};
    const auto size2 = orient(ear[0], ear[1], ear[2]);
    bool clip = size2 > 0;
    if (clip) {
      const auto low = [](std::int64_t a, std::int64_t b, std::int64_t c) {
        return std::min({a, b, c});
      };
      const auto high = [](std::int64_t a, std::int64_t b, std::int64_t c) {
        return std::max({a, b, c});
      };
      const Dot from{.x = low(ear[0].x, ear[1].x, ear[2].x), .y = low(ear[0].y, ear[1].y, ear[2].y)},
        to{.x = high(ear[0].x, ear[1].x, ear[2].x), .y = high(ear[0].y, ear[1].y, ear[2].y)};
      // Every edge except the two of the ear.
      for (std::size_t i = n; i != p && clip; i = next[i]) {
        const Dot a = ring[i], b = ring[next[i]];
        if (std::max(a.x, b.x) <= from.x || std::min(a.x, b.x) >= to.x || std::max(a.y, b.y) <= from.y ||
            std::min(a.y, b.y) >= to.y)
          continue;
        clip = !enters(a, b, ear);
      }
    }
    if (clip) {
      result.push_back({ear[0], ear[1], ear[2]});
      covered += static_cast<std::uint64_t>(size2);
    }
    // A straight or folded corner has no area and goes without a triangle.
    if (clip || size2 == 0) {
      drop(at);
      at = p;
      idle = 0;
      continue;
    }
    at = n;
    if (++idle > left) break;
  }
  if (left >= 3 || static_cast<std::int64_t>(covered) != area(ring))
    throw std::invalid_argument("the copper outline crosses or overlaps itself");
  return result;
}

// Removes corners without area. Keeps at least the two ends of a flat ring.
Ring corners(const Ring& ring)
{
  Ring result;
  for (const auto& p : ring) {
    while (result.size() > 1 && orient(result[result.size() - 2], result.back(), p) == 0)
      result.pop_back();
    if (result.empty() || result.back() != p) result.push_back(p);
  }
  while (result.size() > 2) {
    if (orient(result[result.size() - 2], result.back(), result.front()) == 0) result.pop_back();
    else if (orient(result.back(), result.front(), result[1]) == 0) result.erase(result.begin());
    else break;
  }
  return result;
}

// Hertel-Mehlhorn: removes diagonals while the union of the two neighbours stays convex.
std::vector<Ring> merged(std::vector<Ring> pieces)
{
  std::map<std::pair<Dot, Dot>, std::size_t> owner;
  const auto edges = [&](std::size_t i) {
    const auto& piece = pieces[i];
    for (std::size_t k = 0; k < piece.size(); ++k) owner[{piece[k], piece[(k + 1) % piece.size()]}] = i;
  };
  for (std::size_t i = 0; i < pieces.size(); ++i) edges(i);
  for (std::size_t i = 0; i < pieces.size(); ++i) {
    for (std::size_t k = 0; k < pieces[i].size(); ++k) {
      auto& piece = pieces[i];
      const Dot u = piece[k], w = piece[(k + 1) % piece.size()];
      const auto found = owner.find({w, u});
      if (found == owner.end() || found->second == i) continue;
      auto& other = pieces[found->second];
      const auto start = std::ranges::find(other, u);
      if (start == other.end() || piece.size() + other.size() - 2 > shapePoints) continue;
      Ring first = piece, second = other;
      std::ranges::rotate(first,
                          first.begin() + static_cast<std::ptrdiff_t>((k + 1) % piece.size()));  // w..u
      std::ranges::rotate(second, second.begin() + (start - other.begin()));                     // u..w
      if (second.back() != w || orient(first[first.size() - 2], u, second[1]) < 0 ||
          orient(second[second.size() - 2], w, first[1]) < 0)
        continue;
      first.insert(first.end(), second.begin() + 1, second.end() - 1);
      owner.erase({u, w});
      owner.erase({w, u});
      other.clear();
      piece = std::move(first);
      edges(i);
      k = static_cast<std::size_t>(-1);  // look at all edges of the larger piece again
    }
  }
  std::vector<Ring> result;
  for (auto& piece : pieces)
    if (!piece.empty()) result.push_back(std::move(piece));
  return result;
}

// The two ends of a ring that is almost a line.
Ring ends(const Ring& ring)
{
  const auto [low, high] = std::ranges::minmax(ring);
  return {low, high};
}

// Convex hull, counterclockwise and without straight corners.
Ring hull(Ring points)
{
  std::ranges::sort(points);
  const auto repeated = std::ranges::unique(points);
  points.erase(repeated.begin(), repeated.end());
  if (points.size() < 3) return points;
  Ring result;
  for (int pass = 0; pass < 2; ++pass) {
    const std::size_t base = result.size();
    for (const auto& p : points) {
      while (result.size() > base + 1 && orient(result[result.size() - 2], result.back(), p) <= 0)
        result.pop_back();
      result.push_back(p);
    }
    result.pop_back();
    std::ranges::reverse(points);
  }
  return result;
}

pads::Shape shape(const Ring& ring, double radius)
{
  pads::Shape result{.points = {}, .radius = radius};
  result.points.reserve(ring.size());
  for (const auto& p : ring) result.points.push_back(metric(p));
  return result;
}

// Convex pieces with more points than one shape may have become fans.
void append(std::vector<pads::Shape>& result, const Ring& ring, double radius)
{
  if (ring.size() <= shapePoints) {
    result.push_back(shape(ring, radius));
    return;
  }
  for (std::size_t from = 1; from + 1 < ring.size(); from += shapePoints - 2) {
    const std::size_t to = std::min(ring.size(), from + shapePoints - 1);
    Ring piece{ring[0]};
    piece.insert(piece.end(), ring.begin() + static_cast<std::ptrdiff_t>(from),
                 ring.begin() + static_cast<std::ptrdiff_t>(to));
    result.push_back(shape(piece, radius));
  }
}
}  // namespace

std::optional<Arc> arcThrough(Point start, Point mid, Point end)
{
  const double ax = mid[0] - start[0], ay = mid[1] - start[1], bx = end[0] - start[0],
               by = end[1] - start[1];
  if (std::hypot(bx, by) < 1e-6) {
    const Point center{(start[0] + mid[0]) / 2, (start[1] + mid[1]) / 2};
    const double radius = std::hypot(ax, ay) / 2;
    if (radius < 1e-6) return std::nullopt;
    return Arc{.center = center,
               .radius = radius,
               .start = std::atan2(start[1] - center[1], start[0] - center[0]),
               .sweep = turn};
  }
  if (std::abs(ax * by - ay * bx) / std::hypot(bx, by) < 1e-6) return std::nullopt;
  const double d = 2 * (ax * by - ay * bx), a = ax * ax + ay * ay, b = bx * bx + by * by;
  const Point center{start[0] + (by * a - ay * b) / d, start[1] + (ax * b - bx * a) / d};
  const auto angle = [&](Point p) { return std::atan2(p[1] - center[1], p[0] - center[0]); };
  const double from = angle(start), middle = wrap(angle(mid) - from), to = wrap(angle(end) - from);
  return Arc{.center = center,
             .radius = std::hypot(start[0] - center[0], start[1] - center[1]),
             .start = from,
             .sweep = middle <= to ? to : to - turn};
}

void appendArc(std::vector<Point>& outline, const Arc& arc, bool bulges)
{
  const int count =
    steps(arc.sweep, bulges ? tangentAngle(arc.radius, curveError) : chordAngle(arc.radius, curveError));
  const double step = arc.sweep / count;
  if (bulges) {
    // Corners of the tangents at the ends of each step. The first one touches the arc at its start.
    const double radius = arc.radius / std::cos(step / 2);
    for (int i = 0; i < count; ++i)
      outline.push_back(polar(arc.center, radius, arc.start + (i + 0.5) * step));
  } else {
    for (int i = 1; i < count; ++i)
      outline.push_back(polar(arc.center, arc.radius, arc.start + i * step));
  }
}

void appendCurve(std::vector<Point>& line, const std::array<Point, 4>& curve, double tolerance)
{
  struct Part {
    std::array<Point, 4> p;
    int depth;
  };
  std::vector<Part> open{{.p = curve, .depth = 0}};
  while (!open.empty()) {
    const auto [p, depth] = open.back();
    open.pop_back();
    // The curve stays inside the hull of its control points.
    if (depth >= 12 || (segmentDistance(p[1], p[1], p[0], p[3]) <= tolerance &&
                        segmentDistance(p[2], p[2], p[0], p[3]) <= tolerance)) {
      line.push_back(p[3]);
      continue;
    }
    const auto middle = [](Point a, Point b) { return Point{(a[0] + b[0]) / 2, (a[1] + b[1]) / 2}; };
    const Point ab = middle(p[0], p[1]), bc = middle(p[1], p[2]), cd = middle(p[2], p[3]),
                abc = middle(ab, bc), bcd = middle(bc, cd), half = middle(abc, bcd);
    open.push_back({.p = {half, bcd, cd, p[3]}, .depth = depth + 1});
    open.push_back({.p = {p[0], ab, abc, half}, .depth = depth + 1});
    if (open.size() + line.size() > outlinePoints)
      throw std::invalid_argument("a curve of the copper needs too many segments");
  }
}

std::vector<pads::Shape> strokes(const std::vector<Stroke>& arcs)
{
  std::vector<pads::Shape> result;
  const auto limit = [&] {
    if (result.size() > outlinePoints)
      throw std::invalid_argument("the arcs of the copper need too many segments");
  };
  std::vector<std::vector<Stroke>> groups;
  for (auto item : arcs) {
    if (item.arc.sweep < 0) {
      item.arc.start += item.arc.sweep;
      item.arc.sweep = -item.arc.sweep;
    }
    const auto same = std::ranges::find_if(groups, [&](const std::vector<Stroke>& group) {
      const auto& center = group.front().arc.center;
      return std::hypot(center[0] - item.arc.center[0], center[1] - item.arc.center[1]) < 1e-4;
    });
    if (same == groups.end()) groups.push_back({item});
    else same->push_back(item);
  }
  for (const auto& group : groups) {
    const Point center = group.front().arc.center;
    if (group.size() == 1) {
      const auto& [arc, half] = group.front();
      // Segment ends half of the error outside, segment middles at most as far inside.
      const double over = curveError / 2;
      const int count = steps(arc.sweep, segmentAngle(arc.radius, over));
      for (int i = 0; i < count; ++i) {
        result.push_back(
          {.points = {polar(center, arc.radius + over, arc.start + arc.sweep * i / count),
                      polar(center, arc.radius + over, arc.start + arc.sweep * (i + 1) / count)},
           .radius = half + over});
        limit();
      }
      continue;
    }
    // Round ends are exact discs. The bands between them are cut into angles with equal radii.
    std::vector<double> cuts;
    for (const auto& [arc, half] : group) {
      if (arc.sweep >= turn - 1e-9) continue;
      for (const double angle : {arc.start, arc.start + arc.sweep}) {
        result.push_back({.points = {polar(center, arc.radius, angle)}, .radius = half});
        cuts.push_back(wrap(angle));
      }
    }
    std::ranges::sort(cuts);
    const auto close = std::ranges::unique(cuts, [](double a, double b) { return b - a < 1e-7; });
    cuts.erase(close.begin(), close.end());
    if (cuts.empty()) cuts.push_back(0);
    cuts.push_back(cuts.front() + turn);
    struct Range {
      double from, to;
      std::vector<Point> radii;  // disjoint [inner, outer] of the painted ring parts
    };
    std::vector<Range> ranges;
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
      const double middle = (cuts[i] + cuts[i + 1]) / 2;
      std::vector<Point> radii;
      for (const auto& [arc, half] : group)
        if (arc.sweep >= turn - 1e-9 || wrap(middle - arc.start) <= arc.sweep)
          radii.push_back({std::max(0.0, arc.radius - half), arc.radius + half});
      std::ranges::sort(radii);
      std::vector<Point> joined;
      for (const auto& band : radii) {
        if (!joined.empty() && band[0] <= joined.back()[1] + 1e-9)
          joined.back()[1] = std::max(joined.back()[1], band[1]);
        else joined.push_back(band);
      }
      if (!ranges.empty() && ranges.back().to == cuts[i] && ranges.back().radii == joined)
        ranges.back().to = cuts[i + 1];
      else ranges.push_back({.from = cuts[i], .to = cuts[i + 1], .radii = std::move(joined)});
    }
    for (const auto& range : ranges)
      for (const auto& [inner, outer] : range.radii) {
        const bool pie = inner <= 1e-9;
        const double widest =
          std::min(pie ? pi / 2 : chordAngle(inner, curveError), 100 * tangentAngle(outer, curveError));
        const int count = steps(range.to - range.from, widest);
        const double span = (range.to - range.from) / count;
        for (int i = 0; i < count; ++i) {
          const double from = range.from + i * span, to = range.from + (i + 1) * span;
          std::vector<Point> points{pie ? center : polar(center, inner, from),
                                    polar(center, outer, from)};
          appendArc(points, {.center = center, .radius = outer, .start = from, .sweep = to - from},
                    true);
          points.push_back(polar(center, outer, to));
          if (!pie) points.push_back(polar(center, inner, to));
          result.push_back({.points = std::move(points), .radius = 0});
          limit();
        }
      }
  }
  return result;
}

std::vector<pads::Shape> filled(const std::vector<Point>& outline, double radius)
{
  Ring ring;
  for (const auto& p : outline) {
    const Dot dot = snap(p);
    if (ring.empty() || ring.back() != dot) ring.push_back(dot);
  }
  while (ring.size() > 1 && ring.back() == ring.front()) ring.pop_back();
  if (ring.empty()) return {};
  if (ring.size() > outlinePoints)
    throw std::invalid_argument("a copper outline has more than 4096 points");
  for (std::size_t i = 0; i < ring.size(); ++i)
    for (std::size_t j = i + 2; j < ring.size(); ++j)
      if (crosses(ring[i], ring[i + 1], ring[j], ring[(j + 1) % ring.size()]))
        throw std::invalid_argument("the copper outline crosses itself");

  std::vector<pads::Shape> result;
  const auto line = [&](Dot a, Dot b) {
    if (radius < 1e-6) return;
    result.push_back(shape(a == b ? Ring{a} : Ring{a, b}, radius));
  };
  Ring simple = corners(ring);
  if (simple.size() < 3 ||
      std::ranges::all_of(simple, [&](const Dot& p) { return orient(simple[0], simple[1], p) == 0; })) {
    for (std::size_t i = 0; i < ring.size(); ++i)
      if (i + 1 < ring.size() || ring.size() != 2) line(ring[i], ring[(i + 1) % ring.size()]);
    return result;
  }
  if (area(simple) < 0) std::ranges::reverse(simple);
  bool convex = true;
  for (std::size_t i = 0; i < simple.size(); ++i)
    convex =
      convex && orient(simple[i], simple[(i + 1) % simple.size()], simple[(i + 2) % simple.size()]) > 0;
  for (const auto& piece : convex ? std::vector<Ring>{simple} : merged(triangles(simple))) {
    const Ring clean = corners(piece);
    if (clean.size() >= 3 && std::abs(area(clean)) >= sliver) append(result, clean, radius);
    else line(ends(piece).front(), ends(piece).back());
  }
  return result;
}

pads::Shape placed(const pads::Shape& item, double degrees, Point offset)
{
  const double angle = degrees * pi / 180, c = std::cos(angle), s = std::sin(angle);
  Ring ring;
  ring.reserve(item.points.size());
  for (const auto& p : item.points)
    ring.push_back(snap({p[0] * c - p[1] * s + offset[0], p[0] * s + p[1] * c + offset[1]}));
  // Rounding may bend an almost straight corner inwards, so take the hull again.
  Ring outer = hull(ring);
  if (outer.size() > 2 && std::abs(area(outer)) < sliver) outer = ends(outer);
  // Round the radius up to the grid, but not because of binary noise.
  return shape(outer, std::ceil(item.radius * 1e6 - 1e-3) / 1e6);
}

bool covers(const pads::Shape& outer, const pads::Shape& inner)
{
  const auto& core = outer.points;
  return std::ranges::all_of(inner.points, [&](const Point& p) {
    double distance = std::numeric_limits<double>::infinity();
    bool inside = core.size() > 2;
    for (std::size_t i = 0; i < core.size(); ++i) {
      const Point &a = core[i], &b = core[(i + 1) % core.size()];
      distance = std::min(distance, segmentDistance(p, p, a, b));
      inside = inside && (b[0] - a[0]) * (p[1] - a[1]) - (b[1] - a[1]) * (p[0] - a[0]) >= 0;
    }
    return (inside ? -distance : distance) + inner.radius <= outer.radius + 1e-9;
  });
}

}  // namespace scadagent::eda
