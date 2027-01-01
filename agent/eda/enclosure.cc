#include "enclosure.h"

#include "../footprints/footprints.h"
#include "agent.h"
#include "footprints/body.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <format>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

double numeric(const Json& value, const std::string& field)
{
  if (!value.is_number()) throw std::invalid_argument(field + " must be numeric");
  const double result = value.get<double>();
  if (!std::isfinite(result) || std::abs(result) > 1'000'000.0)
    throw std::invalid_argument(field + " must be finite and within +/-1000000 mm");
  return result;
}
double field(const Json& object, const char *key, double fallback)
{
  return object.contains(key) ? numeric(object.at(key), key) : fallback;
}
std::string format(double value)
{
  char buffer[64];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general);
  if (result.ec != std::errc{}) throw std::invalid_argument("cannot format enclosure dimension");
  return {buffer, result.ptr};
}

struct Placement {
  std::string name;
  std::string footprint;
  double x, y, width, depth, body_z;  // width and depth of the axis-aligned bounds
  double rotation;
  double local_width, local_depth;  // of the rectangle before it is turned
  bool bottom, overhang;
  double below = 0;  // past the far side of the board
  double sunk = 0;   // under the surface that carries the part, where it is past the board edge
};
struct Hole {
  double x, y, diameter;
};
struct Support {
  double x, y, hole_diameter;
};

double rotation(const Json& item)
{
  const double angle = field(item, "rotation", 0.0);
  if (angle < 0 || angle >= 360)
    throw std::invalid_argument("placement rotation must be in [0,360) degrees");
  return angle;
}

bool quarterTurn(double angle)
{
  return angle == 0 || angle == 90 || angle == 180 || angle == 270;
}

// Width and depth of the axis-aligned bounds of a turned rectangle.
std::pair<double, double> turnedSize(double width, double depth, double angle)
{
  if (angle == 0 || angle == 180) return {width, depth};
  if (angle == 90 || angle == 270) return {depth, width};
  const double radians = angle * std::numbers::pi / 180;
  const double c = std::abs(std::cos(radians)), s = std::abs(std::sin(radians));
  return {width * c + depth * s, width * s + depth * c};
}

// Counterclockwise. Quarter turns stay exact.
std::pair<double, double> turned(double x, double y, double angle)
{
  if (angle == 0) return {x, y};
  if (angle == 90) return {-y, x};
  if (angle == 180) return {-x, -y};
  if (angle == 270) return {y, -x};
  const double radians = angle * std::numbers::pi / 180;
  const double c = std::cos(radians), s = std::sin(radians);
  return {x * c - y * s, x * s + y * c};
}

// True if a post of this radius at (x, y) cuts into the rectangle of the part.
bool postHits(const Placement& item, double x, double y, double radius)
{
  double dx, dy;
  if (quarterTurn(item.rotation)) {
    dx = std::max({item.x - item.width / 2 - x, 0.0, x - (item.x + item.width / 2)});
    dy = std::max({item.y - item.depth / 2 - y, 0.0, y - (item.y + item.depth / 2)});
  } else {
    const auto [u, v] = turned(x - item.x, y - item.y, 360 - item.rotation);
    dx = std::max(std::abs(u) - item.local_width / 2, 0.0);
    dy = std::max(std::abs(v) - item.local_depth / 2, 0.0);
  }
  return dx * dx + dy * dy < radius * radius;
}

