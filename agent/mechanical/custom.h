#pragma once

#include "detail.h"

#ifdef SCADAGENT_OCCT_AVAILABLE
#include "../agent.h"
#include "../footprints/body.h"

#include <TopoDS_Shape.hxx>

#include <vector>

// B-Rep of placements with their own footprint, made from the same solids as the OpenSCAD preview.
namespace scadagent::eda::mechanical_detail {

struct CustomPart {
  TopoDS_Shape shape;                // compound of the solids
  std::vector<TopoDS_Shape> solids;  // check them one by one, they may touch or overlap
  TopoDS_Shape keepout;              // generated package down to the board, null for a mesh
  std::vector<Drill> drills;         // plated, unplated and slotted holes of the footprint
};

// `placement` has "name" and "land" with "height" or "mesh". `at` is in the coordinates of the board
// whose lower face lies at boardBottom.
CustomPart customPart(const Json& placement, const body::Pose& at, double boardBottom, double thickness);

// Turns the frame of a footprint (footprints/body.h) into board coordinates.
TopoDS_Shape posed(const TopoDS_Shape& shape, const body::Pose& at, double boardBottom,
                   double thickness);
// Position of a footprint point on the board.
Point posed(Point local, const body::Pose& at);

}  // namespace scadagent::eda::mechanical_detail
#endif
