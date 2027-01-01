#include "detail.h"

#ifdef SCADAGENT_OCCT_AVAILABLE
#include "agent.h"
#include <cstddef>
#include <string>
#include <utility>
#include <vector>
#include <TopoDS_Compound.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRep_Builder.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <NCollection_List.hxx>
#include <gp_Circ.hxx>
#include <BRepBuilderAPI_GTransform.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <Precision.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_GTrsf.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace scadagent::eda::mechanical_detail {
namespace {
constexpr double leadDiameter = 0.45;
constexpr double pinRadius = leadDiameter / 2;

TopoDS_Shape cylinder(double x, double y, double z, double radius, double height,
                      const gp_Dir& direction = gp_Dir(0, 0, 1))
{
  if (height <= 0) return {};
  return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), direction), radius, height).Shape();
}

TopoDS_Shape localBox(double x, double y, double z, double width, double height, double depth)
{
  return BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), width, height, depth).Shape();
}

TopoDS_Shape placed(const TopoDS_Shape& shape, double x, double y, double angle)
{
  gp_Trsf transform;
  transform.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), angle * std::numbers::pi / 180.0);
  transform.SetTranslationPart(gp_Vec(x, y, 0));
  return BRepBuilderAPI_Transform(shape, transform, true).Shape();
}

void add(TopoDS_Compound& result, const TopoDS_Shape& shape)
{
  if (!shape.IsNull()) BRep_Builder().Add(result, shape);
}

TopoDS_Shape ellipseCylinder(double width, double height, double z, double depth)
{
  auto const shape =
    BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, z), gp_Dir(0, 0, 1)), width / 2, depth).Shape();
  gp_GTrsf scale;
  scale.SetValue(1, 1, 1.0);
  scale.SetValue(2, 2, height / width);
  scale.SetValue(3, 3, 1.0);
  return BRepBuilderAPI_GTransform(shape, scale, true).Shape();
}
}  // namespace

Component component(const Json& footprint, const Json& placement, double x, double y, double boardTop,
                    bool detailed)
{
  const std::string id = footprint.at("id").get<std::string>();
  const auto& body = footprint.at("body");
  const double width = body.at("width").get<double>();
  const double height = body.at("height").get<double>();
  const double bodyHeight = body.at("z").get<double>();
  const double mountedHeight = body.at("mountedHeight").get<double>();
  const double angle = placement.value("rotation", 0.0);
  if (!std::isfinite(width) || !std::isfinite(height) || !std::isfinite(bodyHeight) ||
      !std::isfinite(mountedHeight) || width <= 0 || height <= 0 || bodyHeight <= 0 ||
      mountedHeight < bodyHeight)
    throw std::invalid_argument("invalid footprint body dimensions: " + id);
  const auto& pins = footprint.at("pins");
  const double drill = footprint.at("drill").is_number() ? footprint.at("drill").get<double>() : 0.0;
  const double padDiameter = footprint.at("pad_diameter").get<double>();
  if (!std::isfinite(drill) || !std::isfinite(padDiameter) || drill < 0 || padDiameter <= 0 ||
      (drill > 0 && drill >= padDiameter))
    throw std::invalid_argument("invalid footprint pad or drill dimensions: " + id);
  const double cosAngle = std::cos(angle * std::numbers::pi / 180.0);
  const double sinAngle = std::sin(angle * std::numbers::pi / 180.0);
  const double c = std::abs(cosAngle);
  const double s = std::abs(sinAngle);
  double halfX = (width * c + height * s) / 2;
  double halfY = (width * s + height * c) / 2;
  std::vector<Drill> bores;
  if (pins.is_array()) {
    for (std::size_t i = 0; i < pins.size(); ++i) {
      const double px = pins[i].at("x").get<double>();
      const double py = pins[i].at("y").get<double>();
      if (!std::isfinite(px) || !std::isfinite(py))
        throw std::invalid_argument("invalid footprint pin position: " + id);
      const double dx = px * cosAngle - py * sinAngle;
      const double dy = px * sinAngle + py * cosAngle;
      if (drill > 0)
        bores.push_back(
          {.x = x + dx,
           .y = y + dy,
           .diameter = drill,
           .owner = placement.at("name").get<std::string>() + ".pin" + std::to_string(i + 1)});
    }
  } else {
    throw std::invalid_argument("invalid footprint pin array: " + id);
  }
  if (!detailed) {
    const auto shape = localBox(-width / 2, -height / 2, boardTop, width, height, bodyHeight);
    return {.shape = placed(shape, x, y, angle),
            .halfX = halfX,
            .halfY = halfY,
            .top = boardTop + bodyHeight,
            .drills = std::move(bores)};
  }

  const double gap = id == "CHIP_0805" ? 0.0 : bodyHeight - 0.4;
  const double centerZ = boardTop + gap + bodyHeight / 2;
  TopoDS_Compound compound;
  BRep_Builder().MakeCompound(compound);
  if (id == "AXIAL_10" || id == "DO_35") {
    add(compound, cylinder(-width / 2, 0, centerZ, height / 2, width, gp_Dir(1, 0, 0)));
  } else if (id == "TO_92") {
    add(compound, ellipseCylinder(width, height, boardTop + gap, bodyHeight));
  } else if (id == "HEADER_2" || id == "DIP_8" || id == "CHIP_0805") {
    add(compound, localBox(-width / 2, -height / 2, boardTop + gap, width, height, bodyHeight));
  } else {
    throw std::invalid_argument("detailed model is not supported for footprint: " + id);
  }

  if (pins.is_array()) {
    for (const auto& pin : pins) {
      const double px = pin.at("x").get<double>();
      const double py = pin.at("y").get<double>();
      const double dx = px * cosAngle - py * sinAngle;
      const double dy = px * sinAngle + py * cosAngle;
      halfX = std::max(halfX, std::abs(dx) + pinRadius);
      halfY = std::max(halfY, std::abs(dy) + pinRadius);
      if (id == "AXIAL_10" || id == "DO_35" || id == "DIP_8") {
        const double centerLocal = gap + bodyHeight / 2;
        const double leadTop = boardTop + centerLocal;
        add(compound, cylinder(px, py, boardTop, pinRadius, centerLocal));
        if (std::abs(px) > width / 2) {
          const double edge = std::copysign(width / 2, px);
          const double length = std::abs(px - edge) + 0.1;
          add(compound, cylinder(std::min(px, edge), py, leadTop, pinRadius, length, gp_Dir(1, 0, 0)));
        }
      } else if (id == "HEADER_2" || id == "TO_92") {
        add(compound, cylinder(px, py, boardTop, pinRadius, std::max(0.01, bodyHeight - 0.35)));
      } else if (id == "CHIP_0805") {
        const double capWidth = 0.3;
        const double capX = px >= 0 ? width / 2 - capWidth : -width / 2;
        add(compound,
            localBox(capX, -height / 2, boardTop, capWidth, height, std::max(bodyHeight, 0.72)));
      }
    }
  }
  return {.shape = placed(compound, x, y, angle),
          .halfX = halfX,
          .halfY = halfY,
          .top = boardTop + mountedHeight,
          .drills = std::move(bores)};
}

