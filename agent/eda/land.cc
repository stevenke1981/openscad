#include "eda/land.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <iterator>
#include <limits>
#include <numbers>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include "agent.h"
#include "component/sexpr.h"
#include "eda/convex.h"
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
    if (item.at("layer").get_ref<const std::string&>() != layer) continue;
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

constexpr std::size_t padLimit = 512;  // also the limit of board pads and unplated holes

double value(const component::Node& node, std::size_t index)
{
  const double result = node.number(index);
  if (std::abs(result) > 500) throw std::invalid_argument("a pad dimension is beyond 500 mm");
  return result;
}

// Counterclockwise, on the nanometre grid.
Point turned(Point p, double degrees)
{
  const double angle = degrees * std::numbers::pi / 180, c = std::cos(angle), s = std::sin(angle);
  return {grid(p[0] * c - p[1] * s), grid(p[0] * s + p[1] * c)};
}

// KiCad pad Y points down. All pad geometry here has Y up, as the board.
Point point(const component::Node& node, std::string_view head)
{
  const auto *child = node.find(head);
  if (!child) throw std::invalid_argument(node.atom(0) + " needs (" + std::string(head) + ")");
  return {value(*child, 1), -value(*child, 2)};
}

// Pad data that the component document keeps as text.
struct Extra {
  Point offset{};                      // of the copper from the hole, KiCad axes
  Point delta{};                       // rect_delta of trapezoids
  std::optional<double> chamferRatio;  // of the shorter side
  std::optional<double> roundness;     // of rect pads, roundrect pads carry it in the document
  std::array<bool, 4> chamfer{};       // bottom left, bottom right, top right, top left
  bool rectAnchor = false;
  std::vector<component::Node> primitives;
};

Extra extraOf(const Json& pad)
{
  Extra result;
  for (const auto& text : pad.at("extra")) {
    const auto node = component::parse(text.get<std::string>());
    const auto& head = node.atom(0);
    if (head == "drill") {
      if (const auto *offset = node.find("offset"))
        result.offset = {value(*offset, 1), value(*offset, 2)};
    } else if (head == "rect_delta") result.delta = {value(node, 1), value(node, 2)};
    else if (head == "roundrect_rratio") result.roundness = value(node, 1);
    else if (head == "chamfer_ratio") result.chamferRatio = value(node, 1);
    else if (head == "chamfer") {
      constexpr std::array<std::string_view, 4> names{"bottom_left", "bottom_right", "top_right",
                                                      "top_left"};
      for (std::size_t i = 1; i < node.children.size(); ++i) {
        const auto found = std::ranges::find(names, node.atom(i));
        if (found == names.end()) throw std::invalid_argument("unknown chamfer corner " + node.atom(i));
        result.chamfer.at(static_cast<std::size_t>(found - names.begin())) = true;
      }
    } else if (head == "options") {
      if (const auto *anchor = node.find("anchor")) {
        if (anchor->atom(1) != "rect" && anchor->atom(1) != "circle")
          throw std::invalid_argument("the anchor of a custom pad must be a circle or a rect");
        result.rectAnchor = anchor->atom(1) == "rect";
      }
    } else if (head == "primitives") {
      result.primitives.insert(result.primitives.end(), node.children.begin() + 1, node.children.end());
    } else if (head == "padstack") {
      throw std::invalid_argument("different shapes per layer (padstack) are not supported");
    }
  }
  return result;
}

void add(std::vector<pads::Shape>& out, std::vector<pads::Shape> more)
{
  out.insert(out.end(), std::make_move_iterator(more.begin()), std::make_move_iterator(more.end()));
}

// Copper of a custom pad before the arcs are turned into shapes.
struct Painted {
  std::vector<pads::Shape> shapes;
  std::vector<Stroke> arcs;

  void line(Point a, Point b, double half)
  {
    if (half < 1e-6) return;
    if (a == b) shapes.push_back({.points = {a}, .radius = half});
    else shapes.push_back({.points = {a, b}, .radius = half});
  }
  void arc(Point start, Point mid, Point end, double half)
  {
    if (half < 1e-6) return;
    if (const auto found = arcThrough(start, mid, end)) arcs.push_back({.arc = *found, .half = half});
    else {
      line(start, mid, half);
      line(mid, end, half);
    }
  }
};