std::vector<Placement> parsePlacements(const Json& board, double board_width, double board_height,
                                       double board_thickness)
{
  const Json empty = Json::array();
  const Json& list = board.contains("placements") ? board.at("placements")
                     : board.contains("bom")      ? board.at("bom")
                                                  : empty;
  if (!list.is_array() || list.size() > 512)
    throw std::invalid_argument("board placements must be an array with at most 512 items");
  const Json all = footprints(Json::object()).at("footprints");
  std::vector<Placement> result;
  result.reserve(list.size());
  for (const Json& item : list) {
    if (!item.is_object() || !item.contains("name") || !item.at("name").is_string() ||
        !item.contains("footprint") || !item.at("footprint").is_string() || !item.contains("x") ||
        !item.contains("y"))
      throw std::invalid_argument("each placement needs string name/footprint and numeric x/y");
    const std::string id = item.at("footprint").get<std::string>();
    const double angle = rotation(item);
    const Json side = item.value("side", Json("top"));
    const Json overhang = item.value("overhang", Json(false));
    if (side != "top" && side != "bottom")
      throw std::invalid_argument("placement side must be top or bottom");
    if (!overhang.is_boolean()) throw std::invalid_argument("placement overhang must be true or false");
    const bool bottom = side == "bottom";
    if (item.contains("land")) {
      const auto& shape = item.at("land");
      const auto name = item.at("name").get<std::string>();
      if (!shape.contains("height"))
        throw std::invalid_argument("Set height in mm on the library component of " + name +
                                    " before checking a case");
      const auto& area = shape.at("body");
      for (const auto *key : {"x", "y", "width", "height"})
        numeric(area.at(key), std::string("body ") + key);
      const double tall = numeric(shape.at("height"), "component height");
      const auto room = body::occupied(shape, board_thickness);
      const auto [dx, dy] = turned(bottom ? -room.x : room.x, room.y, angle);
      const auto [width, depth] = turnedSize(room.width, room.height, angle);
      const double originX = numeric(item.at("x"), "placement x"),
                   originY = numeric(item.at("y"), "placement y");
      double sunk = 0;
      if (overhang.get<bool>())
        sunk = body::sunk(shape, [&](double x, double y) {
          const auto [u, v] = turned(bottom ? -x : x, y, angle);
          return originX + u < -1e-9 || originY + v < -1e-9 || originX + u > board_width + 1e-9 ||
                 originY + v > board_height + 1e-9;
        });
      result.push_back({.name = name,
                        .footprint = id,
                        .x = originX + dx,
                        .y = originY + dy,
                        .width = width,
                        .depth = depth,
                        .body_z = tall,
                        .rotation = angle,
                        .local_width = room.width,
                        .local_depth = room.height,
                        .bottom = bottom,
                        .overhang = overhang.get<bool>(),
                        .below = room.below,
                        .sunk = sunk});
      continue;
    }
    const auto found = std::ranges::find_if(all, [&](const Json& fp) { return fp.at("id") == id; });
    if (found == all.end()) throw std::invalid_argument("unknown footprint: " + id);
    const Json& body = found->at("body");
    const double bodyWidth = numeric(body.at("width"), "footprint body width");
    const double bodyDepth = numeric(body.at("height"), "footprint body height");
    const auto [width, depth] = turnedSize(bodyWidth, bodyDepth, angle);
    result.push_back({.name = item.at("name").get<std::string>(),
                      .footprint = id,
                      .x = numeric(item.at("x"), "placement x"),
                      .y = numeric(item.at("y"), "placement y"),
                      .width = width,
                      .depth = depth,
                      .body_z = numeric(body.at("mountedHeight"), "mounted component height"),
                      .rotation = angle,
                      .local_width = bodyWidth,
                      .local_depth = bodyDepth,
                      .bottom = bottom,
                      .overhang = overhang.get<bool>()});
  }
  return result;
}

std::vector<Hole> parseHoles(const Json& board)
{
  const Json empty = Json::array();
  const Json& list = board.contains("holes") ? board.at("holes") : empty;
  if (!list.is_array() || list.size() > 128)
    throw std::invalid_argument("board holes must be an array with at most 128 items");
  std::vector<Hole> result;
  for (const Json& item : list) {
    if (!item.is_object() || !item.contains("x") || !item.contains("y"))
      throw std::invalid_argument("each board hole needs x and y");
    const double diameter = item.contains("diameter") ? numeric(item.at("diameter"), "hole diameter")
                            : item.contains("drill")  ? numeric(item.at("drill"), "hole drill")
                                                      : 0.0;
    if (diameter <= 0) throw std::invalid_argument("board hole needs a positive diameter or drill");
    result.push_back({.x = numeric(item.at("x"), "hole x"),
                      .y = numeric(item.at("y"), "hole y"),
                      .diameter = diameter});
  }
  return result;
}

void conflict(Json& list, std::string type, Json details = Json::object())
{
  details["type"] = std::move(type);
  list.push_back(std::move(details));
}

}  // namespace

