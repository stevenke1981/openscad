#include "custom.h"
#include "footprints/body.h"
#include "mechanical/detail.h"

#ifdef SCADAGENT_OCCT_AVAILABLE
#include "../footprints/mesh.h"
#include "agent.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Solid.hxx>
#include <TopoDS_Vertex.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pln.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace scadagent::eda::mechanical_detail {
namespace {

TopoDS_Shape solid(const body::Block& item)
{
  const double height = item.high - item.low;
  if (item.width < 1e-5 || item.depth < 1e-5 || height < 1e-5) return {};
  const auto box = BRepPrimAPI_MakeBox(gp_Pnt(-item.width / 2, -item.depth / 2, item.low), item.width,
                                       item.depth, height)
                     .Shape();
  gp_Trsf transform;
  transform.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)),
                        item.rotation * std::numbers::pi / 180.0);
  transform.SetTranslationPart(gp_Vec(item.x, item.y, 0));
  return BRepBuilderAPI_Transform(box, transform, true).Shape();
}

TopoDS_Shape solid(const body::Wing& item)
{
  BRepBuilderAPI_MakePolygon side;
  for (const auto& [u, z] : body::profile(item)) side.Add(gp_Pnt(u, -item.width / 2, z));
  side.Close();
  const auto swept =
    BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(side.Wire(), true).Face(), gp_Vec(0, item.width, 0))
      .Shape();
  gp_Trsf transform;
  transform.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)),
                        item.rotation * std::numbers::pi / 180.0);
  transform.SetTranslationPart(gp_Vec(item.x, item.y, 0));
  return BRepBuilderAPI_Transform(swept, transform, true).Shape();
}

TopoDS_Shape solid(const body::Cylinder& item)
{
  const double height = item.high - item.low;
  if (item.diameter < 1e-5 || height < 1e-5) return {};
  return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(item.x, item.y, item.low), gp_Dir(0, 0, 1)),
                                  item.diameter / 2, height)
    .Shape();
}

// One solid for every outer shell of the mesh, with the cavities in it. Faces share their edges, so no
// sewing step is needed.
std::vector<TopoDS_Shape> meshSolids(const body::Mesh& mesh)
{
  const BRep_Builder builder;
  std::vector<TopoDS_Vertex> vertices(mesh.points.size());
  std::unordered_map<std::uint64_t, TopoDS_Edge> edges;
  const auto point = [&](std::size_t i) {
    return gp_Pnt(mesh.points[i][0], mesh.points[i][1], mesh.points[i][2]);
  };
  const auto vertex = [&](std::size_t i) {
    if (vertices[i].IsNull()) vertices[i] = BRepBuilderAPI_MakeVertex(point(i)).Vertex();
    return vertices[i];
  };
  const auto edge = [&](std::size_t from, std::size_t to) {
    const auto low = std::min(from, to), high = std::max(from, to);
    const auto key = (static_cast<std::uint64_t>(low) << 32) | static_cast<std::uint64_t>(high);
    auto found = edges.find(key);
    if (found == edges.end())
      found = edges.emplace(key, BRepBuilderAPI_MakeEdge(vertex(low), vertex(high)).Edge()).first;
    return from == low ? found->second : TopoDS::Edge(found->second.Reversed());
  };
  const auto shell = [&](const body::Shell& part) {
    TopoDS_Shell result;
    builder.MakeShell(result);
    for (const auto i : part.faces) {
      const auto& face = mesh.faces[i];
      TopoDS_Wire wire;
      builder.MakeWire(wire);
      for (const std::size_t corner : {0uz, 1uz, 2uz})
        builder.Add(wire, edge(face.at(corner), face.at((corner + 1) % 3)));
      wire.Closed(true);
      const auto normal =
        gp_Vec(point(face[0]), point(face[1])) ^ gp_Vec(point(face[0]), point(face[2]));
      const BRepBuilderAPI_MakeFace made(gp_Pln(point(face[0]), gp_Dir(normal)), wire, true);
      builder.Add(result, made.Face());
    }
    result.Closed(true);
    return result;
  };
  const auto parts = body::shells(mesh);
  std::vector<std::size_t> outer;
  std::vector<TopoDS_Solid> solids;
  for (std::size_t i = 0; i < parts.size(); ++i)
    if (parts[i].volume > 0) {
      TopoDS_Solid item;
      builder.MakeSolid(item);
      builder.Add(item, shell(parts[i]));
      outer.push_back(i);
      solids.push_back(item);
    }
  for (const auto& cavity : parts) {
    if (cavity.volume > 0) continue;
    std::size_t best = solids.size();
    double smallest = std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < outer.size(); ++i) {
      const auto& around = parts[outer[i]];
      bool holds = around.volume < smallest;
      for (const std::size_t axis : {0uz, 1uz, 2uz})
        holds = holds && around.low.at(axis) <= cavity.low.at(axis) &&
                around.high.at(axis) >= cavity.high.at(axis);
      if (holds) {
        best = i;
        smallest = around.volume;
      }
    }
    if (best < solids.size()) builder.Add(solids[best], shell(cavity));
  }
  return {solids.begin(), solids.end()};
}

