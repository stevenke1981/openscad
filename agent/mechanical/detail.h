#pragma once

#include "../agent.h"

#include <string>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <TopoDS_Shape.hxx>

namespace scadagent::eda::mechanical_detail {
struct Drill {
  double x;
  double y;
  double diameter;  // width of a slot
  std::string owner;
  double length = 0;    // over both round ends of a slot, 0 for a round hole
  double rotation = 0;  // degrees
};
struct Component {
  TopoDS_Shape shape;
  double halfX;
  double halfY;
  double top;
  std::vector<Drill> drills;
};

Component component(const Json& footprint, const Json& placement, double x, double y, double boardTop,
                    bool detailed);
// Material of one hole or slot from z upwards.
TopoDS_Shape holeSolid(const Drill& hole, double z, double height);
// `separate` allows holes that overlap each other, which custom footprints may have.
TopoDS_Shape drilledBoard(const TopoDS_Shape& board, const std::vector<Drill>& drills, double bottom,
                          double thickness, bool separate = false);
}  // namespace scadagent::eda::mechanical_detail
#endif
