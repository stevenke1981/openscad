#pragma once

#include "agent.h"

#include <array>
#include <compare>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// Copper outlines of board pads, shared by DRC, SCAD, Gerber and the routers.
//
// A pad without "outline" is a circle with "diameter". Other pads carry
//   "outline": {"width","height","corner","rotation"}   mm, degrees counterclockwise, board Y up
// and "diameter" holds the smallest enclosing circle, so code that only knows circles never
// underestimates the copper. Rectangle: corner 0. Oval: corner = half of the shorter side.
//
// Any other copper, also copper that is offset from the pad position, is a union of convex shapes:
//   "outline": {"shapes": [{"points": [[x,y],..], "radius": r}, ..]}
// Each shape is the convex polygon (or one point, or two ends of a line) widened by radius. The points
// are mm relative to the pad's x and y in final board orientation. The pad position must lie on copper,
// because traces end there. "diameter" is twice the largest distance from the position to copper.
//
// Holes: "drill" is the diameter, or the width of a slot with
//   "oblong": {"length","rotation"}   length over both round ends, centred on the pad position
namespace scadagent::pads {

using Segment = std::pair<Point, Point>;

// Convex polygon, line or point widened by a radius.
struct Shape {
  std::vector<Point> points;
  double radius = 0;
  auto operator<=>(const Shape&) const = default;
};

struct Outline {
  Point center{};
  double width = 0, height = 0, corner = 0, rotation = 0;
  // Relative to the centre. Not empty only for the general form. Then width and height are twice the
  // largest reach along each axis, corner and rotation are 0.
  std::vector<Shape> shapes{};

  bool round() const;
  double narrow() const { return width < height ? width : height; }
  double enclosing() const;  // diameter of the smallest enclosing circle
  Point extent() const;      // half width and half height of the axis-aligned bounds
};

// Reads and validates one expanded pad. The rotation is reduced to [0,180), quarter turns swap the
// sides, and a full circle has rotation 0, so equal copper has equal values.
Outline outline(const Json& pad);
Outline normalized(Outline shape);

// Every outline is a point, segment or rectangle (the core) widened by a radius.
struct Core {
  std::vector<Segment> edges;
  double radius = 0;
  bool filled = false;  // edges enclose copper, clockwise or counterclockwise
};
Core core(const Outline& shape);  // throws if the outline has more than one shape

// Copper of every kind of pad in board coordinates.
std::vector<Shape> shapes(const Outline& shape);
// Smallest copper to copper gap. Negative or 0 if they touch.
double gap(const std::vector<Shape>& a, const std::vector<Shape>& b);
// How deep the hole with this axis lies inside one shape: distance from the axis to the copper edge.
// Less than the hole radius means that the hole breaks out. Never overestimates.
double depth(const std::vector<Shape>& copper, const Segment& axis);
bool inBounds(const Outline& shape, double width, double height);
// Distance of two cores without their radii. 0 if they touch or one lies inside the other.
double coreDistance(const std::vector<Segment>& a, bool aFilled, const std::vector<Segment>& b,
                    bool bFilled);

// One segment and radius that enclose the pad. Routers use it as an obstacle. Exact for circles and
// ovals, and (sqrt(2)-1)/2 of the shorter side too wide for rectangles. Pads with shapes give one
// capsule for each shape.
struct Capsule {
  Point a{}, b{};
  double radius = 0;
};
std::vector<Capsule> capsules(const Json& pad);

// 2D OpenSCAD shape with a trailing semicolon, widened by `grow` on every side.
std::string scad(const Outline& shape, double grow = 0);

// Gerber aperture. Circles keep the C aperture. Key order equals the order of the circle diameters.
// A pad with shapes sets only `shapes`: relative to the flash, on the nanometre grid, without doubles
// and in one order, so that equal copper gives equal apertures.
struct Aperture {
  double width = 0, height = 0, corner = 0, rotation = 0;
  std::vector<Shape> shapes{};
  auto operator<=>(const Aperture&) const = default;
};
Aperture aperture(const Outline& shape, double grow = 0);
Aperture roundAperture(double diameter);
// Complete %..*% blocks: C, R, O or a macro with its use.
std::string apertureText(int code, const Aperture& shape);

struct Hole {
  std::string name;
  Point center{};
  double diameter = 0;  // width of a slot
  double length = 0;    // over both ends, equal to the diameter for a round hole
  double rotation = 0;  // degrees, 0 for a round hole
  std::string net{};    // copper of this net may touch an unplated hole

  bool slot() const { return length > diameter; }
  Segment axis() const;  // centres of the two round ends
};
// Turned parts have positions on the 0.0001 mm grid, so pads that touch in the footprint can end up this
// far apart. Pads of one net within it are connected.
inline constexpr double gridGap = 1.5e-4;
// Copper up to the edge of an unplated hole, with the outward error of approximated arcs. Copper that
// reaches further into the hole does not abut.
bool abuts(const std::vector<Shape>& copper, const Hole& hole);
// Plated hole of a pad, if it has one.
std::optional<Hole> hole(const Json& pad);
// The hole itself: a circle, or the two round ends of a slot.
Shape bore(const Hole& hole);

// Counterclockwise convex polygon of the shape widened by radius + grow, with `turn` segments on a full
// circle. around: it contains the exact outline, with arcs at most radius * (1/cos(pi/turn) - 1)
// outside. within: it lies inside, at most radius * (1 - cos(pi/turn)) short of the arcs. Use around to
// keep clear of copper and within to rely on it.
enum class Fit { around, within };
std::vector<Point> polygon(const Shape& shape, double grow, Fit fit, int turn = 32);
// The copper of both shares an area, so it is one piece. Touching edges or corners do not count.
bool overlaps(const Shape& a, const Shape& b);
// Unplated holes of custom footprints: board "drills" [{"name","x","y","diameter","oblong"?,"net"?}].
// They cut every layer. "net" names the copper ring around the hole, which is a pair of pads of its own.
std::vector<Hole> unplated(const Json& board);

// For modules that only model round plated pads. Throws and names the first other pad.
void requireRound(const Json& board, std::string_view module);

}  // namespace scadagent::pads
