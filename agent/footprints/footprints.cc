#include "agent.h"
#include <ios>
#include <cstdint>
#include <cstddef>
#include <utility>
#include "footprints.h"
#include "pads/pads.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
#include <map>
#include <numbers>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace scadagent {
namespace {

struct Pin {
  double x;
  double y;
};
enum class Body : std::uint8_t { axial, header, diode, transistor, dip, chip };
struct Footprint {
  const char *id;
  const char *description;
  Body body;
  std::vector<Pin> pins;
  double pad_diameter;
  double drill;
  double body_width;
  double body_height;
  double body_z;
  const char *color;
};

const std::vector<Footprint>& catalog()
{
  static const std::vector<Footprint> items{
    {.id = "AXIAL_10",
     .description = "Axial through-hole, 10 mm pin pitch",
     .body = Body::axial,
     .pins = {{.x = -5, .y = 0}, {.x = 5, .y = 0}},
     .pad_diameter = 1.8,
     .drill = 0.8,
     .body_width = 4.4,
     .body_height = 2.6,
     .body_z = 2.6,
     .color = "[0.67,0.37,0.18]"},
    {.id = "HEADER_2",
     .description = "Two-pin through-hole header, 2.54 mm pitch",
     .body = Body::header,
     .pins = {{.x = -1.27, .y = 0}, {.x = 1.27, .y = 0}},
     .pad_diameter = 2.0,
     .drill = 1.0,
     .body_width = 5.08,
     .body_height = 2.54,
     .body_z = 2.0,
     .color = "[0.16,0.18,0.20]"},
    {.id = "DO_35",
     .description = "Axial diode, 7.62 mm pin pitch",
     .body = Body::diode,
     .pins = {{.x = -3.81, .y = 0}, {.x = 3.81, .y = 0}},
     .pad_diameter = 1.8,
     .drill = 0.8,
     .body_width = 3.6,
     .body_height = 2.0,
     .body_z = 2.0,
     .color = "[0.12,0.16,0.19]"},
    {.id = "TO_92",
     .description = "Three-lead through-hole transistor",
     .body = Body::transistor,
     .pins = {{.x = -1.27, .y = 0}, {.x = 0, .y = 0}, {.x = 1.27, .y = 0}},
     .pad_diameter = 1.0,
     .drill = 0.7,
     .body_width = 4.6,
     .body_height = 4.2,
     .body_z = 3.4,
     .color = "[0.10,0.25,0.22]"},
    {.id = "DIP_8",
     .description = "Eight-pin dual inline package, 2.54 mm pin pitch, 7.62 mm between rows",
     .body = Body::dip,
     .pins = {{.x = -3.81, .y = -3.81},
              {.x = -3.81, .y = -1.27},
              {.x = -3.81, .y = 1.27},
              {.x = -3.81, .y = 3.81},
              {.x = 3.81, .y = 3.81},
              {.x = 3.81, .y = 1.27},
              {.x = 3.81, .y = -1.27},
              {.x = 3.81, .y = -3.81}},
     .pad_diameter = 2.0,
     .drill = 0.9,
     .body_width = 7.0,
     .body_height = 10.16,
     .body_z = 3.0,
     .color = "[0.12,0.13,0.15]"},
    {.id = "CHIP_0805",
     .description = "Two-terminal 0805 surface mount chip",
     .body = Body::chip,
     .pins = {{.x = -1, .y = 0}, {.x = 1, .y = 0}},
     .pad_diameter = 1.25,
     .drill = 0,
     .body_width = 2.0,
     .body_height = 1.25,
     .body_z = 0.7,
     .color = "[0.20,0.21,0.22]"},
  };
  return items;
}

const Footprint& findFootprint(const std::string& id)
{
  const auto& items = catalog();
  const auto found = std::ranges::find_if(items, [&](const auto& item) { return id == item.id; });
  if (found == items.end()) throw std::invalid_argument("unknown footprint: " + id);
  return *found;
}

double numeric(const Json& value, const std::string& field)
{
  if (!value.is_number()) throw std::invalid_argument(field + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || std::abs(result) > 1'000'000.0)
    throw std::invalid_argument(field + " must be finite and within +/-1000000");
  return result;
}

double fieldNumber(const Json& object, const char *field, double fallback)
{
  return object.contains(field) ? numeric(object.at(field), field) : fallback;
}

std::string fieldString(const Json& object, const char *field)
{
  if (!object.contains(field) || !object.at(field).is_string() ||
      object.at(field).get<std::string>().empty())
    throw std::invalid_argument(std::string("missing non-empty string field: ") + field);
  return object.at(field).get<std::string>();
}

std::string format(double value)
{
  std::ostringstream result;
  result << std::fixed << std::setprecision(6) << value;
  return result.str();
}

double rotation(const Json& placement)
{
  if (!placement.contains("rotation")) return 0;
  const double angle = numeric(placement.at("rotation"), "rotation");
  if (angle < 0 || angle >= 360)
    throw std::invalid_argument("rotation of " + placement.at("name").get<std::string>() +
                                " must be in [0,360) degrees");
  return angle + 0.0;  // no -0
}

bool quarterTurn(double angle)
{
  return angle == 0 || angle == 90 || angle == 180 || angle == 270;
}

// Counterclockwise. Quarter turns only swap and negate, so their results stay exact.
Pin rotatePin(Pin pin, double angle)
{
  if (angle == 0) return pin;
  if (angle == 90) return {.x = -pin.y, .y = pin.x};
  if (angle == 180) return {.x = -pin.x, .y = -pin.y};
  if (angle == 270) return {.x = pin.y, .y = -pin.x};
  const double radians = angle * std::numbers::pi / 180;
  const double c = std::cos(radians), s = std::sin(radians);
  return {.x = pin.x * c - pin.y * s, .y = pin.x * s + pin.y * c};
}

// Rounded to 1/perMm. Adding 0.0 keeps -0 out of the board.
double snap(double value, double perMm)
{
  return std::round(value * perMm) / perMm + 0.0;
}

struct Placement {
  std::string name;
  std::string footprint;
  std::string value;
  double x;
  double y;
  double rotation;
  bool bottom;
  bool overhang;
  const Footprint *definition;  // null for a placement with its own land
  std::vector<std::string> nets;
  Json land;
};

struct Rect {
  double x;
  double y;
  double hx;
  double hy;
  double rotation;
};

Pin axisX(double angle)
{
  return rotatePin({.x = 1, .y = 0}, angle);
}
Pin axisY(double angle)
{
  return rotatePin({.x = 0, .y = 1}, angle);
}

double projectionRadius(const Rect& rect, Pin axis)
{
  const Pin x_axis = axisX(rect.rotation);
  const Pin y_axis = axisY(rect.rotation);
  return rect.hx * std::abs(axis.x * x_axis.x + axis.y * x_axis.y) +
         rect.hy * std::abs(axis.x * y_axis.x + axis.y * y_axis.y);
}

bool collides(const Rect& a, const Rect& b, double clearance)
{
  const std::array<Pin, 4> axes{axisX(a.rotation), axisY(a.rotation), axisX(b.rotation),
                                axisY(b.rotation)};
  for (const Pin axis : axes) {
    const double separation = std::abs((b.x - a.x) * axis.x + (b.y - a.y) * axis.y);
    if (separation > projectionRadius(a, axis) + projectionRadius(b, axis) + clearance + 1e-9)
      return false;
  }
  return true;
}

// Footprint offset as it lies on the board: a bottom part is mirrored (x to -x) first, then turned.
Pin turned(const Placement& p, Pin local)
{
  if (p.bottom) local.x = -local.x;
  return rotatePin(local, p.rotation);
}

// Board position of a footprint point. Other angles are rounded to the 0.0001 mm drill grid.
Pin position(const Placement& p, Pin local)
{
  const Pin offset = turned(p, local);
  Pin result{.x = p.x + offset.x, .y = p.y + offset.y};
  if (!quarterTurn(p.rotation)) result = {.x = snap(result.x, 1e4), .y = snap(result.y, 1e4)};
  return result;
}

// Board angle of a footprint direction. Mirroring reverses its sense.
double direction(const Placement& p, double angle)
{
  const double result = p.rotation + (p.bottom ? -angle : angle);
  return quarterTurn(p.rotation) ? result : snap(result, 1e6);
}

Json slot(const Placement& p, const Json& source)
{
  double angle = std::fmod(direction(p, source.at("rotation").get<double>()), 180.0);
  if (angle < 0) angle += 180;
  return {{"length", source.at("length")}, {"rotation", angle + 0.0}};
}

// Drops the corners that lie on a straight edge. Rounding could bend such an edge inwards.
void straighten(Json& points)
{
  for (std::size_t i = 0; points.size() > 2 && i < points.size();) {
    const auto &a = points[(i + points.size() - 1) % points.size()], &b = points[i],
               &c = points[(i + 1) % points.size()];
    const double ax = a.at(0), ay = a.at(1);
    const double dx = c.at(0).get<double>() - ax, dy = c.at(1).get<double>() - ay;
    const double off = dx * (b.at(1).get<double>() - ay) - dy * (b.at(0).get<double>() - ax);
    if (std::abs(off) <= 2e-6 * std::hypot(dx, dy)) points.erase(i);
    else ++i;
  }
}

// General copper: the points are relative to the pad position.
void turnShapes(const Placement& p, Json& pad)
{
  if (p.rotation == 0 && !p.bottom) return;
  double reach = 0;
  for (auto& shape : pad.at("outline").at("shapes")) {
    if (!quarterTurn(p.rotation)) straighten(shape.at("points"));
    for (auto& point : shape.at("points")) {
      Pin at = turned(p, {.x = point.at(0).get<double>(), .y = point.at(1).get<double>()});
      if (!quarterTurn(p.rotation)) at = {.x = snap(at.x, 1e6), .y = snap(at.y, 1e6)};
      point = {at.x + 0.0, at.y + 0.0};
      reach = std::max(reach, std::hypot(at.x, at.y) + shape.at("radius").get<double>());
    }
  }
  // Rounding moves the farthest point, and the diameter has to match it.
  if (!quarterTurn(p.rotation)) pad["diameter"] = 2 * reach;
}

// Area that a placement occupies. The centre of a custom land may differ from its origin.
Rect bodyRect(const Placement& p)
{
  if (p.definition)
    return {.x = p.x,
            .y = p.y,
            .hx = p.definition->body_width / 2,
            .hy = p.definition->body_height / 2,
            .rotation = p.rotation};
  const auto& body = p.land.at("body");
  const Pin offset = turned(p, {.x = body.at("x"), .y = body.at("y")});
  return {.x = p.x + offset.x,
          .y = p.y + offset.y,
          .hx = body.at("width").get<double>() / 2,
          .hy = body.at("height").get<double>() / 2,
          .rotation = p.rotation};
}

std::array<Pin, 4> bodyCorners(const Rect& rect)
{
  // In order around the outline.
  std::array<Pin, 4> result{{{.x = -rect.hx, .y = -rect.hy},
                             {.x = rect.hx, .y = -rect.hy},
                             {.x = rect.hx, .y = rect.hy},
                             {.x = -rect.hx, .y = rect.hy}}};
  for (Pin& corner : result) {
    const Pin rotated = rotatePin(corner, rect.rotation);
    corner = {.x = rect.x + rotated.x, .y = rect.y + rotated.y};
  }
  return result;
}

// A surface pad of a bottom part needs a second copper layer.
[[noreturn]] void needsLayers(const std::string& part, const std::string& pad)
{
  throw std::invalid_argument(part + ": pad " + pad +
                              " is a surface pad of a part on the bottom side. Set board layers to 2 "
                              "or more, or place the part on the top side");
}

// Board pads and unplated holes of a custom land. Pads that share a number get the suffixes @2, @3, ..
void expandLand(const Placement& p, int layers, Json& pads, Json& drills)
{
  std::map<std::string, int> uses;
  std::map<std::string, std::string> numberNets;
  const auto& source = p.land.at("pads");
  for (std::size_t i = 0; i < source.size(); ++i) {
    const auto& item = source[i];
    const auto number = item.at("number").get<std::string>();
    numberNets.emplace(number, p.nets[i]);
    // "bottom" is the far side of the footprint. Drilled pads without it go through all layers.
    const bool flagged = item.value("bottom", false);
    const bool lower = flagged ? !p.bottom : p.bottom && !item.contains("drill");
    if (lower && layers < 2) {
      if (item.value("ring", false)) continue;  // one layer has no copper for this ring
      if (p.bottom) needsLayers(p.name, number);
      throw std::invalid_argument(p.name + ": pad " + number +
                                  " is on the bottom side. Set board layers to 2 or more");
    }
    const Pin at = position(p, {.x = item.at("x"), .y = item.at("y")});
    const int use = ++uses[number];
    Json pad{{"name", p.name + "." + number + (use > 1 ? "@" + std::to_string(use) : "")},
             {"net", p.nets[i]},
             {"x", at.x},
             {"y", at.y},
             {"diameter", item.at("diameter")}};
    if (item.contains("drill")) pad["drill"] = item.at("drill");
    if (item.contains("oblong")) pad["oblong"] = slot(p, item.at("oblong"));
    if (item.contains("outline")) {
      pad["outline"] = item.at("outline");
      if (item.at("outline").contains("shapes")) turnShapes(p, pad);
      else {
        pad["outline"]["rotation"] = direction(p, item.at("outline").at("rotation").get<double>());
        const auto outline = pads::outline(pad);
        pad["outline"] = {{"width", outline.width},
                          {"height", outline.height},
                          {"corner", outline.corner},
                          {"rotation", outline.rotation}};
      }
    }
    if (lower) pad["layer"] = layers;
    pads.push_back(std::move(pad));
  }
  const auto& holes = p.land.at("holes");
  for (std::size_t i = 0; i < holes.size(); ++i) {
    const Pin at = position(p, {.x = holes[i].at("x"), .y = holes[i].at("y")});
    Json drill{{"name", p.name + ".hole" + std::to_string(i + 1)},
               {"x", at.x},
               {"y", at.y},
               {"diameter", holes[i].at("diameter")}};
    if (holes[i].contains("oblong")) drill["oblong"] = slot(p, holes[i].at("oblong"));
    // The copper ring around a numbered hole may touch it.
    if (holes[i].contains("number"))
      if (const auto net = numberNets.find(holes[i].at("number").get<std::string>());
          net != numberNets.end())
        drill["net"] = net->second;
    drills.push_back(std::move(drill));
  }
}

// What a part has on a side of the board that a body there must stay away from.
struct Feature {
  std::string name;
  std::vector<pads::Shape> copper;
  Pin center;
  double reach;
  bool top, bottom;
};

std::vector<Feature> features(const Json& ownPads, const Json& ownDrills, int layers)
{
  std::vector<Feature> result;
  for (const auto& pad : ownPads) {
    const bool through = pad.contains("drill");
    const bool lower = layers > 1 && pad.value("layer", 1) == layers;
    result.push_back({.name = pad.at("name").get<std::string>(),
                      .copper = pads::shapes(pads::outline(pad)),
                      .center = {.x = pad.at("x"), .y = pad.at("y")},
                      .reach = pad.at("diameter").get<double>() / 2,
                      .top = through || !lower,
                      .bottom = through || lower});
  }
  for (const auto& hole : pads::unplated({{"drills", ownDrills}})) {
    const auto [a, b] = hole.axis();
    result.push_back({.name = hole.name,
                      .copper = {{.points = {a, b}, .radius = hole.diameter / 2}},
                      .center = {.x = hole.center[0], .y = hole.center[1]},
                      .reach = hole.length / 2,
                      .top = true,
                      .bottom = true});
  }
  return result;
}

bool tooClose(const Feature& feature, const Rect& body, double clearance)
{
  const Pin d{.x = feature.center.x - body.x, .y = feature.center.y - body.y};
  const Pin u = axisX(body.rotation), v = axisY(body.rotation);
  const double outX = std::max(std::abs(d.x * u.x + d.y * u.y) - body.hx, 0.0);
  const double outY = std::max(std::abs(d.x * v.x + d.y * v.y) - body.hy, 0.0);
  if (std::hypot(outX, outY) > feature.reach + clearance + 1e-9) return false;
  pads::Shape area;
  for (const Pin corner : bodyCorners(body)) area.points.push_back({corner.x, corner.y});
  return pads::gap(feature.copper, {area}) <= clearance + 1e-9;
}

double mountingGap(const Footprint& f)
{
  return f.body == Body::chip ? 0 : f.body_z - 0.4;
}

// Envelope above the laminate, including the markings and terminals in emitBody.
double mountedHeight(const Footprint& f)
{
  const double center = mountingGap(f) + f.body_z / 2;
  if (f.body == Body::axial || f.body == Body::diode) return center + (f.body_height + 0.04) / 2;
  if (f.body == Body::chip) return center + std::max(f.body_z, 0.72) / 2;
  const double marking = (f.body == Body::dip || f.body == Body::transistor) ? 0.04 : 0.0;
  return center + f.body_z / 2 + marking;
}

void emitBody(std::ostringstream& scad, const Placement& p, double thickness)
{
  if (!p.definition) {
    // Only the reserved area and the height are known, so the preview is a plain block.
    if (!p.land.contains("height")) return;
    const auto& body = p.land.at("body");
    scad << "translate([" << format(p.x) << "," << format(p.y) << ",0]) rotate([0,0," << p.rotation
         << "]) color([0.24,0.26,0.30]) translate([" << format(body.at("x")) << ","
         << format(body.at("y")) << "," << format(thickness + p.land.at("height").get<double>() / 2)
         << "]) cube([" << format(body.at("width")) << "," << format(body.at("height")) << ","
         << format(p.land.at("height")) << "],center=true);\n";
    return;
  }
  const auto& f = *p.definition;
  const double body_bottom = thickness + mountingGap(f);
  const double center_z = body_bottom + f.body_z / 2;
  scad << "translate([" << format(p.x) << "," << format(p.y) << ",0]) rotate([0,0," << p.rotation
       << "]) {\n";
  if (f.drill > 0) {
    scad << "  color([0.78,0.80,0.82]) for (p=[";
    for (std::size_t i = 0; i < f.pins.size(); ++i) {
      if (i) scad << ",";
      scad << "[" << format(f.pins[i].x) << "," << format(f.pins[i].y) << "]";
    }
    const bool horizontal = f.body == Body::axial || f.body == Body::diode;
    const double lead_height = horizontal ? center_z - thickness : f.body_z - 0.35;
    scad << "]) translate([p[0],p[1]," << format(thickness) << "]) cylinder(h=" << format(lead_height)
         << ",d=0.45);\n";
  }
  scad << "  color(" << f.color << ") translate([0,0," << format(center_z) << "]) ";
  switch (f.body) {
  case Body::axial:
  case Body::diode:
    scad << "rotate([0,90,0]) cylinder(h=" << format(f.body_width) << ",d=" << format(f.body_height)
         << ",center=true);\n";
    break;
  case Body::header:
  case Body::dip:
  case Body::chip:
    scad << "cube([" << format(f.body_width) << "," << format(f.body_height) << "," << format(f.body_z)
         << "],center=true);\n";
    break;
  case Body::transistor:
    scad << "scale([1," << format(f.body_height / f.body_width) << ",1]) cylinder(h=" << format(f.body_z)
         << ",d=" << format(f.body_width) << ",center=true);\n";
    break;
  }
  if (f.body == Body::axial || f.body == Body::diode || f.body == Body::dip) {
    const double edge = f.body_width / 2.0;
    const double joint_z = f.body == Body::dip ? body_bottom + 0.025 : center_z;
    scad << "  color([0.78,0.80,0.82]) union() {\n";
    for (const Pin pin : f.pins) {
      if (std::abs(pin.x) <= edge) continue;
      const double body_x = std::copysign(edge, pin.x);
      const double length = std::abs(pin.x - body_x) + 0.1;
      const double middle = (pin.x + body_x) / 2.0;
      scad << "    translate([" << format(middle) << "," << format(pin.y) << "," << format(joint_z)
           << "]) rotate([0,90,0]) cylinder(h=" << format(length) << ",d=0.45,center=true);\n";
    }
    scad << "  }\n";
  }
  if (f.body == Body::axial) {
    scad << "  color([0.82,0.68,0.28]) for (x=[-0.9,0.9]) translate([x,0," << format(center_z)
         << "]) rotate([0,90,0]) cylinder(h=0.3,d=" << format(f.body_height + 0.04)
         << ",center=true);\n";
  } else if (f.body == Body::diode) {
    scad << "  color([0.93,0.90,0.72]) translate([1.25,0," << format(center_z)
         << "]) rotate([0,90,0]) cylinder(h=0.28,d=" << format(f.body_height + 0.04)
         << ",center=true);\n";
  } else if (f.body == Body::dip || f.body == Body::transistor) {
    scad << "  color([0.92,0.91,0.80]) translate([-" << format(f.body_width / 2 - 0.55) << ","
         << format(f.pins.front().y) << "," << format(center_z + f.body_z / 2)
         << "]) cylinder(h=0.04,d=0.48);\n";
  } else if (f.body == Body::chip) {
    for (const double x : {-0.68, 0.68})
      scad << "  color([0.82,0.67,0.36]) translate([" << format(x) << ",0," << format(center_z)
           << "]) cube([0.64,1.28,0.72],center=true);\n";
  }
  scad << "}\n";
}

// A bottom part is its top side body turned over: half a turn about the footprint Y axis, with the top
// surface of the board mapped to z = 0. On a layer stack pcb() lifts all bodies to exploded layer 1,
// so bottom bodies go back down to the last layer.
void emitBottom(std::ostringstream& scad, Placement p, double thickness, bool stacked, int layers)
{
  const double x = p.x, y = p.y, angle = p.rotation;
  p.x = p.y = p.rotation = 0;
  std::ostringstream body;
  emitBody(body, p, thickness);
  if (body.str().empty()) return;
  scad << "translate([" << format(x) << "," << format(y) << ",0]) ";
  if (stacked) scad << "translate([0,0," << 1 - layers << "*explode_layers]) ";
  scad << "rotate([0,0," << angle << "]) rotate([0,180,0]) translate([0,0," << format(-thickness)
       << "]) {\n"
       << body.str() << "}\n";
}

}  // namespace

