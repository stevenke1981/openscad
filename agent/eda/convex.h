#pragma once

#include "agent.h"
#include "pads/pads.h"

#include <array>
#include <optional>
#include <vector>

// Builds the convex shapes of pads.h from outlines with corners, arcs and curves. Lengths are mm.
// A curved boundary becomes straight segments that never lie inside the true copper and at most
// curveError outside of it.
namespace scadagent::eda {

constexpr double curveError = 0.005;

// Circular arc. Angles are radians, a positive sweep turns counterclockwise.
struct Arc {
  Point center{};
  double radius = 0, start = 0, sweep = 0;
};

// The arc from start over mid to end. Equal ends give the full circle with mid opposite. Empty if the
// three points lie on a line.
std::optional<Arc> arcThrough(Point start, Point mid, Point end);

// Points between the two ends of an arc on the boundary of a filled outline. `bulges`: the copper is on
// the side of the centre, so the segments have to stay outside of the circle.
void appendArc(std::vector<Point>& outline, const Arc& arc, bool bulges);

// Points of a cubic Bezier curve after its start, no segment farther than `tolerance` from the curve.
void appendCurve(std::vector<Point>& line, const std::array<Point, 4>& curve, double tolerance);

// Arc drawn with a round pen of radius `half`.
struct Stroke {
  Arc arc{};
  double half = 0;
};
// Copper of all arcs of a pad. Arcs around one centre are merged into ring sectors, which keeps the
// number of shapes small when concentric arcs paint a wide ring.
std::vector<pads::Shape> strokes(const std::vector<Stroke>& arcs);

// Area of a polygon widened by `radius`, as convex counterclockwise pieces of at most 128 points on the
// 1 nm grid. Edges may touch and overlap (keyhole outlines) and may run either way. An outline without
// area leaves only the widened edges. Throws std::invalid_argument if the outline crosses itself.
std::vector<pads::Shape> filled(const std::vector<Point>& outline, double radius);

// Turns counterclockwise by `degrees`, then moves by `offset`. The result is convex on the 1 nm grid.
pads::Shape placed(const pads::Shape& shape, double degrees, Point offset);

// True if `inner` with its radius lies inside the convex shape `outer`.
bool covers(const pads::Shape& outer, const pads::Shape& inner);

}  // namespace scadagent::eda
