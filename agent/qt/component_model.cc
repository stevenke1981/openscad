#include "component_model.h"

#include "component/sexpr.h"

#include <QLineF>
#include <QLocale>
#include <QPolygonF>
#include <QRegularExpression>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <ranges>
#include <stdexcept>

namespace scadagent::qt {
namespace {

constexpr std::size_t undoLimit = 200;
constexpr std::array allLists = {List::Graphics, List::Pads, List::Pins, List::Properties};

std::size_t index(Side side)
{
  return side == Side::Symbol ? 0 : 1;
}

double radians(double degrees)
{
  return degrees * std::numbers::pi / 180;
}

int integerAt(const Json& item, const char *key)
{
  return static_cast<int>(std::lround(numberAt(item, key)));
}

// "(justify left bottom)" of a text is one of the children the document keeps verbatim.
bool justified(const Json& item, const QString& word)
{
  if (!item.contains("extra") || !item.at("extra").is_array()) return false;
  const QRegularExpression expression("\\(justify\\b[^)]*\\b" + word + "\\b");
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

std::vector<std::pair<QString, Json>> words(std::initializer_list<const char *> values)
{
  std::vector<std::pair<QString, Json>> result;
  for (const auto *value : values) result.emplace_back(QString::fromLatin1(value), value);
  return result;
}

std::vector<std::pair<QString, Json>> layerChoices()
{
  std::vector<std::pair<QString, Json>> result;
  for (const auto& layer : footprintLayers()) result.emplace_back(layer, layer.toStdString());
  return result;
}

using Type = Field::Type;

Field typeOfPin()
{
  return {"/type", "Type", Type::Choice,
          words({"input", "output", "bidirectional", "tri_state", "passive", "free", "unspecified",
                 "power_in", "power_out", "open_collector", "open_emitter", "no_connect"})};
}
Field shapeOfPin()
{
  return {"/shape", "Shape", Type::Choice,
          words({"line", "inverted", "clock", "inverted_clock", "input_low", "clock_low", "output_low",
                 "edge_clock_high", "non_logic"})};
}
Field typeOfPad()
{
  return {"/type", "Type", Type::Choice, words({"smd", "thru_hole", "connect", "np_thru_hole"})};
}
Field shapeOfPad()
{
  return {"/shape", "Shape", Type::Choice, words({"circle", "rect", "oval", "roundrect", "trapezoid"})};
}

}  // namespace

const char *sideKey(Side side)
{
  return side == Side::Symbol ? "symbol" : "land";
}

const char *listKey(List list)
{
  switch (list) {
  case List::Graphics:   return "graphics";
  case List::Pads:       return "pads";
  case List::Pins:       return "pins";
  case List::Properties: return "properties";
  }
  return "";
}

std::string pointer(Side side, Ref ref)
{
  return std::string("/") + sideKey(side) + "/" + listKey(ref.list) + "/" + std::to_string(ref.index);
}

double tidy(double value)
{
  const double rounded = std::round(value * 1e6) / 1e6;
  return rounded == 0 ? 0 : rounded;  // no negative zero
}

const Json& ComponentModel::items(Side side, List list) const
{
  static const Json none = Json::array();
  const auto& doc = now_.doc;
  if (!doc.is_object() || !doc.contains(sideKey(side))) return none;
  const auto& part = doc.at(sideKey(side));
  return part.contains(listKey(list)) && part.at(listKey(list)).is_array() ? part.at(listKey(list))
                                                                           : none;
}

const Json *ComponentModel::find(Side side, Ref ref) const
{
  const auto& list = items(side, ref.list);
  return ref.index < list.size() ? &list[ref.index] : nullptr;
}

bool ComponentModel::isVisible(Side side, Ref ref) const
{
  const auto *item = find(side, ref);
  if (!item) return false;
  if (ref.list == List::Properties) return showHidden_ || !item->value("hidden", false);
  if (side == Side::Footprint) return true;
  const int unit = integerAt(*item, "unit"), style = integerAt(*item, "style");
  return (unit == 0 || unit == unit_) && (style == 0 || style == style_);
}

std::vector<Ref> ComponentModel::visible(Side side) const
{
  std::vector<Ref> result;
  for (const auto list : allLists)
    for (std::size_t i = 0; i < items(side, list).size(); ++i)
      if (isVisible(side, {list, i})) result.push_back({list, i});
  return result;
}

bool ComponentModel::edit(const Change& change)
{
  return commit(change, nullptr);
}

bool ComponentModel::editAndSelect(const Change& change, Side side, Selection selection)
{
  return commit(change, [&] { now_.selection[index(side)] = std::move(selection); });
}

bool ComponentModel::commit(const Change& change, const std::function<void()>& select)
{
  Json next = now_.doc;
  change(next);
  if (next == now_.doc) return false;
  undo_.push_back(now_);
  if (undo_.size() > undoLimit) undo_.erase(undo_.begin());
  redo_.clear();
  now_.doc = std::move(next);
  if (select) select();
  clampSelection();
  notify();
  return true;
}

void ComponentModel::undo()
{
  if (undo_.empty()) return;
  redo_.push_back(std::move(now_));
  now_ = std::move(undo_.back());
  undo_.pop_back();
  clampSelection();
  notify();
}

void ComponentModel::redo()
{
  if (redo_.empty()) return;
  undo_.push_back(std::move(now_));
  now_ = std::move(redo_.back());
  redo_.pop_back();
  clampSelection();
  notify();
}

const Selection& ComponentModel::selection(Side side) const
{
  return now_.selection[index(side)];
}

void ComponentModel::select(Side side, Selection selection)
{
  std::ranges::sort(selection);
  const auto repeated = std::ranges::unique(selection);
  selection.erase(repeated.begin(), repeated.end());
  if (selection == now_.selection[index(side)]) return;
  now_.selection[index(side)] = std::move(selection);
  clampSelection();
  notify();
}

void ComponentModel::load(Json doc, bool symbol, bool footprint)
{
  undo_.clear();
  redo_.clear();
  now_ = {std::move(doc), {}};
  if (symbol) saved_[index(Side::Symbol)] = now_.doc;
  if (footprint) saved_[index(Side::Footprint)] = now_.doc;
  unit_ = style_ = 1;
  notify();
}

void ComponentModel::markSaved(Side side)
{
  saved_[index(side)] = now_.doc;
  notify();
}

bool ComponentModel::dirty(Side side) const
{
  const auto& saved = saved_[index(side)];
  if (!saved.is_object() || !now_.doc.is_object()) return false;
  if (side == Side::Footprint) return saved.at("land") != now_.doc.at("land");
  for (const auto& [key, value] : now_.doc.items())
    if (key != "land" && (!saved.contains(key) || saved.at(key) != value)) return true;
  return false;
}

int ComponentModel::unitCount() const
{
  int count = 1;
  for (const auto list : {List::Pins, List::Graphics})
    for (const auto& item : items(Side::Symbol, list)) count = std::max(count, integerAt(item, "unit"));
  // Drawings the canvas cannot show are kept as "(symbol UNIT STYLE ...)" and may have a unit alone.
  static const QRegularExpression kept("^\\(symbol (\\d+) ");
  if (now_.doc.contains("symbol"))
    for (const auto& entry : now_.doc.at("symbol").value("extra", Json::array()))
      if (const auto match = kept.match(QString::fromStdString(entry.get<std::string>()));
          match.hasMatch())
        count = std::max(count, match.captured(1).toInt());
  return count;
}

int ComponentModel::styleCount() const
{
  int count = 1;
  for (const auto list : {List::Pins, List::Graphics})
    for (const auto& item : items(Side::Symbol, list)) count = std::max(count, integerAt(item, "style"));
  return count;
}

void ComponentModel::setView(int unit, int style)
{
  if (unit == unit_ && style == style_) return;
  unit_ = unit;
  style_ = style;
  clampSelection();
  notify();
}

void ComponentModel::setShowHidden(bool on)
{
  if (on == showHidden_) return;
  showHidden_ = on;
  clampSelection();
  notify();
}

void ComponentModel::clampSelection()
{
  unit_ = std::clamp(unit_, 1, unitCount() + 1);
  style_ = std::clamp(style_, 1, styleCount() + 1);
  for (const auto side : {Side::Symbol, Side::Footprint})
    std::erase_if(now_.selection[index(side)], [&](Ref ref) { return !isVisible(side, ref); });
}

void ComponentModel::notify()
{
  for (const auto& listener : listeners) listener();
}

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
    const double edge = std::max(0.0, distanceTo(path, at) - numberAt(item, "strokeWidth") / 2);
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
      {ref.list, model.items(side, ref.list).size() + added[static_cast<std::size_t>(ref.list)]++});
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

QStringList footprintLayers()
{
  return {"F.SilkS",   "F.Fab",  "F.CrtYd",   "F.Cu",      "F.Mask",    "F.Paste",  "F.Adhes",
          "B.SilkS",   "B.Fab",  "B.CrtYd",   "B.Cu",      "B.Mask",    "B.Paste",  "B.Adhes",
          "Edge.Cuts", "Margin", "Dwgs.User", "Cmts.User", "Eco1.User", "Eco2.User"};
}

std::vector<Field> itemFields(Side side, Ref ref, const Json& item)
{
  const bool symbol = side == Side::Symbol;
  std::vector<Field> fields;
  const auto number = [&](const char *key, const QString& label) {
    fields.push_back({key, label, Type::Number, {}});
  };
  if (ref.list == List::Pins) {
    fields = {{"/number", "Number", Type::Text, {}},
              {"/name", "Name", Type::Text, {}},
              typeOfPin(),
              shapeOfPin()};
    number("/x", "X mm");
    number("/y", "Y mm");
    fields.push_back({"/rotation",
                      "Direction",
                      Type::Choice,
                      {{"0 - right", 0}, {"90 - up", 90}, {"180 - left", 180}, {"270 - down", 270}}});
    number("/length", "Length mm");
    fields.push_back({"/hidden", "Hidden", Type::Check, {}});
    number("/nameSize", "Name size mm");
    number("/numberSize", "Number size mm");
  } else if (ref.list == List::Pads) {
    fields = {{"/number", "Number", Type::Text, {}}, typeOfPad(), shapeOfPad()};
    for (const auto& [key, label] : {std::pair{"/x", "X mm"},
                                     {"/y", "Y mm"},
                                     {"/rotation", "Rotation deg"},
                                     {"/width", "Width mm"},
                                     {"/height", "Height mm"},
                                     {"/drill", "Drill mm"},
                                     {"/drillHeight", "Drill height mm"},
                                     {"/roundness", "Corner ratio"}})
      number(key, label);
    fields.push_back({"/layers", "Layers", Type::Layers, {}});
  } else {
    if (ref.list == List::Properties && item.contains("value"))
      fields.push_back({"/value", "Text", Type::Text, {}});
    if (item.contains("text")) fields.push_back({"/text", "Text", Type::Text, {}});
    for (const auto& [key, label] : {std::pair{"/x", "X mm"},
                                     {"/y", "Y mm"},
                                     {"/radius", "Radius mm"},
                                     {"/xe", "Edge X mm"},
                                     {"/ye", "Edge Y mm"},
                                     {"/x1", "Start X mm"},
                                     {"/y1", "Start Y mm"},
                                     {"/xm", "Middle X mm"},
                                     {"/ym", "Middle Y mm"},
                                     {"/x2", "End X mm"},
                                     {"/y2", "End Y mm"}})
      if (item.contains(key + 1)) number(key, label);
    if (item.contains("points")) fields.push_back({"/points", "Points", Type::Points, {}});
    for (const auto& [key, label] : {std::pair{"/rotation", "Rotation deg"},
                                     {"/size", "Text size mm"},
                                     {"/thickness", "Line width mm"}})
      if (item.contains(key + 1)) number(key, label);
    // Every drawing has the stroke and fill fields, but they mean nothing for a text.
    const bool drawn = textAt(item, "kind") != "text";
    if (drawn && item.contains("strokeWidth")) number("/strokeWidth", "Line width mm");
    if (drawn && item.contains("strokeType"))
      fields.push_back({"/strokeType", "Line style", Type::Choice,
                        words({"default", "solid", "dash", "dot", "dash_dot", "dash_dot_dot"})});
    if (drawn && item.contains("fill")) {
      if (symbol)
        fields.push_back({"/fill", "Fill", Type::Choice, words({"none", "outline", "background"})});
      else fields.push_back({"/fill", "Filled", Type::Check, {}});
    }
    if (item.contains("hidden")) fields.push_back({"/hidden", "Hidden", Type::Check, {}});
    if (!symbol) fields.push_back({"/layer", "Layer", Type::Choice, layerChoices()});
  }
  if (symbol && ref.list != List::Properties) {
    fields.push_back({"/unit", "Unit (0 = all)", Type::Integer, {}});
    fields.push_back({"/style", "Style (0 = all)", Type::Integer, {}});
  }
  return fields;
}

std::vector<Field> documentFields(Side side)
{
  if (side == Side::Symbol)
    return {{"/name", "Name", Type::Text, {}},
            {"/reference", "Reference", Type::Text, {}},
            {"/value", "Value", Type::Text, {}},
            {"/footprint", "Footprint", Type::Text, {}},
            {"/datasheet", "Datasheet", Type::Text, {}},
            {"/description", "Description", Type::Text, {}},
            {"/keywords", "Keywords", Type::Text, {}},
            {"/symbol/hidePinNumbers", "Hide pin numbers", Type::Check, {}},
            {"/symbol/hidePinNames", "Hide pin names", Type::Check, {}},
            {"/symbol/pinNameOffset", "Pin name offset mm", Type::Number, {}},
            {"/symbol/inBom", "In bill of materials", Type::Check, {}},
            {"/symbol/onBoard", "On board", Type::Check, {}},
            {"/symbol/excludeFromSim", "Exclude from simulation", Type::Check, {}}};
  return {{"/land/name", "Footprint name", Type::Text, {}},
          {"/land/description", "Description", Type::Text, {}},
          {"/land/tags", "Tags", Type::Text, {}},
          {"/land/attribute", "Attribute", Type::Choice, words({"smd", "through_hole", "none"})},
          {"/land/layer", "Placement layer", Type::Choice, words({"F.Cu", "B.Cu"})}};
}

std::vector<Field> tableFields(Side side)
{
  const std::vector<std::pair<QString, Json>> yesNo = {{"no", false}, {"yes", true}};
  if (side == Side::Symbol)
    return {{"/number", "Number", Type::Text, {}},
            {"/name", "Name", Type::Text, {}},
            typeOfPin(),
            shapeOfPin(),
            {"/unit", "Unit", Type::Integer, {}},
            {"/style", "Style", Type::Integer, {}},
            {"/x", "X", Type::Number, {}},
            {"/y", "Y", Type::Number, {}},
            {"/rotation", "Angle", Type::Choice, {{"0", 0}, {"90", 90}, {"180", 180}, {"270", 270}}},
            {"/length", "Length", Type::Number, {}},
            {"/hidden", "Hidden", Type::Choice, yesNo}};
  return {{"/number", "Number", Type::Text, {}},
          typeOfPad(),
          shapeOfPad(),
          {"/x", "X", Type::Number, {}},
          {"/y", "Y", Type::Number, {}},
          {"/rotation", "Angle", Type::Number, {}},
          {"/width", "Width", Type::Number, {}},
          {"/height", "Height", Type::Number, {}},
          {"/drill", "Drill", Type::Number, {}},
          {"/drillHeight", "Drill H", Type::Number, {}},
          {"/roundness", "Corner", Type::Number, {}},
          {"/layers", "Layers", Type::Layers, {}}};
}

QString display(const Field& field, const Json& value)
{
  const auto number = [](const Json& v) {
    return QString::fromStdString(component::number(v.get<double>()));
  };
  switch (field.type) {
  case Type::Choice:
    for (const auto& [label, choice] : field.choices)
      if (choice == value) return label;
    if (value.is_number()) return number(value);
    return value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString();
  case Type::Number:
  case Type::Integer: return value.is_number() ? number(value) : QString();
  case Type::Check:   return value.is_boolean() && value.get<bool>() ? "yes" : "no";
  case Type::Layers:  {
    QStringList names;
    if (value.is_array())
      for (const auto& name : value) names << QString::fromStdString(name.get<std::string>());
    return names.join(", ");
  }
  case Type::Points: {
    QStringList points;
    if (value.is_array())
      for (const auto& point : value) points << number(point.at(0)) + " " + number(point.at(1));
    return points.join("; ");
  }
  case Type::Text: break;
  }
  return value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString();
}

Json parseField(const Field& field, const QString& text)
{
  const auto fail = [&](const QString& expected) -> Json {
    throw std::invalid_argument(
      QString("%1: \"%2\" is not %3").arg(field.label, text.left(60), expected).toStdString());
  };
  const auto number = [&](const QString& word) {
    bool ok = false;
    const double value = QLocale::c().toDouble(word, &ok);
    if (!ok || !std::isfinite(value)) fail("a number (use a dot for decimals)");
    return tidy(value);
  };
  switch (field.type) {
  case Type::Number:  return number(text.trimmed());
  case Type::Integer: {
    bool ok = false;
    const int value = text.trimmed().toInt(&ok);
    if (!ok || value < 0 || value > 1000) return fail("a whole number from 0 to 1000");
    return value;
  }
  case Type::Choice:
    for (const auto& [label, choice] : field.choices)
      if (label == text || (choice.is_string() && choice == text.toStdString())) return choice;
    return fail("one of the choices");
  case Type::Check:  return text == "yes";
  case Type::Layers: {
    auto layers = Json::array();
    static const QRegularExpression separators("[,;\\s]+");
    for (const auto& name : text.split(separators, Qt::SkipEmptyParts))
      layers.push_back(name.toStdString());
    return layers;
  }
  case Type::Points: {
    auto points = Json::array();
    static const QRegularExpression separators("[,\\s]+");
    for (const auto& pair : text.split(';', Qt::SkipEmptyParts)) {
      const auto parts = pair.split(separators, Qt::SkipEmptyParts);
      if (parts.size() != 2) return fail("a point list such as \"0 0; 1.27 0\"");
      points.push_back(Json::array({number(parts[0]), number(parts[1])}));
    }
    if (points.size() < 2) return fail("a list of at least two points");
    return points;
  }
  case Type::Text: break;
  }
  return text.toStdString();
}

void setField(Json& object, const Field& field, const Json& value)
{
  object[Json::json_pointer(field.key)] = value;
  if (field.key != "/type" || !object.contains("drill")) return;
  // KiCad's layer defaults follow the pad type. Layers the user chose stay.
  const bool hole = value == "thru_hole" || value == "np_thru_hole";
  const Json surface = {"F.Cu", "F.Paste", "F.Mask"}, through = {"*.Cu", "*.Mask"};
  auto current = object.value("layers", Json::array());
  const auto same = [&](Json expected) {
    std::sort(current.begin(), current.end());
    std::sort(expected.begin(), expected.end());
    return current == expected;
  };
  if (hole) {
    if (numberAt(object, "drill") <= 0)
      object["drill"] = tidy(0.6 * std::min(numberAt(object, "width"), numberAt(object, "height")));
    if (same(surface)) object["layers"] = through;
  } else {
    object["drill"] = object["drillHeight"] = 0.0;
    if (same(through)) object["layers"] = surface;
  }
}

}  // namespace scadagent::qt
