#include "precision.h"
#include "detail.h"
#include "footprints/body.h"
#include "mechanical/custom.h"
#include "mechanical/step.h"
#include "agent.h"
#include <utility>

#include "../eda/project.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <string>
#include <vector>

#ifdef SCADAGENT_OCCT_AVAILABLE
#include <BRepAlgoAPI_Cut.hxx>
#include <BRep_Builder.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <Precision.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax1.hxx>
#include <gp_Ax2.hxx>
#include <gp_Dir.hxx>
#include <gp_Elips.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>
#endif

namespace scadagent::eda {
namespace {
struct Dimension {
  double minimum;
  double nominal;
  double maximum;
  bool bounded = true;
};
struct Package {
  const char *id;
  const char *name;
  const char *part;
  const char *footprint;
  Dimension bodyX, bodyY, bodyZ;
  double leadPitch;
  double leadSpan;
  Dimension overallY;
  Dimension leadLength;
  double leadWidthMin;
  double leadWidthNom;
  double leadWidthMax;
  const char *source;
  const char *measurement;
  const char *shape;
};

const std::vector<Package>& catalog()
{
  static const std::vector<Package> packages{
    {.id = "TO92_2N3904",
     .name = "TO-92 3 lead",
     .part = "2N3904",
     .footprint = "TO_92",
     .bodyX = {.minimum = 4.32, .nominal = 4.76, .maximum = 5.20},
     .bodyY = {.minimum = 4.76, .nominal = 4.76, .maximum = 4.76, .bounded = false},
     .bodyZ = {.minimum = 4.32, .nominal = 4.825, .maximum = 5.33},
     .leadPitch = 1.27,
     .leadSpan = 2.54,
     .overallY = {.minimum = 4.76, .nominal = 4.76, .maximum = 4.76, .bounded = false},
     .leadLength = {.minimum = 13.20, .nominal = 14.41, .maximum = 15.62},
     .leadWidthMin = 0.36,
     .leadWidthNom = 0.46,
     .leadWidthMax = 0.56,
     .source = "https://www.onsemi.com/pdf/datasheet/2n3904-d.pdf",
     .measurement =
       "onsemi CASE 135AN straight leads: body width 4.32–5.20 mm, vertical body height 4.32–5.33 mm, "
       "package thickness nominal 4.76 mm from outline title, lead length 13.20–15.62 mm, pin pitch "
       "1.27 "
       "mm and outer span 2.54 mm; lead width 0.36–0.56 mm.",
     .shape = "elliptic-cylinder"},
    {.id = "SOT23_PMBT3904",
     .name = "SOT-23 3 lead",
     .part = "PMBT3904",
     .footprint = "SOT23",
     .bodyX = {.minimum = 2.8, .nominal = 2.9, .maximum = 3.0},
     .bodyY = {.minimum = 1.2, .nominal = 1.3, .maximum = 1.4},
     .bodyZ = {.minimum = 0.9, .nominal = 1.0, .maximum = 1.1},
     .leadPitch = 0.95,
     .leadSpan = 1.90,
     .overallY = {.minimum = 2.1, .nominal = 2.3, .maximum = 2.5},
     .leadLength = {.minimum = 0, .nominal = 0, .maximum = 0, .bounded = false},
     .leadWidthMin = 0.38,
     .leadWidthNom = 0.43,
     .leadWidthMax = 0.48,
     .source = "https://assets.nexperia.com/documents/data-sheet/PMBT3904.pdf",
     .measurement =
       "Nexperia SOT23 outline: D=2.8–3.0 mm, E1=1.2–1.4 mm, A=0.9–1.1 mm, e=0.95 mm, e1=1.90 mm and "
       "b=0.38–0.48 mm.",
     .shape = "box-leads"},
    {.id = "DIP8_LM358P",
     .name = "PDIP-8",
     .part = "LM358P",
     .footprint = "DIP_8",
     .bodyX = {.minimum = 6.10, .nominal = 6.35, .maximum = 6.60},
     .bodyY = {.minimum = 9.02, .nominal = 9.59, .maximum = 10.16},
     .bodyZ = {.minimum = 3.90, .nominal = 3.90, .maximum = 3.90, .bounded = false},
     .leadPitch = 2.54,
     .leadSpan = 7.62,
     .overallY = {.minimum = 9.02, .nominal = 9.59, .maximum = 10.16},
     .leadLength = {.minimum = 3.18, .nominal = 3.18, .maximum = 3.18, .bounded = false},
     .leadWidthMin = 0.38,
     .leadWidthNom = 0.455,
     .leadWidthMax = 0.53,
     .source = "https://www.ti.com/lit/ds/symlink/lm358.pdf",
     .measurement =
       "TI drawing 4040082/E P (R-PDIP-T8): body across-row 6.10–6.60 mm and along-row 9.02–10.16 mm, "
       "2.54 mm pitch, 7.62 mm row span, and 3.18 mm minimum lead extension. TI product package data "
       "lists 3.9 mm maximum height; it is modeled as a conservative envelope because a body-height "
       "lower "
       "bound is not supplied here.",
     .shape = "box-leads"},
    {.id = "CHIP0805_RC0805FR_07100KL",
     .name = "0805 thick-film chip resistor",
     .part = "RC0805FR-07100KL",
     .footprint = "CHIP_0805",
     .bodyX = {.minimum = 1.90, .nominal = 2.00, .maximum = 2.10},
     .bodyY = {.minimum = 1.15, .nominal = 1.25, .maximum = 1.35},
     .bodyZ = {.minimum = 0.40, .nominal = 0.50, .maximum = 0.60},
     .leadPitch = 0,
     .leadSpan = 0,
     .overallY = {.minimum = 1.15, .nominal = 1.25, .maximum = 1.35},
     .leadLength = {.minimum = 0, .nominal = 0, .maximum = 0, .bounded = false},
     .leadWidthMin = 0,
     .leadWidthNom = 0,
     .leadWidthMax = 0,
     .source = "https://yageogroup.com/component-documentation/download/specsheet/RC0805FR-07100KL",
     .measurement = "Yageo RC0805FR-07100KL body L=2.00±0.10 mm, W=1.25±0.10 mm, H=0.50±0.10 mm.",
     .shape = "box-endcaps"},
  };
  return packages;
}

const Package& packageById(const std::string& id)
{
  const auto& all = catalog();
  const auto found = std::ranges::find_if(all, [&](const Package& item) { return id == item.id; });
  if (found == all.end()) throw std::invalid_argument("unknown precision packageId: " + id);
  return *found;
}

double selected(const Dimension& d, const std::string& variant)
{
  if (!d.bounded) return d.nominal;
  if (variant == "minimum") return d.minimum;
  if (variant == "maximum") return d.maximum;
  return d.nominal;
}

Json dimensionJson(const Dimension& d, const std::string& variant)
{
  return {{"minimum", d.bounded ? Json(d.minimum) : Json(nullptr)},
          {"nominal", d.nominal},
          {"maximum", d.bounded ? Json(d.maximum) : Json(nullptr)},
          {"selected", selected(d, variant)}};
}

Json descriptor(const Package& p, const std::string& variant)
{
  return {{"packageId", p.id},
          {"name", p.name},
          {"manufacturer", p.id == std::string("DIP8_LM358P")      ? "Texas Instruments"
                           : p.id == std::string("TO92_2N3904")    ? "onsemi"
                           : p.id == std::string("SOT23_PMBT3904") ? "Nexperia"
                                                                   : "Yageo"},
          {"part", p.part},
          {"footprint", p.footprint},
          {"variant", variant},
          {"dimensions",
           {{"bodyX", dimensionJson(p.bodyX, variant)},
            {"bodyY", dimensionJson(p.bodyY, variant)},
            {"bodyZ", dimensionJson(p.bodyZ, variant)},
            {"overallY", dimensionJson(p.overallY, variant)},
            {"leadLength", dimensionJson(p.leadLength, variant)}}},
          {"lead_pitch_mm", p.leadPitch},
          {"lead_span_mm", p.leadSpan},
          {"lead_width",
           {{"minimum", p.leadWidthMin}, {"nominal", p.leadWidthNom}, {"maximum", p.leadWidthMax}}},
          {"source", p.source},
          {"measured", p.measurement},
          {"model_note",
           "Nominal simplified primitive model with specified dimension variants; not a vendor supplied "
           "exact solid."}};
}

#ifdef SCADAGENT_OCCT_AVAILABLE
struct Geometry {
  TopoDS_Shape shape;
  std::vector<std::pair<double, double>> pins;
  double holeDiameter = 0;
  double envelopeX = 0;
  double envelopeY = 0;
};

TopoDS_Shape cylinder(double x, double y, double z, double radius, double height,
                      const gp_Dir& direction = gp_Dir(0, 0, 1))
{
  return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), direction), radius, height).Shape();
}