TopoDS_Shape holeSolid(const Drill& hole, double z, double height)
{
  const double radius = hole.diameter / 2;
  if (hole.length <= hole.diameter) return cylinder(hole.x, hole.y, z, radius, height);
  const double angle = hole.rotation * std::numbers::pi / 180.0,
               half = (hole.length - hole.diameter) / 2;
  const double c = std::cos(angle), s = std::sin(angle);
  const auto at = [&](double u, double v) {
    return gp_Pnt(hole.x + u * c - v * s, hole.y + u * s + v * c, z);
  };
  // Arcs run counterclockwise from the first to the second point.
  const auto round = [&](double u, const gp_Pnt& from, const gp_Pnt& to) {
    return BRepBuilderAPI_MakeEdge(gp_Circ(gp_Ax2(at(u, 0), gp_Dir(0, 0, 1)), radius), from, to).Edge();
  };
  BRepBuilderAPI_MakeWire wire;
  wire.Add(BRepBuilderAPI_MakeEdge(at(-half, -radius), at(half, -radius)).Edge());
  wire.Add(round(half, at(half, -radius), at(half, radius)));
  wire.Add(BRepBuilderAPI_MakeEdge(at(half, radius), at(-half, radius)).Edge());
  wire.Add(round(-half, at(-half, radius), at(-half, -radius)));
  return BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(wire.Wire()).Face(), gp_Vec(0, 0, height))
    .Shape();
}

TopoDS_Shape drilledBoard(const TopoDS_Shape& board, const std::vector<Drill>& drills, double bottom,
                          double thickness, bool separate)
{
  if (drills.empty()) return board;
  const double epsilon = Precision::Confusion() * 10;
  const auto tool = [&](const Drill& hole) {
    return holeSolid(hole, bottom - epsilon, thickness + 2 * epsilon);
  };
  const auto finish = [](BRepAlgoAPI_Cut& cut) {
    cut.SetRunParallel(false);
    cut.Build();
    if (!cut.IsDone()) throw std::runtime_error("OCCT board drill cut failed");
    return cut.Shape();
  };
  if (!separate) {
    TopoDS_Compound cutters;
    BRep_Builder().MakeCompound(cutters);
    for (const auto& hole : drills) add(cutters, tool(hole));
    BRepAlgoAPI_Cut cut(board, cutters);
    return finish(cut);
  }
  // Solids inside one compound must not intersect, single tools of a list may.
  NCollection_List<TopoDS_Shape> arguments, tools;
  arguments.Append(board);
  for (const auto& hole : drills) tools.Append(tool(hole));
  BRepAlgoAPI_Cut cut;
  cut.SetArguments(arguments);
  cut.SetTools(tools);
  return finish(cut);
}
}  // namespace scadagent::eda::mechanical_detail
#endif
