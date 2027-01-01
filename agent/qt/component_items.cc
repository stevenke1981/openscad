// Geometry of the drawn items, picking, and the operations on a selection.
#include "agent.h"
#include <qhashfunctions.h>
#include <qpoint.h>
#include <qtypes.h>
#include "component_model.h"

#include <QLineF>
#include <QPolygonF>
#include <QRegularExpression>
#include <QTransform>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numbers>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::qt {
namespace {

double radians(double degrees)
{
  return degrees * std::numbers::pi / 180;
}

// "(justify left bottom)" of a text is one of the children the document keeps verbatim.
bool justified(const Json& item, const QString& word)
{
  if (!item.contains("extra") || !item.at("extra").is_array()) return false;
  const QRegularExpression expression(R"(\(justify\b[^)]*\b)" + word + "\\b");
  return std::ranges::any_of(item.at("extra"), [&](const Json& extra) {
    return extra.is_string() && QString::fromStdString(extra.get<std::string>()).contains(expression);
  });
}

// Calls `visit(x, y)` for every coordinate pair of an item.
template <typename Visit>
void eachPoint(Json& item, Visit visit)
{
  const auto apply = [&](Json& x, Json& y) {
    const QPointF moved = visit(QPointF(x.get<double>(), y.get<double>()));
    x = tidy(moved.x());
    y = tidy(moved.y());
  };
  for (const auto& [x, y] :
       {std::pair{"x", "y"}, {"x1", "y1"}, {"xm", "ym"}, {"x2", "y2"}, {"xe", "ye"}})
    if (item.contains(x) && item.contains(y)) apply(item.at(x), item.at(y));
  if (item.contains("points"))
    for (auto& point : item.at("points")) apply(point.at(0), point.at(1));
}

QPointF turned(QPointF point, Side side, QPointF pivot)
{
  const QPointF d = point - pivot;
  // The screen turns the same way on both sides. Only the sign of document Y differs.
  return pivot + (side == Side::Symbol ? QPointF(-d.y(), d.x()) : QPointF(d.y(), -d.x()));
}

QPainterPath arcPath(QPointF a, QPointF m, QPointF b)
{
  QPainterPath path(a);
  const double d = 2 * (a.x() * (m.y() - b.y()) + m.x() * (b.y() - a.y()) + b.x() * (a.y() - m.y()));
  if (std::abs(d) < 1e-9) {
    path.lineTo(m);
    path.lineTo(b);
    return path;
  }
  const auto square = [](QPointF p) { return QPointF::dotProduct(p, p); };
  const QPointF centre(
    (square(a) * (m.y() - b.y()) + square(m) * (b.y() - a.y()) + square(b) * (a.y() - m.y())) / d,
    (square(a) * (b.x() - m.x()) + square(m) * (a.x() - b.x()) + square(b) * (m.x() - a.x())) / d);
  const auto angle = [&](QPointF p) { return std::atan2(p.y() - centre.y(), p.x() - centre.x()); };
  const auto positive = [](double value) {
    constexpr double turn = 2 * std::numbers::pi;
    return value < 0 ? value + turn : value;
  };
  const double start = angle(a);
  double sweep = positive(angle(b) - start);
  if (positive(angle(m) - start) > sweep) sweep -= 2 * std::numbers::pi;
  const double radius = QLineF(centre, a).length();
  constexpr int steps = 48;
  for (int step = 1; step < steps; ++step) {
    const double at = start + sweep * step / steps;
    path.lineTo(centre + radius * QPointF(std::cos(at), std::sin(at)));
  }
  path.lineTo(b);
  return path;
}

QPainterPath padPath(const Json& pad)
{
  const double w = numberAt(pad, "width"), h = numberAt(pad, "height");
  const QRectF box(-w / 2, -h / 2, w, h);
  const auto shape = textAt(pad, "shape");
  QPainterPath path;
  if (shape == "circle") {
    path.addEllipse(QPointF(), w / 2, w / 2);
  } else if (shape == "oval") {
    path.addRoundedRect(box, std::min(w, h) / 2, std::min(w, h) / 2);
  } else if (shape == "roundrect") {
    const double r = std::min(w, h) * std::clamp(numberAt(pad, "roundness", 0.25), 0.0, 0.5);
    path.addRoundedRect(box, r, r);
  } else {
    path.addRect(box);
  }
  QTransform place;
  place.translate(numberAt(pad, "x"), numberAt(pad, "y"));
  place.rotate(-numberAt(pad, "rotation"));
  return place.map(path);
}

QPainterPath textPath(const QString& text, const Json& item, Side side)
{
  const double size = numberAt(item, "size", 1.27);
  const double w = std::max<double>(1, static_cast<double>(text.size())) * size * 0.9, h = size * 1.5;
  const double left = horizontalJustify(item) < 0 ? 0 : horizontalJustify(item) > 0 ? -w : -w / 2;
  const double up = side == Side::Symbol ? 1 : -1;
  const double middle = up * verticalJustify(item) * h / 2;
  QPainterPath path;
  path.addRect(QRectF(left, middle - h / 2, w, h));
  QTransform place;
  place.translate(numberAt(item, "x"), numberAt(item, "y"));
  place.rotate(up * numberAt(item, "rotation"));
  return place.map(path);
}

double distanceTo(QPointF a, QPointF b, QPointF at)
{
  const QPointF along = b - a;
  const double square = QPointF::dotProduct(along, along);
  const double part = square > 0 ? std::clamp(QPointF::dotProduct(at - a, along) / square, 0.0, 1.0) : 0;
  return QLineF(at, a + part * along).length();
}

double distanceTo(const QPainterPath& path, QPointF at)
{
  double best = std::numeric_limits<double>::infinity();
  for (const auto& polygon : path.toSubpathPolygons()) {
    for (qsizetype i = 0; i + 1 < polygon.size(); ++i)
      best = std::min(best, distanceTo(polygon[i], polygon[i + 1], at));
    if (polygon.size() == 1) best = std::min(best, QLineF(at, polygon[0]).length());
  }
  return best;
}

bool isRequiredProperty(Side side, const Json& property)
{
  const auto key = textAt(property, "key");
  return key == "Reference" || key == "Value" ||
         (side == Side::Symbol && (key == "Footprint" || key == "Datasheet" || key == "Description"));
}

double snapTo(double value, double grid)
{
  return grid > 0 ? std::round(value / grid) * grid : value;
}

}  // namespace

