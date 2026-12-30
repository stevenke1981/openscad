#include "agent.h"
#include <string_view>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#ifdef OPENSCAD_AGENT_OCCT23
#include <occt23/geometry.hpp>
#endif

namespace scadagent {
namespace {

double cross(Point a, Point b, Point c)
{
  return (b[0] - a[0]) * (c[1] - a[1]) - (b[1] - a[1]) * (c[0] - a[0]);
}

double squaredDistance(Point a, Point b)
{
  const double dx = a[0] - b[0];
  const double dy = a[1] - b[1];
  return dx * dx + dy * dy;
}

bool onSegment(Point point, Point a, Point b)
{
  return cross(a, b, point) == 0.0 && point[0] >= std::min(a[0], b[0]) &&
         point[0] <= std::max(a[0], b[0]) && point[1] >= std::min(a[1], b[1]) &&
         point[1] <= std::max(a[1], b[1]);
}

bool segmentsIntersect(Point a, Point b, Point c, Point d)
{
  const double ab_c = cross(a, b, c);
  const double ab_d = cross(a, b, d);
  const double cd_a = cross(c, d, a);
  const double cd_b = cross(c, d, b);

  if (((ab_c > 0.0 && ab_d < 0.0) || (ab_c < 0.0 && ab_d > 0.0)) &&
      ((cd_a > 0.0 && cd_b < 0.0) || (cd_a < 0.0 && cd_b > 0.0))) {
    return true;
  }
  return (ab_c == 0.0 && onSegment(c, a, b)) || (ab_d == 0.0 && onSegment(d, a, b)) ||
         (cd_a == 0.0 && onSegment(a, c, d)) || (cd_b == 0.0 && onSegment(b, c, d));
}

double pointSegmentDistance(Point point, Point a, Point b)
{
  const double dx = b[0] - a[0];
  const double dy = b[1] - a[1];
  const double lengthSquared = dx * dx + dy * dy;
  const double dot = (point[0] - a[0]) * dx + (point[1] - a[1]) * dy;
  if (dot <= 0.0 || lengthSquared == 0.0) return std::sqrt(squaredDistance(point, a));
  if (dot >= lengthSquared) return std::sqrt(squaredDistance(point, b));
  const double t = dot / lengthSquared;
  Point projection{a[0] + t * dx, a[1] + t * dy};
#ifdef OPENSCAD_AGENT_OCCT23
  // Only interior projections need curve evaluation. Endpoints are already exact.
  static const auto axis = occt23::Axis::bezier(1);
  if (axis) {
    std::vector<occt23::Vec3> poles{{.x = a[0], .y = a[1], .z = 0.0}, {.x = b[0], .y = b[1], .z = 0.0}};
    if (auto curve = occt23::Curve::make(*axis, std::move(poles))) {
      if (const auto sample = curve->evaluate(t)) projection = {sample->point.x, sample->point.y};
    }
  }
#endif
  return std::sqrt(squaredDistance(point, projection));
}
}  // namespace

double segmentDistance(Point a, Point b, Point c, Point d)
{
  if (a == b) return pointSegmentDistance(a, c, d);
  if (c == d) return pointSegmentDistance(c, a, b);
  if (segmentsIntersect(a, b, c, d)) return 0.0;
  return std::min({pointSegmentDistance(a, c, d), pointSegmentDistance(b, c, d),
                   pointSegmentDistance(c, a, b), pointSegmentDistance(d, a, b)});
}
std::string_view geometryBackend()
{
#ifdef OPENSCAD_AGENT_OCCT23
  return "OCCT23Geometry";
#else
  return "native";
#endif
}

}  // namespace scadagent