Json enclosure(const Json& args)
{
  if (!args.is_object() || !args.contains("board") || !args.at("board").is_object() ||
      !args.contains("housing") || !args.at("housing").is_object())
    throw std::invalid_argument("enclosure needs object fields 'board' and 'housing'");
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (key != "board" && key != "housing")
      throw std::invalid_argument("unsupported enclosure argument: " + key);
  }
  const Json& board = args.at("board");
  const Json& housing = args.at("housing");
  for (const auto& [key, value] : housing.items()) {
    (void)value;
    if (key != "width" && key != "height" && key != "depth" && key != "wall" && key != "base" &&
        key != "lid" && key != "clearance" && key != "headroom" && key != "corner_radius" &&
        key != "standoff_height" && key != "post_diameter" && key != "screw_clearance")
      throw std::invalid_argument("unsupported housing parameter: " + key);
  }
  if (!board.contains("width") || !board.contains("height"))
    throw std::invalid_argument("board width and height are required");
  const double board_width = numeric(board.at("width"), "board width");
  const double board_height = numeric(board.at("height"), "board height");
  const double board_thickness = field(board, "thickness", 1.6);
  if (board_width <= 0 || board_height <= 0 || board_thickness <= 0)
    throw std::invalid_argument("board width, height, and thickness must be positive");

  const double wall = field(housing, "wall", 2.0);
  const double base = field(housing, "base", 2.0);
  const double lid = field(housing, "lid", 2.0);
  const double clearance = field(housing, "clearance", 1.0);
  const double headroom = field(housing, "headroom", 2.0);
  const double corner_radius = field(housing, "corner_radius", 2.0);
  const double post_diameter = field(housing, "post_diameter", 6.0);
  const double screw_clearance = field(housing, "screw_clearance", 3.2);
  if (wall <= 0 || base <= 0 || lid <= 0 || clearance < 0 || headroom < 0 || corner_radius < 0 ||
      post_diameter <= 0 || screw_clearance <= 0)
    throw std::invalid_argument(
      "wall, base, lid, post and screw dimensions must be positive; clearances cannot be negative");

  const auto placements = parsePlacements(board, board_width, board_height, board_thickness);
  const auto holes = parseHoles(board);
  // How far parts reach above the board and below it. What passes through the board counts on the far
  // side of its part.
  double max_body_z = 0.0, max_bottom_z = 0.0;
  for (const auto& item : placements) {
    max_body_z = std::max(max_body_z, item.bottom ? item.below : item.body_z);
    max_bottom_z = std::max(max_bottom_z, item.bottom ? item.body_z : item.below);
  }
  // Parts below the board need the space between it and the floor of the case.
  const double standoff =
    field(housing, "standoff_height", max_bottom_z > 0 ? std::max(3.0, max_bottom_z + clearance) : 3.0);
  if (standoff < 0) throw std::invalid_argument("standoff_height cannot be negative");

  const double min_width = board_width + 2 * (wall + clearance);
  const double min_height = board_height + 2 * (wall + clearance);
  const double min_outer_z = base + standoff + board_thickness + max_body_z + headroom + lid;
  const double outer_width = field(housing, "width", min_width);
  const double outer_height = field(housing, "height", min_height);
  const double outer_z = field(housing, "depth", min_outer_z);
  if (outer_width <= 0 || outer_height <= 0 || outer_z <= 0)
    throw std::invalid_argument("housing dimensions must be positive");
  const double tray_height = outer_z - lid;
  const double inner_width = outer_width - 2 * wall;
  const double inner_height = outer_height - 2 * wall;
  const double offset_x = (outer_width - board_width) / 2.0;
  const double offset_y = (outer_height - board_height) / 2.0;
  const double offset_z = base + standoff;

  Json violations = Json::array();
  std::vector<Support> supports;
  supports.reserve(holes.size());
  for (const Hole& hole : holes)
    supports.push_back({.x = hole.x, .y = hole.y, .hole_diameter = hole.diameter});
  if (supports.empty()) {
    const double margin = post_diameter / 2 + clearance;
    if (board_width < 2 * margin || board_height < 2 * margin) {
      conflict(violations, "board_too_small_for_support_posts",
               Json{{"minimum_width", 2 * margin}, {"minimum_height", 2 * margin}});
      supports.push_back({.x = board_width / 2, .y = board_height / 2, .hole_diameter = 0.0});
    } else {
      supports = {{.x = margin, .y = margin, .hole_diameter = 0.0},
                  {.x = board_width - margin, .y = margin, .hole_diameter = 0.0},
                  {.x = margin, .y = board_height - margin, .hole_diameter = 0.0},
                  {.x = board_width - margin, .y = board_height - margin, .hole_diameter = 0.0}};
    }
  }
  if (outer_width + 1e-9 < min_width)
    conflict(violations, "housing_width_too_small",
             Json{{"required", min_width}, {"actual", outer_width}});
  if (outer_height + 1e-9 < min_height)
    conflict(violations, "housing_height_too_small",
             Json{{"required", min_height}, {"actual", outer_height}});
  if (outer_z + 1e-9 < min_outer_z)
    conflict(violations, "housing_z_too_small", Json{{"required", min_outer_z}, {"actual", outer_z}});
  if (inner_width <= 0 || inner_height <= 0 || tray_height <= base)
    conflict(violations, "housing_interior_collapsed");

  Json placement_preview = Json::array();
  for (const auto& item : placements) {
    const double left = item.x - item.width / 2;
    const double right = item.x + item.width / 2;
    const double bottom = item.y - item.depth / 2;
    const double top = item.y + item.depth / 2;
    if (!item.overhang &&
        (left < -1e-9 || bottom < -1e-9 || right > board_width + 1e-9 || top > board_height + 1e-9))
      conflict(violations, "component_outside_board",
               Json{{"item", item.name}, {"bounds", Json::array({left, bottom, right, top})}});
    if (!item.overhang &&
        (left < clearance - 1e-9 || bottom < clearance - 1e-9 ||
         right > board_width - clearance + 1e-9 || top > board_height - clearance + 1e-9))
      conflict(violations, "component_board_edge_clearance",
               Json{{"item", item.name}, {"required", clearance}});
    const double over = item.bottom ? item.below : item.body_z;
    const double under = item.bottom ? item.body_z : item.below;
    const double required_depth = offset_z + board_thickness + over + headroom + lid;
    if ((item.bottom || under > 0) && standoff + 1e-9 < under + clearance)
      conflict(violations, "component_standoff_clearance",
               Json{{"item", item.name}, {"required", under + clearance}, {"actual", standoff}});
    if ((!item.bottom || over > 0) && outer_z + 1e-9 < required_depth)
      conflict(violations, "component_height_clearance",
               Json{{"item", item.name}, {"required", required_depth}, {"actual", outer_z}});
    Json preview{{"name", item.name},
                 {"footprint", item.footprint},
                 {"center", Json::array({item.x, item.y})},
                 {"bounds", Json::array({left, bottom, right, top})},
                 {"body_z", item.body_z}};
    if (item.bottom) {
      preview["side"] = "bottom";
      preview["housing_bottom"] = offset_z - item.body_z;
    } else preview["housing_top"] = offset_z + board_thickness + item.body_z;
    if (item.overhang) preview["overhang"] = true;
    placement_preview.push_back(std::move(preview));
  }

  // An overhanging part that reaches a wall of the tray gets an opening through it.
  Json openings = Json::array();
  std::string cuts;
  for (const auto& item : placements) {
    if (!item.overhang) continue;
    const double left = item.x - item.width / 2, right = item.x + item.width / 2;
    const double front = item.y - item.depth / 2, back = item.y + item.depth / 2;
    Json walls = Json::array();
    std::string lowX = "board_offset[0]+" + format(left - clearance);
    std::string highX = "board_offset[0]+" + format(right + clearance);
    std::string lowY = "board_offset[1]+" + format(front - clearance);
    std::string highY = "board_offset[1]+" + format(back + clearance);
    // The same box in numbers, for the solid model of `mechanical`.
    double x0 = offset_x + left - clearance, x1 = offset_x + right + clearance;
    double y0 = offset_y + front - clearance, y1 = offset_y + back + clearance;
    if (offset_x + left < wall - 1e-9) {
      walls.push_back("left");
      lowX = "-0.01";
      x0 = -0.01;
    }
    if (offset_x + right > outer_width - wall + 1e-9) {
      walls.push_back("right");
      highX = "case_width+0.01";
      x1 = outer_width + 0.01;
    }
    if (offset_y + front < wall - 1e-9) {
      walls.push_back("front");
      lowY = "-0.01";
      y0 = -0.01;
    }
    if (offset_y + back > outer_height - wall + 1e-9) {
      walls.push_back("back");
      highY = "case_height+0.01";
      y1 = outer_height + 0.01;
    }
    if (walls.empty()) continue;
    const double surface = item.bottom ? offset_z - item.body_z : offset_z + board_thickness;
    // Past the board edge the part may also reach under the surface that carries it.
    const double low = std::max(base, surface - (item.bottom ? 0 : item.sunk) - clearance);
    const double high = surface + item.body_z + (item.bottom ? item.sunk : 0) + clearance;
    cuts += std::format("translate([{},{},{}]) cube([({})-({}),({})-({}),{}]);\n", lowX, lowY,
                        format(low), highX, lowX, highY, lowY, format(high - low));
    openings.push_back({{"name", item.name},
                        {"walls", walls},
                        {"x", Json::array({x0, x1})},
                        {"y", Json::array({y0, y1})},
                        {"z", Json::array({low, high})}});
  }
  std::vector<std::string> placement_names;
  placement_names.reserve(placements.size());
  for (const auto& item : placements) placement_names.push_back(item.name);
  std::ranges::sort(placement_names);
  if (std::ranges::adjacent_find(placement_names) != placement_names.end())
    conflict(violations, "duplicate_placement_name");

  const double post_radius = post_diameter / 2;
  if (holes.empty()) {
    for (std::size_t i = 0; i < supports.size(); ++i) {
      const Support& support = supports[i];
      for (const auto& item : placements) {
        if (postHits(item, support.x, support.y, post_radius))
          conflict(violations, "support_post_component_interference",
                   Json{{"support", i}, {"item", item.name}, {"post_diameter", post_diameter}});
      }
    }
  }

  Json hole_preview = Json::array();
  for (std::size_t i = 0; i < holes.size(); ++i) {
    const Hole& hole = holes[i];
    if (hole.diameter < screw_clearance)
      conflict(violations, "board_hole_too_small_for_screw",
               Json{{"hole", i}, {"required", screw_clearance}, {"actual", hole.diameter}});
    if (hole.diameter >= post_diameter)
      conflict(violations, "board_hole_larger_than_post",
               Json{{"hole", i}, {"post_diameter", post_diameter}, {"hole_diameter", hole.diameter}});
    if (hole.x - post_radius < clearance || hole.y - post_radius < clearance ||
        hole.x + post_radius > board_width - clearance ||
        hole.y + post_radius > board_height - clearance)
      conflict(violations, "mounting_post_edge_clearance",
               Json{{"hole", i}, {"required", post_radius + clearance}});
    for (const auto& item : placements) {
      if (postHits(item, hole.x, hole.y, post_radius))
        conflict(violations, "mounting_post_component_interference",
                 Json{{"hole", i}, {"item", item.name}, {"post_diameter", post_diameter}});
    }
    hole_preview.push_back({{"center", Json::array({hole.x, hole.y})},
                            {"diameter", hole.diameter},
                            {"housing_center", Json::array({offset_x + hole.x, offset_y + hole.y})}});
  }

  const double safe_corner =
    std::min(corner_radius, std::max(0.0, std::min(outer_width, outer_height) / 2 - 0.01));
  if (safe_corner + 1e-9 < corner_radius)
    conflict(violations, "corner_radius_too_large",
             Json{{"requested", corner_radius}, {"maximum", safe_corner}});
  std::string scad;
  scad += "// Parametric enclosure preview; translate the separate PCB by board_offset.\n";
  scad += "board_width=" + format(board_width) + "; board_height=" + format(board_height) + ";\n";
  scad += "board_thickness=" + format(board_thickness) + "; max_body_z=" + format(max_body_z) + ";\n";
  if (max_bottom_z > 0) scad += "max_bottom_body_z=" + format(max_bottom_z) + ";\n";
  scad += "case_width=" + format(outer_width) + "; case_height=" + format(outer_height) + ";\n";
  scad += "case_depth=" + format(outer_z) + ";\n";
  scad +=
    "case_wall=" + format(wall) + "; case_base=" + format(base) + "; case_lid=" + format(lid) + ";\n";
  scad += "case_clearance=" + format(clearance) + "; case_headroom=" + format(headroom) + ";\n";
  scad += "standoff_height=" + format(standoff) + "; case_radius=" + format(safe_corner) + ";\n";
  scad += "inner_width=case_width-2*case_wall; inner_height=case_height-2*case_wall;\n";
  scad += "tray_height=case_depth-case_lid;\n";
  scad +=
    "board_offset=[(case_width-board_width)/2,(case_height-board_height)/"
    "2,case_base+standoff_height];\n";
  scad += "max_board_width=case_width-2*(case_wall+case_clearance);\n";
  scad += "max_board_height=case_height-2*(case_wall+case_clearance);\n";
  scad +=
    "max_board_thickness=case_depth-case_base-standoff_height-max_body_z-case_headroom-case_lid;\n";
  scad +=
    "assert(case_wall>0 && case_base>0 && case_lid>0 && standoff_height>=0, \"invalid case "
    "thickness\");\n";
  scad +=
    "assert(case_radius>=0 && case_headroom>=0 && case_clearance>=0, \"invalid case clearance\");\n";
  scad +=
    "assert(case_width+1e-9>=board_width+2*(case_wall+case_clearance), \"board exceeds case width\");\n";
  scad +=
    "assert(case_height+1e-9>=board_height+2*(case_wall+case_clearance), \"board exceeds case "
    "height\");\n";
  scad +=
    "assert(case_depth+1e-9>=case_base+standoff_height+board_thickness+max_body_z+case_headroom+case_"
    "lid, "
    "\"components exceed case depth\");\n";
  if (max_bottom_z > 0)
    scad +=
      "assert(standoff_height+1e-9>=max_bottom_body_z+case_clearance, "
      "\"components exceed the standoff height\");\n";
  scad += "$fn=48;\n";
  scad +=
    "module _agent_case_outline() { translate([case_radius,case_radius]) offset(r=case_radius) "
    "square([case_width-2*case_radius,case_height-2*case_radius]); }\n";
  scad +=
    "module _agent_case_tray() { difference() { linear_extrude(height=tray_height) "
    "_agent_case_outline();\n";
  scad +=
    "translate([case_wall,case_wall,case_base]) "
    "cube([inner_width,inner_height,max(0.01,tray_height-case_base+0.02)]);\n";
  for (const Hole& hole : holes) {
    scad += "translate([board_offset[0]+" + format(hole.x) + ",board_offset[1]+" + format(hole.y) +
            ",-0.01]) cylinder(h=case_base+standoff_height+0.02,d=" + format(hole.diameter) + ");\n";
  }
  scad += cuts + "} }\n_agent_case_tray();\n";
  if (standoff > 0) {
    for (const Support& support : supports) {
      scad += "translate([board_offset[0]+" + format(support.x) + ",board_offset[1]+" +
              format(support.y) + ",case_base]) ";
      if (support.hole_diameter > 0) {
        scad += "difference() { cylinder(h=standoff_height,d=" + format(post_diameter) +
                "); "
                "translate([0,0,-0.01]) cylinder(h=standoff_height+0.02,d=" +
                format(support.hole_diameter) + "); }\n";
      } else {
        scad += "cylinder(h=standoff_height,d=" + format(post_diameter) + ");\n";
      }
    }
  }
  scad += "translate([0,0,tray_height+1]) linear_extrude(height=case_lid) _agent_case_outline();\n";

  const double max_board_width = inner_width - 2 * clearance;
  const double max_board_height = inner_height - 2 * clearance;
  const double max_board_thickness = outer_z - base - standoff - max_body_z - headroom - lid;
  Json support_preview = Json::array();
  for (const auto& support : supports)
    support_preview.push_back(
      {{"center", Json::array({support.x, support.y})},
       {"housing_center", Json::array({offset_x + support.x, offset_y + support.y})},
       {"post_diameter", post_diameter},
       {"hole_diameter", support.hole_diameter}});

  Json preview{
    {"board_width", board_width},
    {"board_height", board_height},
    {"board_thickness", board_thickness},
    {"max_component_body_z", max_body_z},
    {"placements", std::move(placement_preview)},
    {"holes", std::move(hole_preview)},
    {"supports", std::move(support_preview)},
    {"minimum_outer", {{"width", min_width}, {"height", min_height}, {"depth", min_outer_z}}},
    {"max_board",
     {{"width", max_board_width}, {"height", max_board_height}, {"thickness", max_board_thickness}}},
    {"actual_outer", {{"width", outer_width}, {"height", outer_height}, {"depth", outer_z}}},
    {"interior",
     {{"width", inner_width}, {"height", inner_height}, {"available_depth", tray_height - base}}}};
  if (max_bottom_z > 0) preview["max_bottom_component_body_z"] = max_bottom_z;
  if (!openings.empty()) preview["openings"] = std::move(openings);
  return Json{{"valid", violations.empty()},
              {"violations", violations},
              {"conflicts", violations},
              {"scad", scad},
              {"board_offset", {{"x", offset_x}, {"y", offset_y}, {"z", offset_z}}},
              {"constraint_preview", std::move(preview)}};
}

}  // namespace scadagent::eda