double numberAt(const Json& item, const char *key, double fallback)
{
  return item.is_object() && item.contains(key) && item.at(key).is_number() ? item.at(key).get<double>()
                                                                            : fallback;
}

QString textAt(const Json& item, const char *key)
{
  return item.is_object() && item.contains(key) && item.at(key).is_string()
           ? QString::fromStdString(item.at(key).get<std::string>())
           : QString();
}

QPointF pointAt(const Json& item, const char *x, const char *y)
{
  return {numberAt(item, x), numberAt(item, y)};
}

QPointF pinEnd(const Json& pin)
{
  const double angle = radians(numberAt(pin, "rotation"));
  return pointAt(pin, "x", "y") + numberAt(pin, "length") * QPointF(std::cos(angle), std::sin(angle));
}

QString propertyText(const Json& doc, Side side, const Json& property)
{
  if (side == Side::Footprint || property.contains("value")) return textAt(property, "value");
  // The main symbol fields keep their text at the top of the document.
  const auto key = textAt(property, "key");
  if (key == "Reference") return textAt(doc, "reference") + "?";
  for (const auto& [name, field] : {std::pair{"Value", "value"},
                                    {"Footprint", "footprint"},
                                    {"Datasheet", "datasheet"},
                                    {"Description", "description"},
                                    {"ki_keywords", "keywords"}})
    if (key == name) return textAt(doc, field);
  return {};
}

int horizontalJustify(const Json& item)
{
  return justified(item, "left") ? -1 : justified(item, "right") ? 1 : 0;
}

int verticalJustify(const Json& item)
{
  return justified(item, "top") ? -1 : justified(item, "bottom") ? 1 : 0;
}

