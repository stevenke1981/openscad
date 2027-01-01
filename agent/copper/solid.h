#pragma once

#include "pads/pads.h"

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <cmath>
#include <cstddef>
#include <numbers>
#include <stdexcept>
#include <vector>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <Precision.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax2.hxx>
#include <gp_Circ.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

// Private to the OCCT adapters: pad copper, mask openings and slot bores as solids.
namespace scadagent::eda::copper_detail {

// The shape widened by radius and grow, from `low` up to `low + height`. Exact: corners stay arcs.
inline TopoDS_Shape prism(const pads::Shape& shape, double grow, double low, double height)
{
  const double radius = shape.radius + grow;
  const auto& points = shape.points;
  if (points.size() == 1)
    return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(points[0][0], points[0][1], low), gp_Dir(0, 0, 1)),
                                    radius, height)
      .Shape();
  const bool sharp = radius < 1e-6;
  const std::size_t count = points.size();
  // Outward normal of one edge of the counterclockwise polygon. A segment has two of them.
  const auto normal = [&](std::size_t i) {
    const Point a = points[i], b = points[(i + 1) % count];
    const double dx = b[0] - a[0], dy = b[1] - a[1], length = std::hypot(dx, dy);
    return sharp ? Point{0, 0} : Point{dy / length, -dx / length};
  };
  const auto at = [&](Point p, Point n) {
    return gp_Pnt(p[0] + radius * n[0], p[1] + radius * n[1], low);
  };
  BRepBuilderAPI_MakeWire wire;
  for (std::size_t i = 0; i < count; ++i) {
    const Point a = points[i], b = points[(i + 1) % count];
    const Point own = normal(i), next = normal((i + 1) % count);
    wire.Add(BRepBuilderAPI_MakeEdge(at(a, own), at(b, own)).Edge());
    if (sharp) continue;
    double turn = std::atan2(own[0] * next[1] - own[1] * next[0], own[0] * next[0] + own[1] * next[1]);
    if (turn < -1e-6) turn += 2 * std::numbers::pi;  // half turn at the end of a segment
    if (turn > 1e-9)
      wire.Add(BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(gp_Pnt(b[0], b[1], low), gp_Dir(0, 0, 1)), radius),
                                       at(b, own), at(b, next))
                 .Edge());
  }
  const auto face = BRepBuilderAPI_MakeFace(wire.Wire()).Face();
  return BRepPrimAPI_MakePrism(face, gp_Vec(0, 0, height)).Shape();
}

// Plating of a hole or slot: a wall of `wall` thickness around the bore.
inline TopoDS_Shape barrel(const pads::Shape& bore, double wall, double low, double height)
{
  const double extra = Precision::Confusion() * 4;
  BRepAlgoAPI_Cut cut(prism(bore, wall, low, height), prism(bore, 0, low - extra, height + 2 * extra));
  cut.SetRunParallel(false);
  cut.Build();
  if (!cut.IsDone()) throw std::runtime_error("OCCT plated barrel cut failed");
  return cut.Shape();
}

// The whole bore lies in the union of the copper shapes, also where it crosses from one to another.
inline bool surrounds(const std::vector<pads::Shape>& copper, const pads::Shape& bore)
{
  TopoDS_Shape rest = prism(bore, 0, 0, 1);
  for (const auto& shape : copper) {
    BRepAlgoAPI_Cut cut(rest, prism(shape, 0, -1, 3));
    cut.SetRunParallel(false);
    cut.Build();
    if (!cut.IsDone()) throw std::runtime_error("OCCT pad hole check failed");
    rest = cut.Shape();
  }
  GProp_GProps properties;
  BRepGProp::VolumeProperties(rest, properties);
  return std::abs(properties.Mass()) < 1e-9;
}

}  // namespace scadagent::eda::copper_detail
#endif
