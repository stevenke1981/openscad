#include "eda/land.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include "agent.h"
#include "footprints/body.h"
#include "pads/pads.h"

namespace scadagent::eda {
namespace {

struct Box {
  double left = std::numeric_limits<double>::infinity(), bottom = left, right = -left, top = -left;
  void add(double x, double y)
  {
    left = std::min(left, x);
    right = std::max(right, x);
    bottom = std::min(bottom, y);
    top = std::max(top, y);
  }
  void add(const Box& other)
  {
    left = std::min(left, other.left);
    right = std::max(right, other.right);
    bottom = std::min(bottom, other.bottom);
    top = std::max(top, other.top);
  }
  bool solid() const { return right - left > 1e-6 && top - bottom > 1e-6; }
};

// Keep derived sizes on the nanometre grid of KiCad and Gerber.
double grid(double value)
{
  return std::round(value * 1e6) / 1e6;
}

void addArc(Box& box, const Json& arc)
{
  const auto at = [&](const char *key) { return arc.at(key).get<double>(); };
  const double x1 = at("x1"), y1 = at("y1"), x2 = at("x2"), y2 = at("y2");
  const double ax = at("xm") - x1, ay = at("ym") - y1, bx = x2 - x1, by = y2 - y1;
  box.add(x1, y1);
  box.add(at("xm"), at("ym"));
  box.add(x2, y2);
  const double d = 2 * (ax * by - ay * bx);
  if (std::abs(d) < 1e-9) return;
  const double a = ax * ax + ay * ay, b = bx * bx + by * by;
  const double ux = (by * a - ay * b) / d, uy = (ax * b - bx * a) / d;
  const double radius = std::hypot(ux, uy);
  const auto turn = [](double angle) {
    angle = std::fmod(angle, 2 * std::numbers::pi);
    return angle < 0 ? angle + 2 * std::numbers::pi : angle;
  };
  const double start = std::atan2(-uy, -ux);
  const double middle = turn(std::atan2(ay - uy, ax - ux) - start);
  const double end = turn(std::atan2(by - uy, bx - ux) - start);
  const bool forward = middle <= end;
  for (int quarter = 0; quarter < 4; ++quarter) {
    const double angle = quarter * std::numbers::pi / 2, offset = turn(angle - start);
    if (forward ? offset <= end : offset >= end)
      box.add(x1 + ux + radius * std::cos(angle), y1 + uy + radius * std::sin(angle));
  }
}

// Bounds of the drawings on one layer in footprint coordinates, Y down.
Box drawn(const Json& graphics, std::string_view layer)
{
  Box box;
  for (const auto& item : graphics) {
    if (item.at("layer") != layer) continue;
    const auto kind = item.at("kind").get<std::string>();
    const auto at = [&](const char *key) { return item.at(key).get<double>(); };
    if (kind == "line" || kind == "rect") {
      box.add(at("x1"), at("y1"));
      box.add(at("x2"), at("y2"));
    } else if (kind == "circle") {
      const double r = std::hypot(at("xe") - at("x"), at("ye") - at("y"));
      box.add(at("x") - r, at("y") - r);
      box.add(at("x") + r, at("y") + r);
    } else if (kind == "arc") {
      addArc(box, item);
    } else if (kind == "poly") {
      for (const auto& point : item.at("points"))
        box.add(point[0].get<double>(), point[1].get<double>());
    }
  }
  return box;
}
}  // namespace

Json land(const Json& entry)
{
  const auto& component = entry.at("component");
  const auto& source = component.at("land");
  const auto refuse = [&](std::size_t index, const std::string& why) {
    throw std::invalid_argument("Footprint " + source.at("name").get<std::string>() + " pad " +
                                source.at("pads").at(index).at("number").get<std::string>() + " (#" +
                                std::to_string(index + 1) + ") cannot go on the board: " + why);
  };
  if (source.at("pads").empty())
    throw std::invalid_argument("Library component '" + entry.at("id").get<std::string>() +
                                "' has no footprint pads");
  if (source.at("pads").size() > 512)
    throw std::invalid_argument("A footprint on the board has at most 512 pads");
  Json pads = Json::array(), holes = Json::array();
  Box copper;
  for (std::size_t i = 0; i < source.at("pads").size(); ++i) {
    const auto& pad = source.at("pads").at(i);
    const auto type = pad.at("type").get<std::string>(), shape = pad.at("shape").get<std::string>();
    const double x = pad.at("x"), y = pad.at("y"), width = pad.at("width"), height = pad.at("height"),
                 drill = pad.at("drill"), slot = pad.at("drillHeight");
    for (const auto& extra : pad.at("extra")) {
      const auto text = extra.get<std::string>();
      if (text.starts_with("(drill (offset")) refuse(i, "the copper is offset from the hole");
      if (text.starts_with("(chamfer")) refuse(i, "chamfered corners are not supported");
    }
    if (slot > 0 && std::abs(slot - drill) > 1e-9) refuse(i, "slots are not supported");
    if (type == "np_thru_hole") {
      if (std::min(width, height) > drill + 1e-6) refuse(i, "an unplated hole has a copper ring");
      holes.push_back({{"x", x}, {"y", -y}, {"diameter", drill}});
      Box ring;
      ring.add(x - drill / 2, -y - drill / 2);
      ring.add(x + drill / 2, -y + drill / 2);
      copper.add(ring);
      continue;
    }
    double corner = 0;
    if (shape == "circle") {
      if (std::abs(width - height) > 1e-9) refuse(i, "a circle needs equal width and height");
      corner = width / 2;
    } else if (shape == "oval") corner = std::min(width, height) / 2;
    else if (shape == "roundrect")
      corner = grid(pad.at("roundness").get<double>() * std::min(width, height));
    else if (shape != "rect") refuse(i, "the pad shape " + shape + " is not supported");
    bool top = false, bottom = false;
    for (const auto& layer : pad.at("layers")) {
      top = top || layer == "F.Cu" || layer == "*.Cu" || layer == "F&B.Cu";
      bottom = bottom || layer == "B.Cu" || layer == "*.Cu" || layer == "F&B.Cu";
    }
    if (!top && !bottom) {
      if (drill > 0) refuse(i, "a plated hole has no copper layer");
      continue;  // solder paste or mask opening without copper
    }
    if (drill == 0 && top && bottom) refuse(i, "a surface pad lies on both sides");
    // Both systems turn counterclockwise as seen from the top, so only Y changes its sign.
    auto outline = pads::normalized({.center = {x, -y},
                                     .width = width,
                                     .height = height,
                                     .corner = corner,
                                     .rotation = pad.at("rotation").get<double>()});
    Json item{{"number", pad.at("number")}, {"x", x}, {"y", -y}, {"diameter", outline.enclosing()}};
    if (!outline.round())
      item["outline"] = {{"width", outline.width},
                         {"height", outline.height},
                         {"corner", outline.corner},
                         {"rotation", outline.rotation}};
    if (drill > 0) item["drill"] = drill;
    else if (bottom) item["bottom"] = true;
    const auto reach = outline.extent();
    copper.add(x - reach[0], -y - reach[1]);
    copper.add(x + reach[0], -y + reach[1]);
    pads.push_back(std::move(item));
  }
  if (pads.empty())
    throw std::invalid_argument("Footprint " + source.at("name").get<std::string>() +
                                " has no copper pads");
  // The courtyard is the area reserved for the part. Without one use the body drawing and the pads.
  Box body;
  const auto courtyard = drawn(source.at("graphics"), "F.CrtYd");
  const auto outline = drawn(source.at("graphics"), "F.Fab");
  for (const auto& box : {courtyard, outline}) {
    if (!box.solid()) continue;
    body.add(box.left, -box.bottom);
    body.add(box.right, -box.top);
    break;
  }
  if (!courtyard.solid()) body.add(copper);
  Json result{{"name", source.at("name")},
              {"pads", std::move(pads)},
              {"holes", std::move(holes)},
              {"body",
               {{"x", (body.left + body.right) / 2},
                {"y", (body.bottom + body.top) / 2},
                {"width", body.right - body.left},
                {"height", body.top - body.bottom}}},
              {"inBom", component.at("symbol").at("inBom")}};
  if (entry.contains("height")) result["height"] = entry.at("height");
  body::describe(result, entry);
  return result;
}

}  // namespace scadagent::eda