bool isFilled(const Json& item)
{
  if (!item.contains("fill")) return false;
  const auto& fill = item.at("fill");
  return fill.is_boolean() ? fill.get<bool>() : fill.is_string() && fill != "none";
}

QPainterPath outline(const Json& doc, Side side, Ref ref, const Json& item)
{
  QPainterPath path;
  if (ref.list == List::Pins) {
    path.moveTo(pointAt(item, "x", "y"));
    path.lineTo(pinEnd(item));
    return path;
  }
  if (ref.list == List::Pads) return padPath(item);
  if (ref.list == List::Properties) return textPath(propertyText(doc, side, item), item, side);
  const auto kind = textAt(item, "kind");
  if (kind == "rectangle" || kind == "rect") {
    path.addRect(QRectF(pointAt(item, "x1", "y1"), pointAt(item, "x2", "y2")).normalized());
  } else if (kind == "line") {
    path.moveTo(pointAt(item, "x1", "y1"));
    path.lineTo(pointAt(item, "x2", "y2"));
  } else if (kind == "circle") {
    const auto centre = pointAt(item, "x", "y");
    const double r = item.contains("radius") ? numberAt(item, "radius")
                                             : QLineF(centre, pointAt(item, "xe", "ye")).length();
    path.addEllipse(centre, r, r);
  } else if (kind == "arc") {
    path = arcPath(pointAt(item, "x1", "y1"), pointAt(item, "xm", "ym"), pointAt(item, "x2", "y2"));
  } else if (kind == "polyline" || kind == "poly") {
    if (item.contains("points"))
      for (const auto& point : item.at("points")) {
        const QPointF at(point.at(0).get<double>(), point.at(1).get<double>());
        path.elementCount() ? path.lineTo(at) : path.moveTo(at);
      }
    if (kind == "poly") path.closeSubpath();
  } else if (kind == "text") {
    path = textPath(textAt(item, "text"), item, side);
  }
  return path;
}

QPointF anchorOf(const Json& doc, Side side, Ref ref, const Json& item)
{
  if (item.contains("x") && item.contains("y")) return pointAt(item, "x", "y");
  if (item.contains("x1") && item.contains("y1")) return pointAt(item, "x1", "y1");
  const auto path = outline(doc, side, ref, item);
  return path.elementCount() ? QPointF(path.elementAt(0)) : QPointF();
}

void translate(Json& item, QPointF by)
{
  eachPoint(item, [by](QPointF point) { return point + by; });
}

void rotateQuarter(Json& item, Side side, QPointF pivot)
{
  eachPoint(item, [&](QPointF point) { return turned(point, side, pivot); });
  if (item.contains("rotation"))
    item["rotation"] = tidy(std::fmod(numberAt(item, "rotation") + 90, 360));
}

std::optional<Ref> pick(const ComponentModel& model, Side side, QPointF at, double tolerance)
{
  std::optional<Ref> best;
  double bestScore = std::numeric_limits<double>::infinity();
  for (const auto ref : model.visible(side)) {
    const auto& item = *model.find(side, ref);
    const auto path = outline(model.doc(), side, ref, item);
    const bool text = ref.list == List::Properties || textAt(item, "kind") == "text";
    const double edge =
      std::max(0.0, distanceTo(path, at) - std::max(0.0, numberAt(item, "strokeWidth")) / 2);
    const bool inside = (text || ref.list == List::Pads || isFilled(item)) && path.contains(at);
    if (!inside && edge > tolerance) continue;
    // Pins, pads and texts lie on top of bodies. An outline under the cursor beats a filled area.
    // A text box is mostly empty, so a line right under the cursor wins over it.
    double score = inside ? (text ? tolerance / 2 : 0) : edge;
    if (ref.list == List::Graphics && !text)
      score += edge <= tolerance ? 10 * tolerance : 1000 * tolerance;
    if (score <= bestScore) {
      best = ref;
      bestScore = score;
    }
  }
  return best;
}

List listFor(Tool tool)
{
  return tool == Tool::Pin ? List::Pins : tool == Tool::Pad ? List::Pads : List::Graphics;
}

