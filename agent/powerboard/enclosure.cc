#include "agent.h"
#include "powerboard.h"
#include "mechanical/detail.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Common.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>
#endif

namespace scadagent::eda::power {
Json enclosure(const Json& design, double lidHeight)
{
  const auto& board = design.at("board");
  const double w = board.at("width"), h = board.at("height"), t = board.at("thickness");
  const double lid = t + lidHeight, base = -5;
  // Interior clearance is measured from the board's top face. Leave a full
  // height insertion slot around the USB module and access to the output.
  Json walls = Json::array();
  const auto add = [&](double x, double y, double z, double dx, double dy, double dz) {
    walls.push_back({x, y, z, dx, dy, dz});
  };
  add(-3, -3, base - 2, w + 6, h + 6, 2);
  add(-3, -3, lid, w + 6, h + 6, 2);
  for (const double y : {-3., h + 1}) add(-3, y, base, w + 6, 2, lid - base);
  for (const double x : {-3., w + 1}) {
    const double end = x < 0 ? 6 : 12;
    add(x, -1, base, 2, end + 1, lid - base);
    add(x, h - end, base, 2, end + 1, lid - base);
  }
  Json result{
    {"walls", walls}, {"lidHeightMm", lidHeight}, {"valid", false}, {"checksPerformed", false}};
#ifndef SCADAGENT_OCCT_AVAILABLE
  result["reason"] = "OCCT23 backend unavailable";
#else
  const auto box = [](double x, double y, double z, double a, double b, double c) {
    return BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), a, b, c).Shape();
  };
  std::vector<mechanical_detail::Drill> drills;
  for (const auto *set : {&board.at("pads"), &design.at("mounts")})
    for (const auto& p : *set)
      drills.push_back(
        {.x = p.at("x"), .y = p.at("y"), .diameter = p.at("drill"), .owner = p.value("name", "NPTH")});
  const auto pcb = mechanical_detail::drilledBoard(box(0, 0, 0, w, h, t), drills, 0, t);
  TopoDS_Compound shell;
  const BRep_Builder builder;
  builder.MakeCompound(shell);
  for (const auto& dims : walls)
    builder.Add(shell, box(dims[0], dims[1], dims[2], dims[3], dims[4], dims[5]));
  if (!BRepCheck_Analyzer(pcb).IsValid() || !BRepCheck_Analyzer(shell).IsValid())
    throw std::runtime_error("Invalid OCCT enclosure or PCB");
  Json conflicts = Json::array();
  double closest = 1000;
  const auto inspect = [&](const std::string& ref, const TopoDS_Shape& item) {
    const BRepExtrema_DistShapeShape distance(item, shell);
    if (!distance.IsDone() || !std::isfinite(distance.Value()))
      throw std::runtime_error("OCCT case distance unavailable");
    closest = std::min(closest, distance.Value());
    if (distance.Value() > .2) return;
    BRepAlgoAPI_Common overlap(item, shell);
    if (!overlap.IsDone()) throw std::runtime_error("OCCT enclosure intersection failed");
    GProp_GProps properties;
    BRepGProp::VolumeProperties(overlap.Shape(), properties);
    conflicts.push_back(
      {{"ref", ref}, {"gapMm", distance.Value()}, {"volumeMm3", std::abs(properties.Mass())}});
  };
  inspect("PCB", pcb);
  for (const auto& part : design.at("parts")) {
    const auto& b = part.at("box");
    inspect(part.at("ref"), box(b[0].get<double>() - b[2].get<double>() / 2,
                                b[1].get<double>() - b[3].get<double>() / 2, t, b[2], b[3], b[4]));
  }
  result["backend"] = "OCCT B-Rep";
  result["checksPerformed"] = true;
  result["minimumGapMm"] = closest;
  result["requiredGapMm"] = .2;
  result["holes"] = drills.size();
  result["valid"] = conflicts.empty();
  result["conflicts"] = conflicts;
#endif
  return result;
}
}  // namespace scadagent::eda::power
