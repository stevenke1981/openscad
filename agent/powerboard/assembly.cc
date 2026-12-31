#include "agent.h"
#include <cstddef>
#include "revb.h"
#include "mechanical/detail.h"
#include "mechanical/step.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>
#include <utility>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <Bnd_Box.hxx>
#include <BRepBndLib.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#endif
namespace scadagent::eda::power::revb {
#ifdef SCADAGENT_OCCT_AVAILABLE
namespace {
using Solid = TopoDS_Shape;
Solid block(double x, double y, double z, double a, double b, double c)
{
  return BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), a, b, c).Shape();
}
Solid rod(double x, double y, double z, double radius, double length, int axis = 2)
{
  return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), gp_Dir(axis == 0, axis == 1, axis == 2)),
                                  radius, length)
    .Shape();
}
Solid slot(double x, double y, double z, double w, double h, double depth)
{
  const double r = std::min(w, h) / 2, dx = w / 2 - r, dy = h / 2 - r;
  if (dx + dy < 1e-8) return rod(x, y, z, r, depth);
  auto s = block(x - w / 2 + (dx > 0 ? r : 0), y - h / 2 + (dy > 0 ? r : 0), z, dx > 0 ? 2 * dx : w,
                 dy > 0 ? 2 * dy : h, depth);
  for (const int dir : {-1, 1})
    s = BRepAlgoAPI_Fuse(s, rod(x + dir * dx, y + dir * dy, z, r, depth)).Shape();
  return s;
}
TopoDS_Compound group()
{
  TopoDS_Compound result;
  BRep_Builder().MakeCompound(result);
  return result;
}
void put(TopoDS_Compound& model, const Solid& s)
{
  if (s.IsNull() || !BRepCheck_Analyzer(s).IsValid()) throw std::runtime_error("Invalid P4 B-Rep");
  BRep_Builder().Add(model, s);
}
Solid package(const Json& part, const Json& pads, double t)
{
  const auto id = part.at("ref").get<std::string>();
  const auto& b = part.at("box");
  const double x = b[0], y = b[1], w = b[2], h = b[3], z = b[4];
  auto partModel = group();
  double leadTop = t;
  if (id == "J1") {
    put(partModel, block(x - 5.7, y - 2.8, t, 11.4, 5.6, 1.5));
    put(partModel, slot(x, y, t + 1.5, 10.55, 5.05, 3.3));
    put(partModel,
        BRepAlgoAPI_Cut(slot(x, y, t + 4.8, 8.94, 3.16, 2.05), slot(x, y, t + 4.7, 8.5, 2.7, 2.3))
          .Shape());
    put(partModel, block(x - 3.2, y - .3, t + 4.8, 6.4, .6, 1.8));
  } else if (id == "D1") {
    leadTop = t + .5;
    put(partModel, rod(x, y, leadTop, 1.9, .6));
    put(partModel, rod(x, y, t + 1.1, 1.5, 3.4));
    put(partModel, BRepPrimAPI_MakeSphere(gp_Pnt(x, y, t + 4.5), 1.5, 0., std::acos(-1.) / 2).Shape());
  } else if (id == "U1") {
    leadTop = t + 2;
    put(partModel,
        BRepAlgoAPI_Cut(rod(x, y, leadTop, 2.55, 5), block(x - 3, y - 3, t + 1, 6, 1.3, 7)).Shape());
  } else if (id == "J2") {
    put(partModel, block(x - w / 2, y - h / 2, t, w, h, 2.54));
  } else if (id == "F1") {
    leadTop = t + z - w;
    put(partModel, rod(x, y - h / 2, leadTop + w / 2, w / 2, h, 1));
    put(partModel, block(x - 2.9, y - .8, t + 1, 5.8, 1.6, leadTop - t - 1));
  } else if (id[0] == 'R' || id == "D2" || id == "D3") {
    const bool v = part.at("rotation") == 270;
    const double radius = std::min(w, h) / 2, length = std::max(w, h);
    leadTop = t + z - radius;
    put(partModel,
        rod(x - (v ? 0 : length / 2), y - (v ? length / 2 : 0), leadTop, radius, length, v ? 1 : 0));
    const double pitch = id == "D3" ? 12 : 10;
    for (const int sign : {-1, 1}) {
      const double start = sign < 0 ? -pitch / 2 : length / 2;
      put(partModel, rod(x + (v ? 0 : start), y + (v ? start : 0), leadTop, id[0] == 'R' ? .25 : .4,
                         (pitch - length) / 2, v ? 1 : 0));
    }
  } else if (id.starts_with("TP"))
    put(partModel, BRepAlgoAPI_Cut(rod(x, y, t, w / 2, .05), rod(x, y, t - .1, .50, .25)).Shape());
  else {
    leadTop = t + .5;
    put(partModel, block(x - w / 2, y - h / 2, leadTop, w, h, z - .5));
  }
  if (!id.starts_with("TP"))
    for (const auto& pad : pads) {
      if (!pad.at("name").get<std::string>().starts_with(id + ".")) continue;
      const double px = pad.at("x"), py = pad.at("y");
      if (id == "J1") {
        const bool stake = pad.at("landHeight") > 1.1;
        const double a = stake ? .3 : .6, c = stake ? 1. : .15;
        put(partModel, block(px - a / 2, py - c / 2, t - 1.3, a, c, 1.3));
      } else if (id == "J2") {
        put(partModel, block(px - .32, py - .32, -1.5, .64, .64, t + 1.5));
        put(partModel, block(px - .32, py - .32, t + 2.54, .64, .64, z - 2.54));
      } else put(partModel, rod(px, py, -1.5, id == "D2" || id == "D3" ? .4 : .25, leadTop + 1.5));
    }
  return partModel;
}
}  // namespace
#endif
Json assembly(const Json& design, double lid, double tolerance, bool step)
{
  const auto& board = design.at("board");
  const double t = board.at("thickness"), top = t + lid;
  Json walls = Json::array({{-3, -3, -7, 86, 42, 2},
                            {-3, -3, top, 86, 42, 2},
                            {-3, -3, -5, 86, 2, top + 5},
                            {-3, 37, -5, 86, 2, top + 5},
                            {-3, -1, -5, 2, 38, top + 5},
                            {81, -1, -5, 2, 13, top + 5},
                            {81, 24, -5, 2, 13, top + 5}});
  Json fit{{"checksPerformed", false}, {"valid", false},     {"lidHeightMm", lid},
           {"toleranceMm", tolerance}, {"walls", walls},     {"lidWindow", {11, 18, 16, 10}},
           {"plugGauge", {13, 7}},     {"requiredGapMm", .2}};
#ifndef SCADAGENT_OCCT_AVAILABLE
  (void)step;
  fit["reason"] = "OCCT23 backend unavailable";
#else
  std::vector<mechanical_detail::Drill> drills;
  auto cutters = group();
  for (const auto *set : {&board.at("pads"), &design.at("mounts")})
    for (const auto& h : *set) {
      if (h.contains("slot"))
        put(cutters, slot(h.at("x"), h.at("y"), -.1, h.at("slot")[0], h.at("slot")[1], t + .2));
      else
        drills.push_back(
          {.x = h.at("x"), .y = h.at("y"), .diameter = h.at("drill"), .owner = h.value("name", "NPTH")});
    }
  const auto drilled = mechanical_detail::drilledBoard(block(0, 0, 0, 80, 36, t), drills, 0, t);
  const auto pcb = BRepAlgoAPI_Cut(drilled, cutters).Shape();
  auto housing = group(), model = group();
  for (std::size_t i = 0; i < walls.size(); ++i) {
    const auto& a = walls[i];
    auto wall = block(a[0], a[1], a[2], a[3], a[4], a[5]);
    if (i == 1) wall = BRepAlgoAPI_Cut(wall, block(3, 13, top - .2, 16, 10, 2.4)).Shape();
    put(housing, wall);
  }
  put(model, housing);
  put(model, pcb);
  double minimum = 1e6;
  Json conflicts = Json::array(), checks = Json::array();
  const auto inspect = [&](const std::string& name, const Solid& s) {
    const BRepExtrema_DistShapeShape distance(s, housing);
    if (!distance.IsDone() || !std::isfinite(distance.Value()))
      throw std::runtime_error("P4 distance failed");
    const double gap = distance.Value();
    minimum = std::min(minimum, gap);
    const Json item{{"ref", name}, {"nominalMm", gap}, {"worstMm", gap - tolerance}};
    checks.push_back(item);
    if (gap - tolerance <= .2 + 1e-8) conflicts.push_back(item);
  };
  inspect("PCB", pcb);
  struct Placement {
    std::string id;
    Solid shape;
    Bnd_Box bounds;
  };
  std::vector<Placement> placed;
  double componentGap = 1e6;
  std::string closestPair;
  for (const auto& part : design.at("parts")) {
    const auto shape = package(part, board.at("pads"), t);
    const auto ref = part.at("ref").get<std::string>();
    inspect(ref, shape);
    Bnd_Box bounds;
    BRepBndLib::Add(shape, bounds, false);
    for (const auto& [other, fixed, box] : placed) {
      // A bounding-box lower bound can discard only pairs that cannot
      // reduce the global minimum and cannot violate the tolerance budget.
      if (bounds.Distance(box) > std::max(componentGap, tolerance + .2) + 1e-8) continue;
      const BRepExtrema_DistShapeShape pair(fixed, shape);
      if (!pair.IsDone() || !std::isfinite(pair.Value()))
        throw std::runtime_error("Component pair distance failed");
      const auto id = std::string(other).append("/").append(ref);
      if (pair.Value() < componentGap) {
        componentGap = pair.Value();
        closestPair = id;
      }
      if (pair.Value() - tolerance <= .2 + 1e-8)
        conflicts.push_back(
          {{"ref", id}, {"nominalMm", pair.Value()}, {"worstMm", pair.Value() - tolerance}});
    }
    placed.push_back({.id = ref, .shape = shape, .bounds = bounds});
    put(model, shape);
  }
  // Uniform bound on relative displacement (including dimensional error).
  // A separate insertion gauge must pass through the top opening.
  inspect("USB plug", block(4.5, 14.5, t + 6.85, 13, 7, lid + 10));
  // Terminal fit is a separate radial budget, not a shell clearance.
  // The maximum distance from a centred pin corner to the slot centreline
  // determines the limiting clearance. Dimensions are nominal millimetres.
  const double terminal = .25 - std::hypot(.30 - .15, .075);
  const double stake = .30 - .15;
  const double registration = .05;
  fit["socketFit"] = {{"contactClearanceMm", terminal},
                      {"stakeClearanceMm", stake},
                      {"registrationMm", registration},
                      {"residualMm", std::min(terminal, stake) - registration},
                      {"tailProtrusionMm", 1.30 - t}};
  if (std::min(terminal, stake) <= registration || 1.30 - t < .1)
    conflicts.push_back({{"ref", "J1 tails"}, {"reason", "slot fit or solder protrusion"}});
  fit["componentPairs"] = {{"count", placed.size() * (placed.size() - 1) / 2},
                           {"closest", closestPair},
                           {"minimumGapMm", componentGap},
                           {"worstGapMm", componentGap - tolerance}};
  fit["holes"] = drills.size() + 8;
  fit["slots"] = 8;
  fit["backend"] = "OCCT B-Rep";
  fit["checksPerformed"] = true;
  fit["minimumGapMm"] = minimum;
  fit["worstGapMm"] = minimum - tolerance;
  fit["checks"] = checks;
  fit["conflicts"] = conflicts;
  fit["valid"] = conflicts.empty();
  if (step && conflicts.empty()) {
    auto exported = exportAndRead(model);
    if (exported.at("imported") != true) throw std::runtime_error("P4 STEP roundtrip failed");
    fit["step"] = std::move(exported["text"]);
    exported.erase("text");
    fit["roundtrip"] = exported;
  }
#endif
  return fit;
}
}  // namespace scadagent::eda::power::revb