std::string nextNumber(const Json& items)
{
  int highest = 0;
  for (const auto& item : items) {
    bool ok = false;
    const int value = textAt(item, "number").toInt(&ok);
    if (ok && value < std::numeric_limits<int>::max()) highest = std::max(highest, value);
  }
  return std::to_string(highest + 1);
}

Json makeItem(const ComponentModel& model, Side side, Tool tool, const std::vector<QPointF>& points,
              double rotation, const std::string& layer)
{
  if (points.empty()) return nullptr;
  const QPointF a = points.front(), b = points.back();
  const bool symbol = side == Side::Symbol;
  const auto x = [](QPointF p) { return tidy(p.x()); };
  const auto y = [](QPointF p) { return tidy(p.y()); };
  if (tool == Tool::Pin)
    return {{"number", nextNumber(model.items(side, List::Pins))},
            {"name", ""},
            {"type", "passive"},
            {"shape", "line"},
            {"x", x(a)},
            {"y", y(a)},
            {"rotation", rotation},
            {"length", 2.54},
            {"hidden", false},
            {"unit", model.unit()},
            {"style", model.style()},
            {"nameSize", 1.27},
            {"numberSize", 1.27},
            {"extra", Json::array()}};
  if (tool == Tool::Pad)
    return {{"number", nextNumber(model.items(side, List::Pads))},
            {"type", "smd"},
            {"shape", "roundrect"},
            {"x", x(a)},
            {"y", y(a)},
            {"rotation", rotation},
            {"width", 1.0},
            {"height", 1.4},
            {"drill", 0.0},
            {"drillHeight", 0.0},
            {"roundness", 0.25},
            {"layers", {"F.Cu", "F.Paste", "F.Mask"}},
            {"extra", Json::array()}};

  Json item = {
    {"extra", Json::array()}, {"strokeWidth", 0.254}, {"strokeType", "default"}, {"fill", "none"}};
  if (symbol) {
    item["unit"] = model.unit();
    item["style"] = model.style();
  } else {
    item["layer"] = layer;
    item["strokeWidth"] = layer.ends_with(".CrtYd") ? 0.05
                          : layer.ends_with(".Fab") ? 0.1
                          : layer.ends_with(".Cu")  ? 0.2
                                                    : 0.12;
    item["strokeType"] = "solid";
    item["fill"] = false;
  }
  const auto line = [&] { item.update({{"x1", x(a)}, {"y1", y(a)}, {"x2", x(b)}, {"y2", y(b)}}); };
  switch (tool) {
  case Tool::Line:
    if (a == b) return nullptr;
    item["kind"] = "line";
    line();
    break;
  case Tool::Rectangle:
    if (a.x() == b.x() || a.y() == b.y()) return nullptr;
    item["kind"] = symbol ? "rectangle" : "rect";
    if (symbol) item["fill"] = "background";
    line();
    break;
  case Tool::Circle:
    if (a == b) return nullptr;
    item.update({{"kind", "circle"}, {"x", x(a)}, {"y", y(a)}});
    if (symbol) item["radius"] = tidy(QLineF(a, b).length());
    else item.update({{"xe", x(b)}, {"ye", y(b)}});
    break;
  case Tool::Arc: {  // start, end, then a point on the arc
    if (points.size() < 3 || a == points[1]) return nullptr;
    const QPointF end = points[1], side1 = end - a, side2 = b - a;
    if (std::abs(side1.x() * side2.y() - side1.y() * side2.x()) < 1e-6) return nullptr;
    item.update({{"kind", "arc"},
                 {"x1", x(a)},
                 {"y1", y(a)},
                 {"xm", x(b)},
                 {"ym", y(b)},
                 {"x2", x(end)},
                 {"y2", y(end)}});
    break;
  }
  case Tool::Poly: {
    auto list = Json::array();
    for (std::size_t i = 0; i < points.size(); ++i)
      if (i == 0 || points[i] != points[i - 1])
        list.push_back(Json::array({x(points[i]), y(points[i])}));
    if (!symbol && list.size() > 1 && list.front() == list.back()) list.erase(list.size() - 1);
    if (list.size() < (symbol ? 2u : 3u)) return nullptr;
    item["kind"] = symbol ? "polyline" : "poly";
    item["points"] = std::move(list);
    break;
  }
  case Tool::Text:
    item.update({{"kind", "text"},
                 {"text", "Text"},
                 {"x", x(a)},
                 {"y", y(a)},
                 {"rotation", rotation},
                 {"size", symbol ? 1.27 : 1.0}});
    item["strokeWidth"] = 0.0;
    if (!symbol) item["thickness"] = 0.15;
    break;
  default: return nullptr;
  }
  return item;
}

