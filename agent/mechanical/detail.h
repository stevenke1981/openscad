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
  double diameter;
  std::string owner;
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
TopoDS_Shape drilledBoard(const TopoDS_Shape& board, const std::vector<Drill>& drills, double bottom,
                          double thickness);
}  // namespace scadagent::eda::mechanical_detail
#endif