Json footprints(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("footprint catalog input must be an object");
  const bool filtered = args.contains("id");
  const std::string id = filtered ? fieldString(args, "id") : "";
  Json result = Json::array();
  for (const auto& item : catalog()) {
    if (filtered && item.id != id) continue;
    Json pins = Json::array();
    for (std::size_t i = 0; i < item.pins.size(); ++i)
      pins.push_back({{"number", i + 1}, {"x", item.pins[i].x}, {"y", item.pins[i].y}});
    result.push_back({{"id", item.id},
                      {"description", item.description},
                      {"pins", pins},
                      {"pad_diameter", item.pad_diameter},
                      {"drill", item.drill > 0 ? Json(item.drill) : Json(nullptr)},
                      {"body",
                       {{"width", item.body_width},
                        {"height", item.body_height},
                        {"z", item.body_z},
                        {"mountedHeight", mountedHeight(item)},
                        {"color", item.color}}}});
  }
  if (filtered && result.empty()) throw std::invalid_argument("unknown footprint: " + id);
  return {{"footprints", result}};
}

Json place(const Json& board)
{
  if (!board.is_object()) throw std::invalid_argument("board must be an object");
  if (!board.contains("width") || !board.contains("height"))
    throw std::invalid_argument("board width and height are required");
  const double width = numeric(board.at("width"), "width");
  const double height = numeric(board.at("height"), "height");
  const double thickness = fieldNumber(board, "thickness", 1.6);
  const double clearance = fieldNumber(board, "clearance", 0.2);
  if (width <= 0 || height <= 0 || thickness <= 0 || clearance < 0)
    throw std::invalid_argument(
      "board dimensions and thickness must be positive; clearance cannot be negative");
  if (width > 1'000'000 || height > 1'000'000 || thickness > 1000)
    throw std::invalid_argument("board dimensions exceed supported limits");

  const Json empty = Json::array();
  const Json& inputs = board.contains("placements") ? board.at("placements") : empty;
  if (!inputs.is_array() || inputs.size() > 512)
    throw std::invalid_argument("placements must be an array with at most 512 items");
  Json pads = board.contains("pads") ? board.at("pads") : Json::array();
  if (!pads.is_array()) throw std::invalid_argument("pads must be an array");
  std::set<std::string> pad_names;
  for (const auto& pad : pads) {
    if (!pad.is_object() || !pad.contains("name") || !pad.at("name").is_string())
      throw std::invalid_argument("existing pads must have string names");
    if (!pad_names.insert(pad.at("name").get<std::string>()).second)
      throw std::invalid_argument("existing pad names must be unique");
  }

  std::vector<Placement> placements;
  std::set<std::string> placement_names;
  for (const auto& value : inputs) {
    if (!value.is_object()) throw std::invalid_argument("each placement must be an object");
    const std::string name = fieldString(value, "name");
    if (!placement_names.insert(name).second)
      throw std::invalid_argument("placement names must be unique");
    const std::string id = fieldString(value, "footprint");
    const Footprint *definition = value.contains("land") ? nullptr : &findFootprint(id);
    const std::size_t padCount =
      definition ? definition->pins.size() : value.at("land").at("pads").size();
    if (!value.contains("x") || !value.contains("y"))
      throw std::invalid_argument("placement x and y are required");
    const double x = numeric(value.at("x"), "x");
    const double y = numeric(value.at("y"), "y");
    const double angle = rotation(value);
    const Json side = value.value("side", Json("top"));
    if (side != "top" && side != "bottom")
      throw std::invalid_argument("side of " + name + " must be top or bottom");
    const Json overhang = value.value("overhang", Json(false));
    if (!overhang.is_boolean())
      throw std::invalid_argument("overhang of " + name + " must be true or false");
    if (!value.contains("nets") || !value.at("nets").is_array() || value.at("nets").size() != padCount)
      throw std::invalid_argument("placement nets must match footprint pin count");
    std::vector<std::string> nets;
    for (const auto& net : value.at("nets")) {
      if (!net.is_string() || net.get<std::string>().empty())
        throw std::invalid_argument("placement nets must be non-empty strings");
      nets.push_back(net.get<std::string>());
    }
    std::string part_value;
    if (value.contains("value")) {
      if (!value.at("value").is_string())
        throw std::invalid_argument("placement value must be a string");
      part_value = value.at("value").get<std::string>();
    }
    placements.push_back({.name = name,
                          .footprint = id,
                          .value = part_value,
                          .x = x,
                          .y = y,
                          .rotation = angle,
                          .bottom = side == "bottom",
                          .overhang = overhang.get<bool>(),
                          .definition = definition,
                          .nets = std::move(nets),
                          .land = definition ? Json() : value.at("land")});
  }

  Json violations = Json::array();
  std::vector<Rect> bodies;
  Json drills = Json::array();
  const int layers = board.contains("layers") && board.at("layers").is_number_integer()
                       ? board.at("layers").get<int>()
                       : 1;
  const bool twoSided = std::ranges::any_of(placements, &Placement::bottom) &&
                        !std::ranges::all_of(placements, &Placement::bottom);
  std::vector<std::vector<Feature>> reaching;
  for (const auto& placement : placements) {
    const Rect body = bodyRect(placement);
    if (!placement.overhang)
      for (const Pin corner : bodyCorners(body)) {
        if (corner.x < clearance - 1e-9 || corner.y < clearance - 1e-9 ||
            corner.x > width - clearance + 1e-9 || corner.y > height - clearance + 1e-9) {
          violations.push_back({{"type", "body_out_of_bounds"}, {"item", placement.name}});
          break;
        }
      }
    bodies.push_back(body);
    Json own = Json::array(), ownDrills = Json::array();
    if (!placement.definition) expandLand(placement, layers, own, ownDrills);
    else {
      const auto& item = *placement.definition;
      for (std::size_t i = 0; i < item.pins.size(); ++i) {
        const Pin at = position(placement, item.pins[i]);
        Json pad{{"name", placement.name + "." + std::to_string(i + 1)},
                 {"net", placement.nets[i]},
                 {"x", at.x},
                 {"y", at.y},
                 {"diameter", item.pad_diameter}};
        if (item.drill > 0) pad["drill"] = item.drill;
        else if (placement.bottom) {
          if (layers < 2) needsLayers(placement.name, std::to_string(i + 1));
          pad["layer"] = layers;
        }
        own.push_back(std::move(pad));
      }
    }
    if (twoSided) reaching.push_back(features(own, ownDrills, layers));
    for (auto& pad : own) {
      const auto pad_name = pad.at("name").get<std::string>();
      if (!pad_names.insert(pad_name).second)
        throw std::invalid_argument("generated pad name collides with an existing pad: " + pad_name);
      pads.push_back(std::move(pad));
    }
    for (auto& drill : ownDrills) drills.push_back(std::move(drill));
  }
  // Courtyards collide only on one side. Pads, holes and leads that show on the other side of the board
  // need the same clearance to the bodies there.
  const auto reaches = [&](std::size_t from, std::size_t to) {
    for (const auto& feature : reaching[from])
      if ((placements[to].bottom ? feature.bottom : feature.top) &&
          tooClose(feature, bodies[to], clearance)) {
        violations.push_back({{"type", "body_collision"},
                              {"a", placements[from].name},
                              {"b", placements[to].name},
                              {"pad", feature.name},
                              {"required", clearance}});
        return;
      }
  };
  for (std::size_t i = 0; i < placements.size(); ++i) {
    for (std::size_t j = i + 1; j < placements.size(); ++j) {
      if (placements[i].bottom != placements[j].bottom) {
        reaches(i, j);
        reaches(j, i);
      } else if (collides(bodies[i], bodies[j], clearance))
        violations.push_back({{"type", "body_collision"},
                              {"a", placements[i].name},
                              {"b", placements[j].name},
                              {"required", clearance}});
    }
  }
  Json expanded = board;
  expanded.erase("placements");
  expanded["pads"] = std::move(pads);
  if (!drills.empty()) expanded["drills"] = std::move(drills);
  std::ostringstream scad;
  scad.precision(12);  // angles may have decimals
  for (const auto& placement : placements)
    if (placement.bottom) emitBottom(scad, placement, thickness, board.contains("layers"), layers);
    else emitBody(scad, placement, thickness);
  Json bom = Json::array();
  for (const auto& placement : placements) {
    Json pins = Json::array();
    for (std::size_t i = 0; i < placement.nets.size(); ++i) {
      const Json number = placement.definition ? Json(i + 1) : placement.land.at("pads")[i].at("number");
      pins.push_back(
        {{"number", number},
         {"name", placement.name + "." +
                    (number.is_string() ? number.get<std::string>() : std::to_string(i + 1))},
         {"net", placement.nets[i]}});
    }
    bom.push_back({{"name", placement.name},
                   {"footprint", placement.footprint},
                   {"value", placement.value},
                   {"x", placement.x},
                   {"y", placement.y},
                   {"rotation", placement.rotation},
                   {"pins", pins}});
    if (std::floor(placement.rotation) == placement.rotation)
      bom.back()["rotation"] = static_cast<int>(placement.rotation);
    if (placement.bottom) bom.back()["side"] = "bottom";
    if (placement.overhang) bom.back()["overhang"] = true;
    if (!placement.definition && placement.land.at("inBom") != true) bom.back()["inBom"] = false;
  }
  return {{"board", std::move(expanded)},
          {"bodies", scad.str()},
          {"bom", bom},
          {"valid", violations.empty()},
          {"violations", violations}};
}

}  // namespace scadagent