void add(TopoDS_Compound& compound, const TopoDS_Shape& shape)
{
  BRep_Builder().Add(compound, shape);
}

Geometry build(const Package& p, const std::string& variant)
{
  const double xSize = selected(p.bodyX, variant);
  const double ySize = selected(p.bodyY, variant);
  const double zSize = selected(p.bodyZ, variant);
  TopoDS_Compound package;
  BRep_Builder().MakeCompound(package);
  Geometry result;
  result.envelopeX = xSize;
  result.envelopeY = ySize;
  if (p.shape == std::string("elliptic-cylinder")) {
    // Keep the analytic conic through STEP transfer. A general stretch converts
    // even a circular section to a spline with placement-dependent quadrature.
    if (xSize == ySize) {
      add(package, cylinder(0, 0, 0, xSize / 2, zSize));
    } else {
      const auto major = xSize > ySize ? gp_Dir(1, 0, 0) : gp_Dir(0, 1, 0);
      const gp_Elips profile(gp_Ax2(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), major), std::max(xSize, ySize) / 2,
                             std::min(xSize, ySize) / 2);
      const auto wire = BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(profile).Edge()).Wire();
      add(package,
          BRepPrimAPI_MakePrism(BRepBuilderAPI_MakeFace(wire).Face(), gp_Vec(0, 0, zSize)).Shape());
    }
    result.pins = {{-p.leadSpan / 2, 0}, {0, 0}, {p.leadSpan / 2, 0}};
    result.holeDiameter = 0.70;
    result.envelopeX = std::max(xSize, p.leadSpan + p.leadWidthMax);
    result.envelopeY = ySize;
    const double leadLength = selected(p.leadLength, variant);
    const double leadRadius =
      selected({.minimum = p.leadWidthMin, .nominal = p.leadWidthNom, .maximum = p.leadWidthMax},
               variant) /
      2;
    for (const auto& [px, py] : result.pins)
      add(package, cylinder(px, py, -leadLength, leadRadius, leadLength));
  } else if (p.shape == std::string("box-leads") && p.leadSpan > 0) {
    add(package, BRepPrimAPI_MakeBox(gp_Pnt(-xSize / 2, -ySize / 2, 0), xSize, ySize, zSize).Shape());
    if (p.id == std::string("SOT23_PMBT3904")) {
      const double terminalWidth = selected(
        {.minimum = p.leadWidthMin, .nominal = p.leadWidthNom, .maximum = p.leadWidthMax}, variant);
      const double row = p.leadSpan / 2;
      const double outer = selected(p.overallY, variant) / 2;
      const double tab = outer - ySize / 2;
      result.pins = {{-row, -row}, {row, -row}, {0, row}};
      result.envelopeX = xSize;
      result.envelopeY = 2 * outer;
      for (const auto& [px, py] : result.pins) {
        const double y0 = py < 0 ? -ySize / 2 - tab : ySize / 2;
        const double z = 0;
        add(package, BRepPrimAPI_MakeBox(gp_Pnt(px - terminalWidth / 2, y0, z), terminalWidth, tab,
                                         std::min(0.15, zSize))
                       .Shape());
      }
    } else {
      const double row = p.leadSpan / 2;
      result.pins = {{-row, -3 * p.leadPitch / 2}, {-row, -p.leadPitch / 2},   {-row, p.leadPitch / 2},
                     {-row, 3 * p.leadPitch / 2},  {row, 3 * p.leadPitch / 2}, {row, p.leadPitch / 2},
                     {row, -p.leadPitch / 2},      {row, -3 * p.leadPitch / 2}};
      result.holeDiameter = 0.90;
      result.envelopeX = std::max(xSize, p.leadSpan + p.leadWidthMax);
      result.envelopeY = ySize;
      const double leadRadius =
        selected({.minimum = p.leadWidthMin, .nominal = p.leadWidthNom, .maximum = p.leadWidthMax},
                 variant) /
        2;
      const double leadLength = selected(p.leadLength, variant);
      // Bridge each straight pin to the moulding with a simplified bent shoulder.
      const double shoulderZ = zSize / 2;
      for (const auto& [px, py] : result.pins) {
        add(package, cylinder(px, py, -leadLength, leadRadius, leadLength + shoulderZ));
        const double length = row + leadRadius - xSize / 2;
        const double start = px < 0 ? px - leadRadius : xSize / 2;
        add(package, BRepPrimAPI_MakeBox(gp_Pnt(start, py - leadRadius, shoulderZ), length,
                                         2 * leadRadius, 2 * leadRadius)
                       .Shape());
      }
    }
  } else if (p.shape == std::string("box-endcaps")) {
    const double capLength = 0.35;
    const double coreLength = std::max(0.01, xSize - 2 * capLength);
    add(package,
        BRepPrimAPI_MakeBox(gp_Pnt(-coreLength / 2, -ySize / 2, 0), coreLength, ySize, zSize).Shape());
    add(package,
        BRepPrimAPI_MakeBox(gp_Pnt(-xSize / 2, -ySize / 2, 0), capLength, ySize, zSize).Shape());
    add(package,
        BRepPrimAPI_MakeBox(gp_Pnt(xSize / 2 - capLength, -ySize / 2, 0), capLength, ySize, zSize)
          .Shape());
    result.envelopeX = xSize;
    result.envelopeY = ySize;
  }
  result.shape = std::move(package);
  return result;
}

