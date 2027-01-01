#pragma once

#include "agent.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

// 3D body of a custom footprint, shared by the OpenSCAD preview and the B-Rep of `mechanical`.
//
// Everything is in the frame of the footprint: mm, board Y up, top view, z = 0 on the board surface that
// carries the part and positive away from it. A part on the bottom is this body turned by 180 degrees
// about Y (x -> -x, z -> -z), then rotated.
//
// A land with "mesh" (see mesh.h) is drawn from it. Otherwise a body is generated from "height":
//   package   box of the size of body "fab" (the F.Fab drawing), else of the reserved area. It rests on
//             the board, or stands a little above it when the part has surface pads
//   terminals surface pads below the package
//   leads     gull wings to surface pads outside it, pins through drilled pads
namespace scadagent::body {

struct Block {
  double x = 0, y = 0;          // centre
  double width = 0, depth = 0;  // along x and y before turning
  double low = 0, high = 0;
  double rotation = 0;  // degrees about the centre
};
// A gull wing: its side view, swept over its width. One solid, which OpenSCAD unites much faster than
// three boxes.
struct Wing {
  double x = 0, y = 0;  // where it leaves the package, middle of the width
  double rotation = 0;  // degrees, 0 points to +x
  double width = 0, reach = 0, neck = 0, sheet = 0, shoulder = 0;
};
// (outwards, up), counterclockwise.
std::array<std::array<double, 2>, 8> profile(const Wing& wing);

struct Cylinder {
  double x = 0, y = 0, diameter = 0, low = 0, high = 0;
};
// No two solids overlap except `mark`, which lies in the package, and pads that overlap each other.
struct Solids {
  Block package;
  std::vector<Wing> wings;     // gull wings
  std::vector<Block> metal;    // terminals, short leads, slot pins and bars to pins beside the package
  std::vector<Cylinder> pins;  // through drilled pads
  Cylinder mark;               // pin 1, flush with the top
};
// Needs "pads", "body" and "height" of a land.
Solids generate(const Json& land, double thickness);

struct Pose {
  double x = 0, y = 0, rotation = 0;
  bool bottom = false;
};
// OpenSCAD source of one placed part. Empty without "mesh" and "height".
std::string scad(const Json& land, const Pose& pose, double thickness);

// The room a part takes: its courtyard (land "body") together with its mesh or generated body. A part
// can be larger than its courtyard, and can reach through the board and out of its far side.
struct Occupied {
  double x = 0, y = 0, width = 0, height = 0;  // bounds in the frame of the footprint, as land "body"
  double below = 0;                            // past the far side of a board of this thickness
};
Occupied occupied(const Json& land, double thickness);

// How far the material over the points that `beyond` selects reaches under the surface carrying the
// part, for example a mid-mount connector past the board edge.
double sunk(const Json& land, const std::function<bool(double x, double y)>& beyond);

// Adds body "fab", "mesh" and the height of the mesh to the land of a library entry.
void describe(Json& land, const Json& entry);

}  // namespace scadagent::body