gp_Trsf transformOf(const body::Pose& at, double boardBottom, double thickness)
{
  gp_Trsf move, turn;
  move.SetTranslation(gp_Vec(at.x, at.y, at.bottom ? boardBottom : boardBottom + thickness));
  turn.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), at.rotation * std::numbers::pi / 180.0);
  auto result = move * turn;
  if (at.bottom) {
    // Half a turn about Y is the mirror x -> -x that also moves the part below the board.
    gp_Trsf flip;
    flip.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0)), std::numbers::pi);
    result = result * flip;
  }
  return result;
}
}  // namespace

TopoDS_Shape posed(const TopoDS_Shape& shape, const body::Pose& at, double boardBottom, double thickness)
{
  return BRepBuilderAPI_Transform(shape, transformOf(at, boardBottom, thickness), true).Shape();
}

Point posed(Point local, const body::Pose& at)
{
  const double angle = at.rotation * std::numbers::pi / 180.0, c = std::cos(angle), s = std::sin(angle);
  const double x = at.bottom ? -local[0] : local[0], y = local[1];
  return {at.x + c * x - s * y, at.y + s * x + c * y};
}

CustomPart customPart(const Json& placement, const body::Pose& at, double boardBottom, double thickness)
{
  const auto name = placement.at("name").get<std::string>();
  const auto& land = placement.at("land");
  CustomPart result;
  TopoDS_Compound compound;
  const BRep_Builder builder;
  builder.MakeCompound(compound);
  const auto add = [&](const TopoDS_Shape& shape) {
    if (shape.IsNull()) return;
    result.solids.push_back(posed(shape, at, boardBottom, thickness));
    builder.Add(compound, result.solids.back());
  };
  if (land.contains("mesh")) {
    for (const auto& item : meshSolids(body::checkMesh(land.at("mesh"), "the footprint of " + name)))
      add(item);
  } else {
    const auto solids = body::generate(land, thickness);
    add(solid(solids.package));
    for (const auto& item : solids.wings) add(solid(item));
    for (const auto& item : solids.metal) add(solid(item));
    for (const auto& item : solids.pins) add(solid(item));
    auto area = solids.package;
    area.low = 0;
    result.keepout = posed(solid(area), at, boardBottom, thickness);
  }
  if (result.solids.empty()) throw std::invalid_argument("The footprint of " + name + " has no solid");
  result.shape = compound;

  const auto hole = [&](const Json& item, const char *width, const std::string& owner) {
    const Point centre = posed({item.at("x").get<double>(), item.at("y").get<double>()}, at);
    Drill drill{
      .x = centre[0], .y = centre[1], .diameter = item.at(width).get<double>(), .owner = owner};
    if (drill.diameter <= 0) throw std::invalid_argument("Hole of " + owner + " needs a positive size");
    if (item.contains("oblong")) {
      const double turned = item.at("oblong").at("rotation");
      drill.length = item.at("oblong").at("length");
      drill.rotation = (at.bottom ? 180 - turned : turned) + at.rotation;
    }
    result.drills.push_back(std::move(drill));
  };
  for (const auto& pad : land.at("pads"))
    if (pad.value("drill", 0.0) > 0)
      hole(pad, "drill", name + ".pin" + pad.at("number").get<std::string>());
  const auto holes = land.value("holes", Json::array());
  for (std::size_t i = 0; i < holes.size(); ++i)
    hole(holes[i], "diameter", name + ".hole" + std::to_string(i + 1));
  return result;
}

}  // namespace scadagent::eda::mechanical_detail
#endif