void paintPolygon(Painted& out, const component::Node& node, double width, bool solid, double pen)
{
  const auto *list = node.find("pts");
  if (!list) throw std::invalid_argument("gr_poly needs (pts)");
  struct Piece {
    Point start, mid, end;
    bool curved;
  };
  std::vector<Piece> pieces;
  for (std::size_t i = 1; i < list->children.size(); ++i) {
    const auto& item = list->children[i];
    if (item.isList("xy")) {
      const Point p{value(item, 1), -value(item, 2)};
      pieces.push_back({.start = p, .mid = p, .end = p, .curved = false});
    } else if (item.isList("arc")) {
      pieces.push_back({.start = point(item, "start"),
                        .mid = point(item, "mid"),
                        .end = point(item, "end"),
                        .curved = true});
    } else throw std::invalid_argument("gr_poly points must be (xy) or (arc)");
  }
  if (pieces.empty()) return;
  if (!solid) {
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      const auto &item = pieces[i], &next = pieces[(i + 1) % pieces.size()];
      if (item.curved) out.arc(item.start, item.mid, item.end, pen);
      if (item.end != next.start) out.line(item.end, next.start, pen);
    }
    return;
  }
  // The direction of the outline tells on which side of each arc the copper is.
  std::vector<Point> rough;
  for (const auto& item : pieces) {
    rough.push_back(item.start);
    if (item.curved) rough.insert(rough.end(), {item.mid, item.end});
  }
  double direction = 0;
  for (std::size_t i = 0; i < rough.size(); ++i) {
    const auto &a = rough[i], &b = rough[(i + 1) % rough.size()];
    direction += a[0] * b[1] - a[1] * b[0];
  }
  std::vector<Point> outline;
  for (const auto& item : pieces) {
    outline.push_back(item.start);
    if (!item.curved) continue;
    if (const auto arc = arcThrough(item.start, item.mid, item.end))
      appendArc(outline, *arc, (arc->sweep > 0) == (direction > 0));
    else outline.push_back(item.mid);
    outline.push_back(item.end);
  }
  add(out.shapes, filled(outline, width / 2));
}

// One primitive of a custom pad, drawn as KiCad does.
void paint(Painted& out, const component::Node& node)
{
  const auto& head = node.atom(0);
  if (head == "gr_bbox" || head == "gr_vector") return;  // marks for KiCad's editor, no copper
  constexpr std::array<std::string_view, 6> shapes{"gr_line", "gr_arc",  "gr_circle",
                                                   "gr_rect", "gr_poly", "gr_curve"};
  if (std::ranges::find(shapes, head) == shapes.end())
    throw std::invalid_argument("the primitive " + head + " is not supported");
  constexpr std::array<std::string_view, 15> fields{"start",  "mid",    "end",    "center", "pts",
                                                    "width",  "stroke", "fill",   "radius", "uuid",
                                                    "tstamp", "locked", "status", "net",    "layer"};
  for (std::size_t i = 1; i < node.children.size(); ++i) {
    const auto& child = node.children[i];
    if (child.kind != component::Node::Kind::List) continue;
    if (std::ranges::find(fields, child.atom(0)) == fields.end())
      throw std::invalid_argument(head + " has the unsupported field " + child.atom(0));
  }
  const auto *stroke = node.find("stroke");
  const auto *size = (stroke ? *stroke : node).find("width");
  const double width = size ? value(*size, 1) : 0.0;
  if (width < 0) throw std::invalid_argument(head + " has a negative width");
  std::optional<bool> fill;
  if (const auto *filling = node.find("fill")) {
    const auto& word = filling->atom(1);
    if (word == "yes" || word == "solid") fill = true;
    else if (word == "no" || word == "none") fill = false;
    else throw std::invalid_argument(head + " has the unsupported fill " + word);
  }
  // Without the fill keyword KiCad fills polygons, and circles and rects of width 0.
  const bool solid =
    fill.value_or(head == "gr_poly" || ((head == "gr_circle" || head == "gr_rect") && width == 0));
  // A drawn line of width 0 gets KiCad's default width.
  const double pen = (width > 0 ? width : 0.1) / 2;

  if (head == "gr_line") out.line(point(node, "start"), point(node, "end"), pen);
  else if (head == "gr_arc") {
    if (!node.find("mid"))
      throw std::invalid_argument("gr_arc needs (mid). Save the footprint with KiCad 6 or later");
    out.arc(point(node, "start"), point(node, "mid"), point(node, "end"), pen);
  } else if (head == "gr_circle") {
    const Point center = point(node, "center"), rim = point(node, "end");
    const double radius = std::hypot(rim[0] - center[0], rim[1] - center[1]);
    const double outer = radius + (solid ? width / 2 : pen);
    if (solid || radius <= pen) {
      if (outer >= 1e-6) out.shapes.push_back({.points = {center}, .radius = outer});
    } else {
      out.arcs.push_back(
        {.arc = {.center = center, .radius = radius, .sweep = 2 * std::numbers::pi}, .half = pen});
    }
  } else if (head == "gr_rect") {
    const Point a = point(node, "start"), b = point(node, "end");
    const double left = std::min(a[0], b[0]), right = std::max(a[0], b[0]), low = std::min(a[1], b[1]),
                 high = std::max(a[1], b[1]);
    const auto *round = node.find("radius");
    const double r =
      round ? std::clamp(value(*round, 1), 0.0, std::min(right - left, high - low) / 2) : 0.0;
    if (solid) {
      add(
        out.shapes,
        filled({{left + r, low + r}, {right - r, low + r}, {right - r, high - r}, {left + r, high - r}},
               r + width / 2));
      return;
    }
    out.line({left + r, low}, {right - r, low}, pen);
    out.line({right, low + r}, {right, high - r}, pen);
    out.line({right - r, high}, {left + r, high}, pen);
    out.line({left, high - r}, {left, low + r}, pen);
    if (r <= 0) return;
    const std::array<Point, 4> centers{
      {{left + r, low + r}, {right - r, low + r}, {right - r, high - r}, {left + r, high - r}}};
    for (std::size_t i = 0; i < 4; ++i)
      out.arcs.push_back({.arc = {.center = centers.at(i),
                                  .radius = r,
                                  .start = (static_cast<double>(i) + 2) * std::numbers::pi / 2,
                                  .sweep = std::numbers::pi / 2},
                          .half = pen});
  } else if (head == "gr_curve") {
    const auto *list = node.find("pts");
    if (!list || list->children.size() != 5) throw std::invalid_argument("gr_curve needs four points");
    std::array<Point, 4> curve{};
    for (std::size_t i = 0; i < 4; ++i)
      curve.at(i) = {value(list->children[i + 1], 1), -value(list->children[i + 1], 2)};
    std::vector<Point> line{curve[0]};
    appendCurve(line, curve, curveError / 2);
    for (std::size_t i = 1; i < line.size(); ++i) out.line(line[i - 1], line[i], pen + curveError / 2);
  } else {
    paintPolygon(out, node, width, solid, pen);
  }
}

