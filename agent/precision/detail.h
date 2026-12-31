#pragma once

#include "../agent.h"

#include <string>
#include <utility>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <TopoDS_Shape.hxx>

namespace scadagent::eda::precision_detail {
struct PackageShape {
  TopoDS_Shape shape;
  std::vector<std::pair<double, double>> pins;
  double holeDiameter = 0;
  double envelopeX = 0;
  double envelopeY = 0;
};

PackageShape buildPackage(const std::string& packageId, const std::string& variant);
TopoDS_Shape place(const TopoDS_Shape& shape, double x, double y, double z, double rotation);
Json exportStep(const TopoDS_Shape& shape);
}  // namespace scadagent::eda::precision_detail
#endif
