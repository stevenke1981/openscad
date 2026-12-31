#include "agent.h"
#include <ios>
#include <cstdint>
#include <cstddef>
#include <utility>
#include "footprints.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <iomanip>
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

int rotation(const Json& placement)
{
  if (!placement.contains("rotation")) return 0;
  const double angle = numeric(placement.at("rotation"), "rotation");
  if (angle != 0 && angle != 90 && angle != 180 && angle != 270)
    throw std::invalid_argument("rotation must be 0, 90, 180, or 270 degrees");
  return static_cast<int>(angle);
}

Pin rotatePin(Pin pin, int angle)
{
  switch (angle) {
  case 90:  return {.x = -pin.y, .y = pin.x};
  case 180: return {.x = -pin.x, .y = -pin.y};
  case 270: return {.x = pin.y, .y = -pin.x};
  default:  return pin;
  }
}

struct Placement {
  std::string name;
  std::string footprint;
  std::string value;
  double x;
  double y;
  int rotation;
  const Footprint *definition;
  std::vector<std::string> nets;
};

struct Rect {
  double x;
  double y;
  double hx;
  double hy;
  int rotation;
};

Pin axisX(int angle)
{
  return rotatePin({.x = 1, .y = 0}, angle);
}
Pin axisY(int angle)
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

std::vector<Pin> bodyCorners(double x, double y, const Footprint& item, int angle)
{
  const std::array<Pin, 4> local{{{.x = -item.body_width / 2, .y = -item.body_height / 2},
                                  {.x = -item.body_width / 2, .y = item.body_height / 2},
                                  {.x = item.body_width / 2, .y = -item.body_height / 2},
                                  {.x = item.body_width / 2, .y = item.body_height / 2}}};
  std::vector<Pin> result;
  for (const Pin corner : local) {
    const Pin rotated = rotatePin(corner, angle);
    result.push_back({.x = x + rotated.x, .y = y + rotated.y});
  }
  return result;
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
    const auto& definition = findFootprint(id);
    if (!value.contains("x") || !value.contains("y"))
      throw std::invalid_argument("placement x and y are required");
    const double x = numeric(value.at("x"), "x");
    const double y = numeric(value.at("y"), "y");
    const int angle = rotation(value);
    if (!value.contains("nets") || !value.at("nets").is_array() ||
        value.at("nets").size() != definition.pins.size())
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
                          .definition = &definition,
                          .nets = std::move(nets)});
  }

  Json violations = Json::array();
  std::vector<Rect> bodies;
  for (const auto& placement : placements) {
    const auto& item = *placement.definition;
    for (const Pin corner : bodyCorners(placement.x, placement.y, item, placement.rotation)) {
      if (corner.x < clearance - 1e-9 || corner.y < clearance - 1e-9 ||
          corner.x > width - clearance + 1e-9 || corner.y > height - clearance + 1e-9) {
        violations.push_back({{"type", "body_out_of_bounds"}, {"item", placement.name}});
        break;
      }
    }
    bodies.push_back({.x = placement.x,
                      .y = placement.y,
                      .hx = item.body_width / 2,
                      .hy = item.body_height / 2,
                      .rotation = placement.rotation});
    for (std::size_t i = 0; i < item.pins.size(); ++i) {
      const Pin offset = rotatePin(item.pins[i], placement.rotation);
      const std::string pad_name = placement.name + "." + std::to_string(i + 1);
      if (!pad_names.insert(pad_name).second)
        throw std::invalid_argument("generated pad name collides with an existing pad: " + pad_name);
      Json pad{{"name", pad_name},
               {"net", placement.nets[i]},
               {"x", placement.x + offset.x},
               {"y", placement.y + offset.y},
               {"diameter", item.pad_diameter}};
      if (item.drill > 0) pad["drill"] = item.drill;
      pads.push_back(std::move(pad));
    }
  }
  for (std::size_t i = 0; i < placements.size(); ++i) {
    for (std::size_t j = i + 1; j < placements.size(); ++j) {
      if (collides(bodies[i], bodies[j], clearance))
        violations.push_back({{"type", "body_collision"},
                              {"a", placements[i].name},
                              {"b", placements[j].name},
                              {"required", clearance}});
    }
  }
  Json expanded = board;
  expanded.erase("placements");
  expanded["pads"] = std::move(pads);
  std::ostringstream scad;
  for (const auto& placement : placements) emitBody(scad, placement, thickness);
  Json bom = Json::array();
  for (const auto& placement : placements) {
    Json pins = Json::array();
    for (std::size_t i = 0; i < placement.nets.size(); ++i)
      pins.push_back({{"number", i + 1},
                      {"name", placement.name + "." + std::to_string(i + 1)},
                      {"net", placement.nets[i]}});
    bom.push_back({{"name", placement.name},
                   {"footprint", placement.footprint},
                   {"value", placement.value},
                   {"x", placement.x},
                   {"y", placement.y},
                   {"rotation", placement.rotation},
                   {"pins", pins}});
  }
  return {{"board", std::move(expanded)},
          {"bodies", scad.str()},
          {"bom", bom},
          {"valid", violations.empty()},
          {"violations", violations}};
}

}  // namespace scadagent