// Anchor and primitives of a custom pad.
std::vector<pads::Shape> customCopper(double width, double height, const Extra& extra)
{
  Painted out;
  if (extra.rectAnchor) {
    const double x = width / 2, y = height / 2;
    out.shapes = filled({{-x, -y}, {x, -y}, {x, y}, {-x, y}}, 0);
  } else out.shapes = {{.points = {{0, 0}}, .radius = width / 2}};
  for (const auto& primitive : extra.primitives) {
    paint(out, primitive);
    if (out.shapes.size() + out.arcs.size() > 4096)
      throw std::invalid_argument("the custom pad has too many primitives");
  }
  add(out.shapes, strokes(out.arcs));
  return out.shapes;
}

// A rect with some corners cut and the others rounded.
std::vector<Point> chamfered(double width, double height, double corner, double cut,
                             const std::array<bool, 4>& cuts)
{
  // Counterclockwise from the bottom left, with the direction of the edge into each corner.
  constexpr std::array<Point, 4> side{{{-1, -1}, {1, -1}, {1, 1}, {-1, 1}}},
    into{{{0, -1}, {1, 0}, {0, 1}, {-1, 0}}};
  std::vector<Point> result;
  for (std::size_t i = 0; i < 4; ++i) {
    const Point at{side.at(i)[0] * width / 2, side.at(i)[1] * height / 2}, in = into.at(i),
                                                                           out = into.at((i + 1) % 4);
    const double size = cuts.at(i) ? cut : corner;
    if (size <= 0) {
      result.push_back(at);
      continue;
    }
    result.push_back({at[0] - in[0] * size, at[1] - in[1] * size});
    if (!cuts.at(i))
      appendArc(result,
                {.center = {side.at(i)[0] * (width / 2 - size), side.at(i)[1] * (height / 2 - size)},
                 .radius = size,
                 .start = (static_cast<double>(i) + 2) * std::numbers::pi / 2,
                 .sweep = std::numbers::pi / 2},
                true);
    result.push_back({at[0] + out[0] * size, at[1] + out[1] * size});
  }
  return result;
}