TopoDS_Shape transformed(const TopoDS_Shape& shape, double x, double y, double z, double angle)
{
  gp_Trsf transform;
  transform.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1)), angle * std::numbers::pi / 180.0);
  transform.SetTranslationPart(gp_Vec(x, y, z));
  return BRepBuilderAPI_Transform(shape, transform, true).Shape();
}

#endif

}  // namespace

#ifdef SCADAGENT_OCCT_AVAILABLE
precision_detail::PackageShape precision_detail::buildPackage(const std::string& packageId,
                                                              const std::string& variant)
{
  const Geometry geometry = build(packageById(packageId), variant);
  return {.shape = geometry.shape,
          .pins = geometry.pins,
          .holeDiameter = geometry.holeDiameter,
          .envelopeX = geometry.envelopeX,
          .envelopeY = geometry.envelopeY};
}

TopoDS_Shape precision_detail::place(const TopoDS_Shape& shape, double x, double y, double z,
                                     double rotation)
{
  return transformed(shape, x, y, z, rotation);
}

Json precision_detail::exportStep(const TopoDS_Shape& shape)
{
  return exportAndRead(shape);
}
#endif

Json precision(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("precision args must be an object");
  const std::string action = args.value("action", "list");
  if (action == "list") {
    if (args.size() > 1 || (args.contains("action") && action != "list"))
      throw std::invalid_argument("precision list accepts only action");
    Json packages = Json::array();
    for (const auto& item : catalog()) packages.push_back(descriptor(item, "nominal"));
#ifdef SCADAGENT_OCCT_AVAILABLE
    return {{"available", true}, {"backendAvailable", true}, {"packages", std::move(packages)}};
#else
    return {{"available", true},
            {"backendAvailable", false},
            {"packages", std::move(packages)},
            {"backendReason",
             "OpenCASCADE ModelingAlgorithms and DataExchange were not found at configure time"}};
#endif
  }
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "action" && key != "packageId" && key != "variant" && key != "project" &&
        key != "placementId")
      throw std::invalid_argument("unsupported precision argument: " + key);
  }
  if (action != "inspect" && action != "step")
    throw std::invalid_argument("precision action must be list, inspect or step");
  if (!args.contains("packageId") || !args.at("packageId").is_string())
    throw std::invalid_argument("precision inspect/step requires packageId");
  const std::string variant = args.value("variant", "nominal");
  if (variant != "minimum" && variant != "nominal" && variant != "maximum")
    throw std::invalid_argument("variant must be minimum, nominal or maximum");
  const std::string packageId = args.at("packageId").get<std::string>();
  const Package& item = packageById(packageId);
  if (action == "inspect") {
    if (args.contains("project") || args.contains("placementId"))
      throw std::invalid_argument("precision inspect does not accept project or placementId");
    auto result = descriptor(item, variant);
    result["available"] = true;
#ifdef SCADAGENT_OCCT_AVAILABLE
    result["backendAvailable"] = true;
#else
    result["backendAvailable"] = false;
#endif
    return result;
  }
