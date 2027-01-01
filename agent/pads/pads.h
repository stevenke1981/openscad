#pragma once

#include "agent.h"

#include <array>
#include <compare>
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
namespace scadagent::pads {

using Segment = std::pair<Point, Point>;

struct Outline {
  Point center{};
  double width = 0, height = 0, corner = 0, rotation = 0;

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
Core core(const Outline& shape);
bool inBounds(const Outline& shape, double width, double height);
// Distance of two cores without their radii. 0 if they touch or one lies inside the other.
double coreDistance(const std::vector<Segment>& a, bool aFilled, const std::vector<Segment>& b,
                    bool bFilled);

// One segment and radius that enclose the pad. Routers use it as an obstacle. Exact for circles and
// ovals, and (sqrt(2)-1)/2 of the shorter side too wide for rectangles.
struct Capsule {
  Point a{}, b{};
  double radius = 0;
};
Capsule capsule(const Json& pad);

// 2D OpenSCAD shape with a trailing semicolon, widened by `grow` on every side.
std::string scad(const Outline& shape, double grow = 0);

// Gerber aperture. Circles keep the C aperture. Key order equals the order of the circle diameters.
struct Aperture {
  double width = 0, height = 0, corner = 0, rotation = 0;
  auto operator<=>(const Aperture&) const = default;
};
Aperture aperture(const Outline& shape, double grow = 0);
Aperture roundAperture(double diameter);
// Complete %..*% blocks, one per line: C, R, O or a macro with its use.
std::string apertureText(int code, const Aperture& shape);

// Unplated holes of custom footprints: board "drills" [{"name","x","y","diameter"}]. They cut every
// layer and carry no copper and no net.
struct Hole {
  std::string name;
  Point center{};
  double diameter = 0;
};
std::vector<Hole> unplated(const Json& board);

// For modules that only model round plated pads. Throws and names the first other pad.
void requireRound(const Json& board, std::string_view module);

}  // namespace scadagent::pads