// The four-number outline of pads.h around the centre of the copper.
struct Form {
  double width = 0, height = 0, corner = 0, rotation = 0;
};
// Copper of one pad around the centre of its shape, before the pad rotation.
struct Copper {
  std::optional<Form> form;
  std::vector<pads::Shape> pieces;  // empty if the form says all
};

// The outline of a disc, slot shape or rectangle in the centre that holds all other pieces.
std::optional<Form> formOf(const std::vector<pads::Shape>& pieces)
{
  for (const auto& piece : pieces) {
    const auto& p = piece.points;
    const double r = piece.radius;
    const auto middle = [&](std::size_t a, std::size_t b) {
      return std::hypot(p[a][0] + p[b][0], p[a][1] + p[b][1]) < 2e-6;
    };
    const auto degrees = [](Point v) {
      return std::round(std::atan2(v[1], v[0]) * 180 / std::numbers::pi * 1e9) / 1e9;
    };
    std::optional<Form> form;
    if (p.size() == 1 && middle(0, 0)) {
      const double size = grid(2 * r);
      form = Form{.width = size, .height = size, .corner = size / 2};
    } else if (p.size() == 2 && middle(0, 1)) {
      const Point along{p[1][0] - p[0][0], p[1][1] - p[0][1]};
      const double narrow = grid(2 * r);
      form = Form{.width = grid(std::hypot(along[0], along[1]) + 2 * r),
                  .height = narrow,
                  .corner = narrow / 2,
                  .rotation = degrees(along)};
    } else if (p.size() == 4 && middle(0, 2) && middle(1, 3)) {
      const Point a{p[1][0] - p[0][0], p[1][1] - p[0][1]}, b{p[2][0] - p[1][0], p[2][1] - p[1][1]};
      const double first = std::hypot(a[0], a[1]), second = std::hypot(b[0], b[1]);
      if (std::abs(a[0] * b[0] + a[1] * b[1]) <= 1e-6 * first * second) {
        const double width = grid(first + 2 * r), height = grid(second + 2 * r);
        form = Form{.width = width,
                    .height = height,
                    .corner = std::min(grid(r), std::min(width, height) / 2),
                    .rotation = degrees(a)};
      }
    }
    if (form &&
        std::ranges::all_of(pieces, [&](const pads::Shape& other) { return covers(piece, other); }))
      return form;
  }
  return std::nullopt;
}

Copper copperOf(const Json& pad, const Extra& extra, bool unplated)
{
  const auto shape = pad.at("shape").get<std::string>();
  const double width = pad.at("width"), height = pad.at("height");
  const bool cut = (extra.chamferRatio && *extra.chamferRatio > 0) ||
                   std::ranges::any_of(extra.chamfer, [](bool corner) { return corner; });
  if (cut && shape != "rect" && shape != "roundrect")
    throw std::invalid_argument("chamfered corners need a rect or roundrect pad");
  Copper result;
  if (shape == "circle") {
    if (!unplated && std::abs(width - height) > 1e-9)
      throw std::invalid_argument("a circle needs equal width and height");
    result.form = Form{.width = width, .height = width, .corner = width / 2};
  } else if (shape == "oval") {
    result.form = Form{.width = width, .height = height, .corner = std::min(width, height) / 2};
  } else if (shape == "rect" || shape == "roundrect") {
    const double ratio = shape == "roundrect" ? pad.at("roundness").get<double>()
                         : cut                ? extra.roundness.value_or(0.25)
                                              : 0.0;
    const double corner = grid(ratio * std::min(width, height));
    result.form = Form{.width = width, .height = height, .corner = corner};
    if (!cut) return result;
    const double chamfer = extra.chamferRatio.value_or(0.2);  // KiCad's default
    if (chamfer < 0 || chamfer > 0.5 || ratio < 0 || ratio > 0.5)
      throw std::invalid_argument("chamfer and corner ratios must be between 0 and 0.5");
    if (std::ranges::none_of(extra.chamfer, [](bool c) { return c; })) return result;
    result.pieces = filled(
      chamfered(width, height, corner, grid(chamfer * std::min(width, height)), extra.chamfer), 0);
    result.form = formOf(result.pieces);
  } else if (shape == "trapezoid") {
    const double x = width / 2, y = height / 2, a = extra.delta[0] / 2, b = extra.delta[1] / 2;
    result.pieces = filled({{-x - b, -y - a}, {x + b, -y + a}, {x - b, y - a}, {-x + b, y + a}}, 0);
    result.form = formOf(result.pieces);
  } else if (shape == "custom") {
    result.pieces = customCopper(width, height, extra);
    result.form = formOf(result.pieces);
  } else {
    throw std::invalid_argument("the pad shape " + shape + " is not supported");
  }
  return result;
}

