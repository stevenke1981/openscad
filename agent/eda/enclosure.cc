#include "enclosure.h"

#include "../footprints/footprints.h"
#include "agent.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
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
  double x, y, width, depth, body_z;
  int rotation;
};
struct Hole {
  double x, y, diameter;
};
struct Support {
  double x, y, hole_diameter;
};

int rotation(const Json& item)
{
  const double angle = field(item, "rotation", 0.0);
  if (angle != 0 && angle != 90 && angle != 180 && angle != 270)
    throw std::invalid_argument("placement rotation must be 0, 90, 180, or 270 degrees");
  return static_cast<int>(angle);
}

std::vector<Placement> parsePlacements(const Json& board)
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
    const int angle = rotation(item);
    if (item.contains("land")) {
      const auto& shape = item.at("land");
      const auto name = item.at("name").get<std::string>();
      if (!shape.contains("height"))
        throw std::invalid_argument("Set height in mm on the library component of " + name +
                                    " before checking a case");
      const auto& area = shape.at("body");
      double dx = numeric(area.at("x"), "body x"), dy = numeric(area.at("y"), "body y");
      double width = numeric(area.at("width"), "body width"),
             depth = numeric(area.at("height"), "body height");
      for (int turn = 0; turn < angle; turn += 90) {
        std::swap(width, depth);
        dx = -std::exchange(dy, dx);
      }
      result.push_back({.name = name,
                        .footprint = id,
                        .x = numeric(item.at("x"), "placement x") + dx,
                        .y = numeric(item.at("y"), "placement y") + dy,
                        .width = width,
                        .depth = depth,
                        .body_z = numeric(shape.at("height"), "component height"),
                        .rotation = angle});
      continue;
    }
    const auto found = std::ranges::find_if(all, [&](const Json& fp) { return fp.at("id") == id; });
    if (found == all.end()) throw std::invalid_argument("unknown footprint: " + id);
    const Json& body = found->at("body");
    double width = numeric(body.at("width"), "footprint body width");
    double depth = numeric(body.at("height"), "footprint body height");
    if (angle == 90 || angle == 270) std::swap(width, depth);
    result.push_back({.name = item.at("name").get<std::string>(),
                      .footprint = id,
                      .x = numeric(item.at("x"), "placement x"),
                      .y = numeric(item.at("y"), "placement y"),
                      .width = width,
                      .depth = depth,
                      .body_z = numeric(body.at("mountedHeight"), "mounted component height"),
                      .rotation = angle});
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

  const auto placements = parsePlacements(board);
  const auto holes = parseHoles(board);
  const double standoff = field(housing, "standoff_height", 3.0);
  if (standoff < 0) throw std::invalid_argument("standoff_height cannot be negative");
  double max_body_z = 0.0;
  for (const auto& item : placements) max_body_z = std::max(max_body_z, item.body_z);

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
    if (left < -1e-9 || bottom < -1e-9 || right > board_width + 1e-9 || top > board_height + 1e-9)
      conflict(violations, "component_outside_board",
               Json{{"item", item.name}, {"bounds", Json::array({left, bottom, right, top})}});
    if (left < clearance - 1e-9 || bottom < clearance - 1e-9 || right > board_width - clearance + 1e-9 ||
        top > board_height - clearance + 1e-9)
      conflict(violations, "component_board_edge_clearance",
               Json{{"item", item.name}, {"required", clearance}});
    const double required_depth = offset_z + board_thickness + item.body_z + headroom + lid;
    if (outer_z + 1e-9 < required_depth)
      conflict(violations, "component_height_clearance",
               Json{{"item", item.name}, {"required", required_depth}, {"actual", outer_z}});
    placement_preview.push_back({{"name", item.name},
                                 {"footprint", item.footprint},
                                 {"center", Json::array({item.x, item.y})},
                                 {"bounds", Json::array({left, bottom, right, top})},
                                 {"body_z", item.body_z},
                                 {"housing_top", offset_z + board_thickness + item.body_z}});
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
        const double dx =
          std::max({item.x - item.width / 2 - support.x, 0.0, support.x - (item.x + item.width / 2)});
        const double dy =
          std::max({item.y - item.depth / 2 - support.y, 0.0, support.y - (item.y + item.depth / 2)});
        if (dx * dx + dy * dy < post_radius * post_radius)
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
      const double dx =
        std::max({item.x - item.width / 2 - hole.x, 0.0, hole.x - (item.x + item.width / 2)});
      const double dy =
        std::max({item.y - item.depth / 2 - hole.y, 0.0, hole.y - (item.y + item.depth / 2)});
      if (dx * dx + dy * dy < post_radius * post_radius)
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
  scad += "} }\n_agent_case_tray();\n";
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
  return Json{{"valid", violations.empty()},
              {"violations", violations},
              {"conflicts", violations},
              {"scad", scad},
              {"board_offset", {{"x", offset_x}, {"y", offset_y}, {"z", offset_z}}},
              {"constraint_preview", std::move(preview)}};
}

}  // namespace scadagent::eda