bool removeSelection(ComponentModel& model, Side side)
{
  Selection gone;
  for (const auto ref : model.selection(side))
    if (ref.list != List::Properties || !isRequiredProperty(side, *model.find(side, ref)))
      gone.push_back(ref);
  if (gone.empty()) return false;
  return model.editAndSelect(
    [&](Json& doc) {
      for (const auto ref : gone | std::views::reverse)
        doc.at(sideKey(side)).at(listKey(ref.list)).erase(ref.index);
    },
    side, {});
}

void rotateSelection(ComponentModel& model, Side side, double grid)
{
  const auto selected = model.selection(side);
  if (selected.empty()) return;
  QPointF pivot;
  if (const auto& item = *model.find(side, selected.front());
      selected.size() == 1 && item.contains("rotation")) {
    pivot = pointAt(item, "x", "y");
  } else {
    QRectF box;
    for (const auto ref : selected) {
      // Line paths have an empty bounding box, which united() would ignore.
      const auto path = outline(model.doc(), side, ref, *model.find(side, ref));
      for (int i = 0; i < path.elementCount(); ++i) {
        const QPointF at(path.elementAt(i));
        if (i == 0 && ref == selected.front()) box = QRectF(at, at);
        box.setCoords(std::min(box.left(), at.x()), std::min(box.top(), at.y()),
                      std::max(box.right(), at.x()), std::max(box.bottom(), at.y()));
      }
    }
    pivot = box.center();
    // A group must keep its pins on the grid. One shape turns in place so four turns restore it.
    if (selected.size() > 1) pivot = {snapTo(pivot.x(), grid), snapTo(pivot.y(), grid)};
  }
  model.edit([&](Json& doc) {
    for (const auto ref : selected)
      rotateQuarter(doc.at(Json::json_pointer(pointer(side, ref))), side, pivot);
  });
}

void duplicateSelection(ComponentModel& model, Side side, double grid)
{
  Selection source, copies;
  for (const auto ref : model.selection(side))
    if (ref.list != List::Properties) source.push_back(ref);
  if (source.empty()) return;
  std::array<std::size_t, 4> added{};
  for (const auto ref : source)
    copies.push_back(
      {.list = ref.list,
       .index = model.items(side, ref.list).size() + added[static_cast<std::size_t>(ref.list)]++});
  model.editAndSelect(
    [&](Json& doc) {
      for (const auto ref : source) {
        auto& list = doc.at(sideKey(side)).at(listKey(ref.list));
        Json copy = list.at(ref.index);
        if (copy.contains("number") && copy.at("number") != "") copy["number"] = nextNumber(list);
        // KiCad needs one identity per item, so a copy must not inherit it.
        auto& extra = copy["extra"];
        for (std::size_t i = extra.size(); i-- > 0;) {
          const auto text = extra[i].get<std::string>();
          if (text.starts_with("(uuid") || text.starts_with("(tstamp")) extra.erase(i);
        }
        translate(copy, {grid, side == Side::Symbol ? -grid : grid});
        list.push_back(std::move(copy));
      }
    },
    side, copies);
}

void moveSelection(ComponentModel& model, Side side, QPointF by)
{
  const auto selected = model.selection(side);
  if (selected.empty() || by.isNull()) return;
  model.edit([&](Json& doc) {
    for (const auto ref : selected) translate(doc.at(Json::json_pointer(pointer(side, ref))), by);
  });
}

}  // namespace scadagent::qt