// Convex shapes around the pad position: turned by the pad rotation and moved by `shift`.
std::vector<pads::Shape> shapesOf(const Copper& copper, double rotation, Point shift)
{
  std::vector<pads::Shape> local = copper.pieces;
  if (local.empty() && copper.form)
    local = pads::shapes({.width = copper.form->width,
                          .height = copper.form->height,
                          .corner = copper.form->corner,
                          .rotation = copper.form->rotation});
  std::vector<pads::Shape> all;
  for (const auto& piece : local) {
    auto shape = placed(piece, rotation, shift);
    if (!shape.points.empty() && (shape.points.size() > 2 || shape.radius >= 1e-6))
      all.push_back(std::move(shape));
  }
  // Drop what another shape holds already. Of two equal shapes the first stays.
  std::vector<pads::Shape> result;
  for (std::size_t i = 0; i < all.size(); ++i) {
    bool hidden = false;
    for (std::size_t j = 0; j < all.size() && !hidden; ++j)
      hidden = i != j && covers(all[j], all[i]) && (j < i || !covers(all[i], all[j]));
    if (!hidden) result.push_back(all[i]);
  }
  return result;
}

// One land pad at x,y. `shift` is the centre of the copper shape relative to that position.
Json landPad(const Json& number, double x, double y, const Copper& copper, double rotation, Point shift)
{
  Json item{{"number", number}, {"x", x}, {"y", y}};
  if (copper.form && shift == Point{}) {
    const auto outline = pads::normalized({.center = {x, y},
                                           .width = copper.form->width,
                                           .height = copper.form->height,
                                           .corner = copper.form->corner,
                                           .rotation = copper.form->rotation + rotation});
    item["diameter"] = outline.enclosing();
    if (!outline.round())
      item["outline"] = {{"width", outline.width},
                         {"height", outline.height},
                         {"corner", outline.corner},
                         {"rotation", outline.rotation}};
  } else {
    const auto shapes = shapesOf(copper, rotation, shift);
    if (shapes.empty()) throw std::invalid_argument("the pad has no copper area");
    if (shapes.size() > 256)
      throw std::invalid_argument("its copper needs " + std::to_string(shapes.size()) +
                                  " convex shapes, at most 256. Simplify the pad");
    Json list = Json::array();
    double reach = 0;
    for (const auto& shape : shapes) {
      for (const auto& p : shape.points) reach = std::max(reach, std::hypot(p[0], p[1]) + shape.radius);
      list.push_back({{"points", shape.points}, {"radius", shape.radius}});
    }
    item["diameter"] = 2 * reach;
    item["outline"] = {{"shapes", std::move(list)}};
  }
  return item;
}

// Checks the pad as every consumer reads it and grows the copper bounds.
void addBounds(Box& box, const Json& item)
{
  const auto outline = pads::outline(item);
  const auto [x, y] = outline.center;
  if (outline.shapes.empty()) {
    const auto reach = outline.extent();
    box.add(x - reach[0], y - reach[1]);
    box.add(x + reach[0], y + reach[1]);
  }
  for (const auto& shape : outline.shapes)
    for (const auto& p : shape.points) {
      box.add(x + p[0] - shape.radius, y + p[1] - shape.radius);
      box.add(x + p[0] + shape.radius, y + p[1] + shape.radius);
    }
}