#ifndef SCADAGENT_OCCT_AVAILABLE
  return {
    {"available", false},
    {"valid", false},
    {"backend", "unavailable"},
    {"packageId", item.id},
    {"variant", variant},
    {"reason", "OpenCASCADE ModelingAlgorithms and DataExchange were not found at configure time"}};
#else
  const Geometry geometry = build(item, variant);
  double x = 0, y = 0, angle = 0, boardWidth = 0, boardHeight = 0, boardThickness = 0;
  bool mounted = false, bottom = false;
  Json violations = Json::array();
  if (args.contains("project") || args.contains("placementId")) {
    if (!args.contains("project") || !args.contains("placementId") ||
        !args.at("placementId").is_string())
      throw std::invalid_argument("mounted precision step requires both project and placementId");
    const Json design =
      project(Json{{"action", "inspect"}, {"project", args.at("project")}}).at("design");
    if (!design.contains("board") || !design.at("board").is_object())
      throw std::invalid_argument("precision step project requires a board");
    const Json& board = design.at("board");
    boardWidth = board.at("width").get<double>();
    boardHeight = board.at("height").get<double>();
    boardThickness = board.value("thickness", 1.6);
    if (!std::isfinite(boardWidth) || !std::isfinite(boardHeight) || !std::isfinite(boardThickness) ||
        boardWidth <= 0 || boardHeight <= 0 || boardThickness <= 0)
      throw std::invalid_argument("precision step board dimensions must be finite and positive");
    const Json placements = board.value("placements", Json::array());
    if (!placements.is_array())
      throw std::invalid_argument("precision step board placements must be an array");
    const std::string wanted = args.at("placementId").get<std::string>();
    const auto placement =
      std::ranges::find_if(placements, [&](const Json& p) { return p.at("id") == wanted; });
    if (placement == placements.end())
      throw std::invalid_argument("missing project placementId: " + wanted);
    const Json side = placement->value("side", Json("top"));
    if (side != "top" && side != "bottom")
      throw std::invalid_argument("side of " + wanted + " must be top or bottom");
    bottom = side == "bottom";
    if (!placement->contains("footprint"))
      throw std::invalid_argument("precision mounts catalog packages, and " + wanted +
                                  " takes its footprint from its library component. Use eda assembly");
    if (placement->at("footprint") != item.footprint) {
      violations.push_back({{"type", "footprint_mismatch"},
                            {"expected", item.footprint},
                            {"actual", placement->at("footprint")},
                            {"placementId", wanted}});
    }
    x = placement->at("x").get<double>();
    y = placement->at("y").get<double>();
    angle = placement->value("rotation", 0.0);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(angle))
      throw std::invalid_argument("precision step placement coordinates and rotation must be finite");
    const double c = std::abs(std::cos(angle * std::numbers::pi / 180.0));
    const double s = std::abs(std::sin(angle * std::numbers::pi / 180.0));
    const double extentX = (geometry.envelopeX * c + geometry.envelopeY * s) / 2;
    const double extentY = (geometry.envelopeX * s + geometry.envelopeY * c) / 2;
    if (x - extentX < 0 || y - extentY < 0 || x + extentX > boardWidth || y + extentY > boardHeight)
      violations.push_back({{"type", "component_outside_board"},
                            {"bounds", {x - extentX, y - extentY, x + extentX, y + extentY}},
                            {"board", {boardWidth, boardHeight}}});
    mounted = true;
  }
  // A part on the bottom hangs below the board, mirrored and then turned.
  const body::Pose pose{.x = x, .y = y, .rotation = angle, .bottom = bottom};
  TopoDS_Shape const package =
    bottom ? mechanical_detail::posed(geometry.shape, pose, 0.0, boardThickness)
           : transformed(geometry.shape, x, y, mounted ? boardThickness : 0.0, angle);
  TopoDS_Shape assembly = package;
  Json drills = Json::array();
  if (mounted) {
    const TopoDS_Shape board =
      BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 0), boardWidth, boardHeight, boardThickness).Shape();
    TopoDS_Shape boardModel = board;
    if (geometry.holeDiameter > 0 && !geometry.pins.empty()) {
      TopoDS_Compound cutters;
      BRep_Builder().MakeCompound(cutters);
      const double epsilon = Precision::Confusion() * 10;
      for (const auto& [pinX, py] : geometry.pins) {
        const double px = bottom ? -pinX : pinX;
        const double dx =
          px * std::cos(angle * std::numbers::pi / 180) - py * std::sin(angle * std::numbers::pi / 180);
        const double dy =
          px * std::sin(angle * std::numbers::pi / 180) + py * std::cos(angle * std::numbers::pi / 180);
        const double cx = x + dx;
        const double cy = y + dy;
        drills.push_back({{"x", cx}, {"y", cy}, {"diameter", geometry.holeDiameter}});
        add(cutters,
            cylinder(cx, cy, -epsilon, geometry.holeDiameter / 2, boardThickness + 2 * epsilon));
      }
      BRepAlgoAPI_Cut cut(board, cutters);
      cut.SetRunParallel(false);
      cut.Build();
      if (!cut.IsDone()) throw std::runtime_error("precision component board drill cut failed");
      boardModel = cut.Shape();
    }
    TopoDS_Compound mountedAssembly;
    BRep_Builder().MakeCompound(mountedAssembly);
    add(mountedAssembly, boardModel);
    add(mountedAssembly, package);
    assembly = std::move(mountedAssembly);
  }
  const bool solidValid = BRepCheck_Analyzer(assembly, true).IsValid();
  if (!violations.empty() || !solidValid) {
    Json failed{{"available", true},        {"backendAvailable", true}, {"valid", false},
                {"mounted", mounted},       {"packageId", item.id},     {"variant", variant},
                {"violations", violations}, {"solid_valid", solidValid}};
    if (bottom) failed["side"] = "bottom";
    return failed;
  }
  auto roundtrip = exportAndRead(assembly);
  roundtrip["valid"] = roundtrip.at("imported");
  roundtrip.erase("imported");
  const bool valid = solidValid && roundtrip.at("valid").get<bool>();
  Json result = descriptor(item, variant);
  result["available"] = true;
  result["backendAvailable"] = true;
  result["valid"] = valid;
  result["mounted"] = mounted;
  if (bottom) result["side"] = "bottom";
  result["drills_mm"] = std::move(drills);
  result["violations"] = violations;
  result["solid_valid"] = solidValid;
  if (valid) result["step"] = std::move(roundtrip.at("text"));
  roundtrip.erase("text");
  result["step_roundtrip"] = std::move(roundtrip);
  return result;
#endif
}
}  // namespace scadagent::eda