// Mounting footprints draw the land around an unplated hole with separate pads up to the hole edge. If
// all copper at a hole has one number, the hole takes that number like the hole of a ring.
void nameHoles(Json& holes, const Json& list)
{
  for (auto& item : holes) {
    if (item.contains("number")) continue;
    auto drilled = item;
    drilled["drill"] = item.at("diameter");
    const auto hole = pads::hole(drilled);
    std::set<std::string> numbers;
    for (const auto& pad : list)
      if (pads::abuts(pads::shapes(pads::outline(pad)), *hole))
        numbers.insert(pad.at("number").get<std::string>());
    if (numbers.size() == 1 && !numbers.begin()->empty()) item["number"] = *numbers.begin();
  }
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
  Json pads = Json::array(), holes = Json::array();
  Box copper;
  for (std::size_t i = 0; i < source.at("pads").size(); ++i) {
    const auto& pad = source.at("pads").at(i);
    try {
      const auto type = pad.at("type").get<std::string>();
      const double x = pad.at("x"), y = pad.at("y"), drill = pad.at("drill"),
                   slot = pad.at("drillHeight"), rotation = pad.at("rotation");
      const bool unplated = type == "np_thru_hole";
      bool top = false, bottom = false;
      for (const auto& layer : pad.at("layers")) {
        top = top || layer == "F.Cu" || layer == "*.Cu" || layer == "F&B.Cu";
        bottom = bottom || layer == "B.Cu" || layer == "*.Cu" || layer == "F&B.Cu";
      }
      if (!unplated && !top && !bottom) {
        if (drill > 0) throw std::invalid_argument("a plated hole has no copper layer");
        continue;  // solder paste or mask opening without copper
      }
      const auto extra = extraOf(pad);
      // A slot has the width of the shorter side and turns with the pad.
      pads::Hole hole{.name = {}, .diameter = drill, .length = drill};
      if (slot > 0 && std::abs(slot - drill) > 1e-9) {
        const double turned = std::fmod(rotation + (slot > drill ? 90 : 0), 180.0);
        hole = {.name = {},
                .diameter = std::min(drill, slot),
                .length = std::max(drill, slot),
                .rotation = turned < 0 ? turned + 180 : turned};
      }
      const auto addHole = [&](Json& item, const char *diameter) {
        // Drill files hold 0.0001 mm. Inch sizes such as 2.49936 mm have more digits.
        item[diameter] = std::round(hole.diameter * 1e4) / 1e4;
        if (hole.slot()) item["oblong"] = {{"length", hole.length}, {"rotation", hole.rotation}};
      };
      // KiCad centres the copper at the position plus the turned offset.
      const Point offset = turned({extra.offset[0], -extra.offset[1]}, rotation);

      if (unplated) {
        Json item{{"x", x}, {"y", -y}};
        addHole(item, "diameter");
        const auto axis = hole.axis();  // around the pad position
        const pads::Shape open{.points = {axis.first, axis.second}, .radius = hole.diameter / 2 + 2e-6};
        std::vector<pads::Shape> ring;
        Copper shape;
        if (top || bottom) {
          shape = copperOf(pad, extra, true);
          ring = shapesOf(shape, rotation, offset);
        }
        if (!std::ranges::all_of(ring, [&](const pads::Shape& part) { return covers(open, part); })) {
          if (pads::depth(ring, axis) < hole.diameter / 2 - 1e-6)
            throw std::invalid_argument("the copper of an unplated hole must surround the hole");
          item["number"] = pad.at("number");
          for (const bool below : {false, true}) {
            if (!(below ? bottom : top)) continue;
            auto side = landPad(pad.at("number"), x, -y, shape, rotation, offset);
            side["ring"] = true;
            if (below) side["bottom"] = true;
            addBounds(copper, side);
            pads.push_back(std::move(side));
          }
        }
        holes.push_back(std::move(item));
        const double r = hole.diameter / 2;
        for (const auto& end : {axis.first, axis.second}) {
          copper.add(x + end[0] - r, -y + end[1] - r);
          copper.add(x + end[0] + r, -y + end[1] + r);
        }
      } else {
        if (drill == 0 && top && bottom) throw std::invalid_argument("a surface pad lies on both sides");
        const auto shape = copperOf(pad, extra, false);
        // Both systems turn counterclockwise as seen from the top, so only Y changes its sign.
        double px = x, py = -y;
        Point shift = offset;
        // Without a hole the pad moves to its copper. With one it stays at the hole.
        if (drill == 0 && offset != Point{}) {
          px = grid(px + offset[0]);
          py = grid(py + offset[1]);
          shift = {};
        }
        auto item = landPad(pad.at("number"), px, py, shape, rotation, shift);
        if (drill > 0) addHole(item, "drill");
        else if (bottom) item["bottom"] = true;
        addBounds(copper, item);
        pads.push_back(std::move(item));
      }
    } catch (const std::invalid_argument& error) {
      refuse(i, error.what());
    }
    if (pads.size() > padLimit || holes.size() > padLimit)
      throw std::invalid_argument(
        "A footprint on the board has at most 512 pads and 512 unplated holes");
  }
  nameHoles(holes, pads);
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
