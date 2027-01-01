#include "component_canvas.h"
#include <qcolor.h>
#include <qhashfunctions.h>
#include <qnamespace.h>
#include <qtypes.h>
#include <qwidget.h>
#include <qsizepolicy.h>
#include <qpoint.h>
#include <qpolygon.h>
#include <qcoreevent.h>

#include <QFont>
#include <QFontMetricsF>
#include <QKeyEvent>
#include <QLineF>
#include <QMouseEvent>
#include <QPainter>
#include <QPalette>
#include <QPen>
#include <QRegularExpression>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <map>
#include <numbers>
#include <utility>
#include "qt/component_model.h"
#include <vector>
#include "agent.h"

namespace scadagent::qt {
namespace {

constexpr double minScale = 1, maxScale = 2000;  // pixels per mm
constexpr double pickPixels = 6, dragPixels = 4;

struct Theme {
  QColor background, grid, axis, body, fill, outlineFill, pin, name, number, field, hidden, select, tool;
};

// Symbols follow KiCad's light sheet, or a dark one under a dark palette. Footprints are always
// drawn on KiCad's dark board background.
Theme theme(const QPalette& palette, Side side)
{
  if (side == Side::Footprint)
    return {.background = "#001023",
            .grid = "#2c3f56",
            .axis = "#5c7690",
            .body = "#d0d2cd",
            .fill = "#d0d2cd",
            .outlineFill = "#d0d2cd",
            .pin = "#d0d2cd",
            .name = "#d0d2cd",
            .number = "#ffffff",
            .field = "#f2eda1",
            .hidden = "#70808f",
            .select = "#ffffff",
            .tool = "#e8f0f8"};
  if (palette.color(QPalette::Base).lightness() < 128)
    return {.background = "#1d2126",
            .grid = "#3c444d",
            .axis = "#66727e",
            .body = "#e58c7c",
            .fill = "#3b382a",
            .outlineFill = "#e58c7c",
            .pin = "#e58c7c",
            .name = "#6fd0cf",
            .number = "#f09a9a",
            .field = "#9cc4ff",
            .hidden = "#8b949c",
            .select = "#7ab8ff",
            .tool = "#dfe5ea"};
  return {.background = "#f5f4ef",
          .grid = "#c9c8c2",
          .axis = "#8a8a86",
          .body = "#840000",
          .fill = "#ffffc2",
          .outlineFill = "#840000",
          .pin = "#840000",
          .name = "#006464",
          .number = "#a90000",
          .field = "#1c4f91",
          .hidden = "#8f8f8f",
          .select = "#1769d2",
          .tool = "#303030"};
}

QColor layerColor(const QString& layer)
{
  static const std::map<QString, const char *> colors = {
    {"F.Cu", "#c83434"},      {"B.Cu", "#4d7fc4"},      {"F.SilkS", "#f2eda1"},
    {"B.SilkS", "#e8b2a7"},   {"F.Fab", "#afafaf"},     {"B.Fab", "#6f83a8"},
    {"F.CrtYd", "#ff26e2"},   {"B.CrtYd", "#26e9ff"},   {"F.Mask", "#d864ff"},
    {"B.Mask", "#02ffee"},    {"F.Paste", "#b4a09a"},   {"B.Paste", "#00c2c2"},
    {"F.Adhes", "#a83ea8"},   {"B.Adhes", "#4a5ae0"},   {"Edge.Cuts", "#d0d2cd"},
    {"Margin", "#ff26e2"},    {"Dwgs.User", "#c2c2c2"}, {"Cmts.User", "#5994dc"},
    {"Eco1.User", "#b4dbd2"}, {"Eco2.User", "#d8c852"}};
  const auto found = colors.find(layer);
  return found == colors.end() ? QColor("#c2c2c2") : QColor(found->second);
}

Qt::PenStyle penStyle(const QString& type)
{
  return type == "dash"           ? Qt::DashLine
         : type == "dot"          ? Qt::DotLine
         : type == "dash_dot"     ? Qt::DashDotLine
         : type == "dash_dot_dot" ? Qt::DashDotDotLine
                                  : Qt::SolidLine;
}

// KiCad writes an overbar as ~{text}.
std::vector<std::pair<QString, bool>> overbars(const QString& text)
{
  static const QRegularExpression expression("~\\{([^}]*)\\}");
  std::vector<std::pair<QString, bool>> runs;
  qsizetype at = 0;
  for (auto matches = expression.globalMatch(text); matches.hasNext();) {
    const auto match = matches.next();
    if (match.capturedStart() > at) runs.emplace_back(text.mid(at, match.capturedStart() - at), false);
    runs.emplace_back(match.captured(1), true);
    at = match.capturedEnd();
  }
  if (at < text.size()) runs.emplace_back(text.mid(at), false);
  return runs;
}

// Text that would read upside down is turned, which also swaps its justification.
double upright(double rotation, int& horizontal, int& vertical)
{
  rotation = std::fmod(std::fmod(rotation, 360) + 360, 360);
  if (rotation > 90.01 && rotation < 270.01) {
    horizontal = -horizontal;
    vertical = -vertical;
    rotation -= 180;
  }
  return rotation;
}

}  // namespace

ComponentCanvas::ComponentCanvas(ComponentModel& model, Side side, QWidget *parent)
  : QWidget(parent), model_(model), side_(side)
{
  setObjectName(side == Side::Symbol ? "symbolCanvas" : "footprintCanvas");
  setAccessibleName(side == Side::Symbol ? "Symbol drawing" : "Footprint drawing");
  setFocusPolicy(Qt::StrongFocus);
  setMouseTracking(true);
  setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
  if (side == Side::Footprint) grid_ = 0.25;
}

QPointF ComponentCanvas::toScreen(QPointF mm) const
{
  const QPointF d = (mm - centre_) * scale_;
  return {width() / 2.0 + d.x(), height() / 2.0 + (side_ == Side::Symbol ? -d.y() : d.y())};
}

QPointF ComponentCanvas::toDocument(QPointF screen) const
{
  const QPointF d = (screen - QPointF(width() / 2.0, height() / 2.0)) / scale_;
  return centre_ + QPointF(d.x(), side_ == Side::Symbol ? -d.y() : d.y());
}

QPointF ComponentCanvas::snapped(QPointF mm) const
{
  if (!snap_) return {tidy(mm.x()), tidy(mm.y())};
  return {tidy(std::round(mm.x() / grid_) * grid_), tidy(std::round(mm.y() / grid_) * grid_)};
}

void ComponentCanvas::setTool(Tool tool)
{
  if (tool == tool_) return;
  points_.clear();
  drag_ = Drag::None;
  tool_ = tool;
  setCursor(tool == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
  if (toolChanged) toolChanged(tool);
  update();
}

void ComponentCanvas::setGrid(double grid)
{
  grid_ = grid;
  update();
}

void ComponentCanvas::setSnap(bool on)
{
  snap_ = on;
}

void ComponentCanvas::setLayer(const QString& layer)
{
  layer_ = layer.toStdString();
  update();
}

QRectF ComponentCanvas::contentBounds() const
{
  QRectF bounds;
  for (const auto ref : model_.visible(side_)) {
    const double pad = ref.list == List::Pins ? 1 : 0.2;  // keeps line boxes from being empty
    bounds |= outline(model_.doc(), side_, ref, *model_.find(side_, ref))
                .boundingRect()
                .adjusted(-pad, -pad, pad, pad);
  }
  return bounds;
}

void ComponentCanvas::zoomToFit()
{
  QRectF bounds = contentBounds();
  if (bounds.isEmpty()) bounds = QRectF(-5, -5, 10, 10);
  centre_ = bounds.center();
  const double w = std::max(bounds.width(), 4.0), h = std::max(bounds.height(), 4.0);
  scale_ = std::clamp(0.88 * std::min(width() / w, height() / h), minScale, maxScale);
  fitted_ = true;
  update();
}

void ComponentCanvas::zoom(double factor, QPointF at)
{
  const QPointF before = toDocument(at);
  scale_ = std::clamp(scale_ * factor, minScale, maxScale);
  centre_ += before - toDocument(at);
  fitted_ = false;
  update();
}

void ComponentCanvas::cancel()
{
  if (drag_ != Drag::None) drag_ = Drag::None;
  else if (!points_.empty()) points_.clear();
  else if (tool_ != Tool::Select) setTool(Tool::Select);
  else model_.select(side_, {});
  update();
}

void ComponentCanvas::setCursorPoint(QPointF mm)
{
  cursor_ = mm;
  cursorShown_ = true;
  if (cursorMoved) cursorMoved(mm);
  update();
}

std::size_t ComponentCanvas::pointsNeeded() const
{
  switch (tool_) {
  case Tool::Pin:
  case Tool::Pad:
  case Tool::Text: return 1;
  case Tool::Arc:  return 3;
  case Tool::Poly: return 0;
  default:         return 2;
  }
}

Json ComponentCanvas::preview() const
{
  if (tool_ == Tool::Select || !cursorShown_) return nullptr;
  auto points = points_;
  points.push_back(cursor_);
  // Until the arc has its end, show the chord.
  const bool chord =
    (tool_ == Tool::Arc && points.size() == 2) || (tool_ == Tool::Poly && points.size() == 2);
  auto item = makeItem(model_, side_, tool_, points, placeRotation_, layer_);
  if (item.is_null() && (chord || tool_ == Tool::Arc))
    item = makeItem(model_, side_, side_ == Side::Symbol ? Tool::Poly : Tool::Line,
                    {points[0], points.back()}, 0, layer_);
  return item;
}

void ComponentCanvas::addPoint(QPointF mm)
{
  const bool closes =
    tool_ == Tool::Poly && side_ == Side::Footprint && points_.size() > 2 && mm == points_[0];
  if (!closes) points_.push_back(mm);
  if (closes || (pointsNeeded() && points_.size() >= pointsNeeded())) finishShape();
  update();
}

void ComponentCanvas::finishShape()
{
  const auto item = makeItem(model_, side_, tool_, points_, placeRotation_, layer_);
  if (item.is_null()) {
    // Keep the good points so the user can choose another last one.
    if (pointsNeeded() > 1 && points_.size() == pointsNeeded()) points_.pop_back();
    if (message) message("These points do not form a shape. Choose another point or press Escape.");
    return;
  }
  const bool text = tool_ == Tool::Text;
  const auto list = listFor(tool_);
  const auto index = model_.items(side_, list).size();
  points_.clear();
  model_.editAndSelect([&](Json& doc) { doc.at(sideKey(side_)).at(listKey(list)).push_back(item); },
                       side_, {{.list = list, .index = index}});
  if (text) {
    setTool(Tool::Select);
    if (textPlaced) textPlaced();
  }
}

void ComponentCanvas::resizeEvent(QResizeEvent *event)
{
  QWidget::resizeEvent(event);
  if (fitted_) zoomToFit();
}

void ComponentCanvas::wheelEvent(QWheelEvent *event)
{
  const double steps = event->angleDelta().y() / 120.0;
  if (steps != 0) zoom(std::pow(1.25, steps), event->position());
  event->accept();
}

void ComponentCanvas::mousePressEvent(QMouseEvent *event)
{
  const QPointF at = toDocument(event->position());
  pressScreen_ = event->position();
  pressPoint_ = at;
  if (event->button() == Qt::MiddleButton) {
    if (drag_ != Drag::None) return;
    drag_ = Drag::Pan;
    return;
  }
  if (event->button() == Qt::RightButton) {
    cancel();
    return;
  }
  if (event->button() != Qt::LeftButton || drag_ != Drag::None) return;
  setCursorPoint(snapped(at));
  if (tool_ != Tool::Select) {
    addPoint(cursor_);
    return;
  }
  pressed_ = pick(model_, side_, at, pickPixels / scale_);
  auto selection = model_.selection(side_);
  const auto found = pressed_ ? std::ranges::find(selection, *pressed_) : selection.end();
  pressedWasSelected_ = found != selection.end();
  if (!pressed_) {
    drag_ = Drag::Band;
    bandEnd_ = at;
    return;
  }
  if (event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier)) {
    if (pressedWasSelected_) selection.erase(found);
    else selection.push_back(*pressed_);
    model_.select(side_, selection);
    return;
  }
  if (!pressedWasSelected_) model_.select(side_, {*pressed_});
  drag_ = Drag::Pending;
  moveBy_ = {};
}

void ComponentCanvas::mouseMoveEvent(QMouseEvent *event)
{
  const QPointF at = toDocument(event->position());
  if (drag_ == Drag::Pan) {
    centre_ += toDocument(pressScreen_) - at;
    pressScreen_ = event->position();
    fitted_ = false;
    update();
    return;
  }
  setCursorPoint(snapped(at));
  const bool moved = QLineF(pressScreen_, event->position()).length() >= dragPixels;
  if (drag_ == Drag::Pending && moved) drag_ = Drag::Move;
  if (drag_ == Drag::Move && pressed_) {
    // The grabbed item lands on the grid and the others keep their distance to it.
    const auto *item = model_.find(side_, *pressed_);
    if (!item) {
      drag_ = Drag::None;
      return;
    }
    const QPointF anchor = anchorOf(model_.doc(), side_, *pressed_, *item);
    moveBy_ = snapped(anchor + at - pressPoint_) - anchor;
  }
  if (drag_ == Drag::Band) bandEnd_ = at;
}

void ComponentCanvas::mouseReleaseEvent(QMouseEvent *event)
{
  const auto drag = drag_;
  const bool moved = QLineF(pressScreen_, event->position()).length() >= dragPixels;
  if (event->button() == Qt::MiddleButton && drag == Drag::Pan) {
    drag_ = Drag::None;
    return;
  }
  if (event->button() != Qt::LeftButton || drag == Drag::Pan) return;
  drag_ = Drag::None;
  if (tool_ != Tool::Select) {
    // A two-point shape can also be drawn by dragging.
    if (pointsNeeded() == 2 && points_.size() == 1 && moved)
      addPoint(snapped(toDocument(event->position())));
    return;
  }
  if (drag == Drag::Move) {
    moveSelection(model_, side_, moveBy_);
  } else if (drag == Drag::Pending && pressedWasSelected_ && pressed_) {
    model_.select(side_, {*pressed_});
  } else if (drag == Drag::Band) {
    if (moved) selectInBand(event->modifiers());
    else if (!(event->modifiers() & (Qt::ShiftModifier | Qt::ControlModifier))) model_.select(side_, {});
  }
  update();
}

void ComponentCanvas::mouseDoubleClickEvent(QMouseEvent *event)
{
  // The first click of the pair already added this point.
  if (event->button() == Qt::LeftButton && tool_ == Tool::Poly && points_.size() > 1) finishShape();
  else mousePressEvent(event);
}

void ComponentCanvas::selectInBand(Qt::KeyboardModifiers modifiers)
{
  const QRectF band = QRectF(pressPoint_, bandEnd_).normalized();
  // As in KiCad, dragging right takes what is enclosed and dragging left what is touched.
  const bool enclosed = bandEnd_.x() >= pressPoint_.x();
  Selection selection;
  if (modifiers & (Qt::ShiftModifier | Qt::ControlModifier)) selection = model_.selection(side_);
  QPainterPath area;
  area.addRect(band);
  for (const auto ref : model_.visible(side_)) {
    const auto path = outline(model_.doc(), side_, ref, *model_.find(side_, ref));
    const auto box = path.boundingRect();
    const bool inside = band.contains(box.topLeft()) && band.contains(box.bottomRight());
    if (inside || (!enclosed && path.intersects(band))) selection.push_back(ref);
  }
  model_.select(side_, selection);
}

void ComponentCanvas::leaveEvent(QEvent *event)
{
  QWidget::leaveEvent(event);
  if (points_.empty() && drag_ == Drag::None) cursorShown_ = false;
  update();
}

void ComponentCanvas::keyPressEvent(QKeyEvent *event)
{
  const auto modifiers = event->modifiers() & ~Qt::KeypadModifier;
  QPointF step;
  switch (event->key()) {
  case Qt::Key_Left:  step = {-grid_, 0}; break;
  case Qt::Key_Right: step = {grid_, 0}; break;
  case Qt::Key_Up:    step = {0, side_ == Side::Symbol ? grid_ : -grid_}; break;
  case Qt::Key_Down:  step = {0, side_ == Side::Symbol ? -grid_ : grid_}; break;
  default:            break;
  }
  if (!step.isNull() && modifiers == Qt::NoModifier) {
    // Arrows nudge the selection, or steer the crosshair while a drawing tool is active.
    if (tool_ == Tool::Select) moveSelection(model_, side_, step);
    else setCursorPoint(snapped(cursor_ + step));
    return;
  }
  if (modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) {
    event->ignore();
    return;
  }
  const bool symbol = side_ == Side::Symbol;
  switch (event->key()) {
  case Qt::Key_Escape: cancel(); return;
  case Qt::Key_Delete:
  case Qt::Key_Backspace:
    if (!model_.selection(side_).empty() && !removeSelection(model_, side_) && message)
      message("The standard fields cannot be deleted. Hide them instead.");
    return;
  case Qt::Key_R:
    if (tool_ == Tool::Select) rotateSelection(model_, side_, grid_);
    else placeRotation_ = std::fmod(placeRotation_ + 90, 360);
    update();
    return;
  case Qt::Key_Return:
  case Qt::Key_Enter:
    if (tool_ == Tool::Select) break;
    if (tool_ == Tool::Poly && !points_.empty() && points_.back() == cursor_) finishShape();
    else addPoint(cursor_);
    return;
  case Qt::Key_Plus:
  case Qt::Key_Equal: zoom(1.25, rect().center()); return;
  case Qt::Key_Minus: zoom(0.8, rect().center()); return;
  case Qt::Key_Home:  zoomToFit(); return;
  case Qt::Key_S:     setTool(Tool::Select); return;
  case Qt::Key_P:     setTool(symbol ? Tool::Pin : Tool::Pad); return;
  case Qt::Key_B:     setTool(Tool::Rectangle); return;
  case Qt::Key_C:     setTool(Tool::Circle); return;
  case Qt::Key_A:     setTool(Tool::Arc); return;
  case Qt::Key_L:     setTool(symbol ? Tool::Poly : Tool::Line); return;
  case Qt::Key_G:     setTool(Tool::Poly); return;
  case Qt::Key_T:     setTool(Tool::Text); return;
  default:            break;
  }
  QWidget::keyPressEvent(event);
}

void ComponentCanvas::paintGrid(QPainter& painter) const
{
  const auto colors = theme(palette(), side_);
  double step = grid_;
  while (step * scale_ < 9) step *= step * 5 * scale_ < 9 ? 5 : 2;
  const QPointF a = toDocument(QPointF(0, 0)), b = toDocument(QPointF(width(), height()));
  const QRectF area = QRectF(a, b).normalized();
  painter.setPen(QPen(colors.grid, 1.6));
  std::vector<QPointF> dots;
  // Counted loops, because adding a step to a huge coordinate does not change it.
  const double left = std::ceil(area.left() / step), top = std::ceil(area.top() / step);
  const int columns = static_cast<int>(std::clamp(area.width() / step + 1, 0.0, 2000.0));
  const int rows = static_cast<int>(std::clamp(area.height() / step + 1, 0.0, 2000.0));
  for (int column = 0; column < columns; ++column)
    for (int row = 0; row < rows; ++row)
      dots.push_back(toScreen({(left + column) * step, (top + row) * step}));
  painter.drawPoints(dots.data(), static_cast<int>(dots.size()));
  const QPointF origin = toScreen({0, 0});
  painter.setPen(QPen(colors.axis, 1));
  painter.drawLine(QPointF(0, origin.y()), QPointF(width(), origin.y()));
  painter.drawLine(QPointF(origin.x(), 0), QPointF(origin.x(), height()));
}

void ComponentCanvas::paintText(QPainter& painter, const QString& text, QPointF mm, double rotation,
                                double size, int horizontal, int vertical, const QColor& ink) const
{
  const double pixels = size * scale_ * 1.3;  // KiCad sizes are capital heights
  if (text.isEmpty() || pixels < 3) return;
  rotation = upright(rotation, horizontal, vertical);
  QFont plain = font();
  plain.setPixelSize(std::min(static_cast<int>(std::lround(pixels)), 2000));
  QFont over = plain;
  over.setOverline(true);
  const QFontMetricsF metrics(plain);
  const auto runs = overbars(text);
  double wide = 0;
  for (const auto& run : runs) wide += metrics.horizontalAdvance(run.first);
  painter.save();
  painter.translate(toScreen(mm));
  painter.rotate(-rotation);
  painter.setPen(ink);
  double x = horizontal < 0 ? 0 : horizontal > 0 ? -wide : -wide / 2;
  const double high = metrics.capHeight();
  const double y = vertical < 0 ? high : vertical > 0 ? 0 : high / 2;
  for (const auto& [word, bar] : runs) {
    painter.setFont(bar ? over : plain);
    painter.drawText(QPointF(x, y), word);
    x += metrics.horizontalAdvance(word);
  }
  painter.restore();
}

void ComponentCanvas::paintPin(QPainter& painter, const Json& pin, QColor ink, bool override) const
{
  const auto colors = theme(palette(), side_);
  const auto& symbol = model_.doc().at("symbol");
  const QPointF start = pointAt(pin, "x", "y"), end = pinEnd(pin);
  const double rotation = numberAt(pin, "rotation"), angle = rotation * std::numbers::pi / 180;
  const QPointF along(std::cos(angle), std::sin(angle)), across(-along.y(), along.x());
  const auto shape = textAt(pin, "shape");
  const bool hidden = pin.value("hidden", false);
  if (hidden && !override) ink = colors.hidden;
  const auto line = [&](QPointF a, QPointF b) { painter.drawLine(toScreen(a), toScreen(b)); };
  painter.setPen(QPen(ink, std::max(1.2, 0.15 * scale_), Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  painter.setBrush(Qt::NoBrush);

  constexpr double mark = 0.635;
  QPointF lineEnd = end;
  if (shape.startsWith("inverted")) {
    lineEnd = end - 2 * mark * along;
    painter.drawEllipse(toScreen(end - mark * along), mark * scale_, mark * scale_);
  }
  line(start, lineEnd);
  if (shape.contains("clock")) {
    const QPointF tip = end + 1.5 * mark * along;
    line(end + mark * across, tip);
    line(end - mark * across, tip);
  }
  const QPointF up = across.y() > across.x() ? across : -across;
  if (shape == "input_low" || shape == "clock_low" || shape == "edge_clock_high") {
    line(end, end - 2 * mark * along + 2 * mark * up);
    line(end - 2 * mark * along, end - 2 * mark * along + 2 * mark * up);
  }
  if (shape == "output_low") line(end - 2 * mark * along, end + 2 * mark * up);
  if (shape == "non_logic") {
    line(end - mark * (along + across), end + mark * (along + across));
    line(end - mark * (along - across), end + mark * (along - across));
  }
  // The connection point of an unwired pin.
  painter.setPen(QPen(ink, 1));
  painter.drawEllipse(toScreen(start), 0.38 * scale_, 0.38 * scale_);

  const bool quiet = override || hidden;
  const double offset = numberAt(symbol, "pinNameOffset", 0.508);
  const double inner = offset + (shape.contains("clock") ? 1.5 * mark : 0.2);
  const double nameSize = numberAt(pin, "nameSize", 1.27),
               numberSize = numberAt(pin, "numberSize", 1.27);
  const bool names = !symbol.value("hidePinNames", false) && textAt(pin, "name") != "~";
  const bool numbers = !symbol.value("hidePinNumbers", false);
  const QPointF middle = (start + end) / 2;
  const QPointF above = 0.3 * up;
  const double level = std::fmod(rotation, 180);
  if (names && offset > 0)
    paintText(painter, textAt(pin, "name"), end + inner * along, rotation, nameSize, -1, 0,
              quiet ? ink : colors.name);
  if (names && offset <= 0)
    paintText(painter, textAt(pin, "name"), middle + above, level, nameSize, 0, 1,
              quiet ? ink : colors.name);
  if (numbers) {
    // With names outside the body, the number moves below the line.
    const bool below = names && offset <= 0;
    paintText(painter, textAt(pin, "number"), below ? middle - above : middle + above, level, numberSize,
              0, below ? -1 : 1, quiet ? ink : colors.number);
  }
}

void ComponentCanvas::paintPad(QPainter& painter, const Json& pad, bool selected) const
{
  const auto colors = theme(palette(), side_);
  QString layer;
  bool through = false;
  if (pad.contains("layers"))
    for (const auto& name : pad.at("layers")) {
      const auto text = QString::fromStdString(name.get<std::string>());
      through = through || text == "*.Cu" || text == "F&B.Cu";
      if (layer.isEmpty() || (text.endsWith(".Cu") && !layer.endsWith(".Cu"))) layer = text;
    }
  const auto type = textAt(pad, "type");
  const bool bare = type == "np_thru_hole";
  QColor ink = through ? QColor("#b5a642") : layerColor(layer);
  if (bare) ink = QColor("#1ac4d2");
  const auto path = outline(model_.doc(), side_, {.list = List::Pads, .index = 0}, pad);
  QPolygonF shape;
  for (const auto& point : path.toFillPolygon(QTransform::fromScale(scale_, scale_)))
    shape << toScreen(point / scale_);
  painter.setPen(selected ? QPen(colors.select, 2.5) : QPen(ink.lighter(125), 1));
  painter.setBrush(bare ? Qt::NoBrush : QBrush(ink));
  painter.drawPolygon(shape);
  const QPointF centre = pointAt(pad, "x", "y");
  const double rotation = numberAt(pad, "rotation"), drill = numberAt(pad, "drill");
  if (drill > 0) {
    const double high = numberAt(pad, "drillHeight") > 0 ? numberAt(pad, "drillHeight") : drill;
    const double w = drill * scale_, h = high * scale_;
    painter.save();
    painter.translate(toScreen(centre));
    painter.rotate(-rotation);
    painter.setPen(QPen(bare ? ink : QColor("#e3b72e"), 1.5));
    painter.setBrush(colors.background);
    painter.drawRoundedRect(QRectF(-w / 2, -h / 2, w, h), std::min(w, h) / 2, std::min(w, h) / 2);
    painter.restore();
  }
  const auto number = textAt(pad, "number");
  const double w = numberAt(pad, "width"), h = numberAt(pad, "height");
  const double length = std::max<double>(1, static_cast<double>(number.size()));
  const bool tall = h > w * 1.2 && length > 1;
  const double size = 0.55 * std::min({w, h, 1.3 * std::max(w, h) / length});
  paintText(painter, number, centre, rotation + (tall ? 90 : 0), size, 0, 0, colors.number);
}

void ComponentCanvas::paintGraphic(QPainter& painter, const Json& item, QColor ink, QColor fill,
                                   bool selected) const
{
  const auto path = outline(model_.doc(), side_, {.list = List::Graphics, .index = 0}, item);
  QTransform view;
  view.translate(width() / 2.0, height() / 2.0);
  view.scale(scale_, side_ == Side::Symbol ? -scale_ : scale_);
  view.translate(-centre_.x(), -centre_.y());
  // A zero width means the default line of the sheet, which is 6 mil. A negative one means no line,
  // but a selected shape still shows where it is.
  const double stroke = numberAt(item, "strokeWidth");
  painter.setPen(QPen(ink, std::max(1.2, (stroke > 0 ? stroke : 0.1524) * scale_),
                      penStyle(textAt(item, "strokeType")), Qt::RoundCap, Qt::RoundJoin));
  if (stroke < 0) painter.setPen(selected ? QPen(ink, 1.2, Qt::DotLine) : QPen(Qt::NoPen));
  painter.setBrush(fill.isValid() ? QBrush(fill) : Qt::NoBrush);
  painter.drawPath(view.map(path));
}

void ComponentCanvas::paintItem(QPainter& painter, Ref ref, const Json& item, bool selected) const
{
  const auto colors = theme(palette(), side_);
  if (ref.list == List::Pins)
    return paintPin(painter, item, selected ? colors.select : colors.pin, selected);
  if (ref.list == List::Pads) return paintPad(painter, item, selected);
  const bool symbol = side_ == Side::Symbol;
  QColor ink = symbol ? colors.body : layerColor(textAt(item, "layer"));
  if (ref.list == List::Properties) {
    if (symbol) ink = colors.field;
    if (item.value("hidden", false)) ink = colors.hidden;
    if (selected) ink = colors.select;
    return paintText(painter, propertyText(model_.doc(), side_, item), pointAt(item, "x", "y"),
                     numberAt(item, "rotation"), numberAt(item, "size", 1), horizontalJustify(item),
                     verticalJustify(item), ink);
  }
  QColor fill;
  if (isFilled(item)) {
    fill = !symbol ? ink : item.at("fill") == "background" ? colors.fill : colors.outlineFill;
    if (!symbol) fill.setAlpha(120);
  }
  if (selected) ink = colors.select;
  if (textAt(item, "kind") != "text") return paintGraphic(painter, item, ink, fill, selected);
  auto text = textAt(item, "text");
  for (const auto& property : model_.items(side_, List::Properties)) {
    const auto key = textAt(property, "key");
    text.replace("${" + key.toUpper() + "}", propertyText(model_.doc(), side_, property));
  }
  paintText(painter, text, pointAt(item, "x", "y"), numberAt(item, "rotation"),
            numberAt(item, "size", 1), horizontalJustify(item), verticalJustify(item), ink);
}

void ComponentCanvas::paintEvent(QPaintEvent *)
{
  QPainter painter(this);
  painter.setRenderHint(QPainter::Antialiasing);
  const auto colors = theme(palette(), side_);
  painter.fillRect(rect(), colors.background);
  try {
    paintGrid(painter);
    const auto& selection = model_.selection(side_);
    auto items = model_.visible(side_);
    // Filled bodies first, then outlines, pads and pins, and the active layer on top.
    const auto depth = [&](Ref ref) {
      const auto& item = *model_.find(side_, ref);
      if (ref.list != List::Graphics) return ref.list == List::Properties ? 4 : 2;
      if (side_ == Side::Symbol) return item.value("fill", Json()) == "background" ? 0 : 1;
      return item.value("layer", std::string()) == layer_ ? 3 : 1;
    };
    std::ranges::stable_sort(items, {}, depth);
    for (const auto ref : items) {
      const bool selected = std::ranges::binary_search(selection, ref);
      if (selected && drag_ == Drag::Move) {
        Json moved = *model_.find(side_, ref);
        translate(moved, moveBy_);
        paintItem(painter, ref, moved, true);
      } else {
        paintItem(painter, ref, *model_.find(side_, ref), selected);
      }
    }
    if (const auto item = preview(); !item.is_null()) {
      painter.setOpacity(0.7);
      paintItem(painter, {.list = listFor(tool_), .index = 0}, item, false);
      painter.setOpacity(1);
    }
    if (items.empty() && points_.empty() && tool_ == Tool::Select) {
      painter.setPen(colors.tool);
      painter.setFont(font());
      painter.drawText(
        rect().adjusted(12, 12, -12, -12), Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap,
        side_ == Side::Symbol ? "Empty symbol. Pick a tool, or start from New or Open."
                              : "Empty footprint. Pick a tool, or start from New or Open.");
    }
  } catch (const std::exception& error) {
    painter.setPen(colors.tool);
    painter.drawText(rect().adjusted(12, 12, -12, -12), Qt::TextWordWrap,
                     QString("Cannot draw this component: %1").arg(QString::fromUtf8(error.what())));
  }
  if (drag_ == Drag::Band) {
    QColor wash = colors.select;
    wash.setAlpha(40);
    painter.setPen(
      QPen(colors.select, 1, bandEnd_.x() >= pressPoint_.x() ? Qt::SolidLine : Qt::DashLine));
    painter.setBrush(wash);
    painter.drawRect(QRectF(toScreen(pressPoint_), toScreen(bandEnd_)).normalized());
  }
  if (tool_ != Tool::Select && cursorShown_) {
    const QPointF at = toScreen(cursor_);
    painter.setPen(QPen(colors.tool, 1));
    painter.drawLine(at - QPointF(12, 0), at + QPointF(12, 0));
    painter.drawLine(at - QPointF(0, 12), at + QPointF(0, 12));
  }
  if (hasFocus()) {
    painter.setPen(QPen(palette().color(QPalette::Highlight), 2));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(rect().adjusted(1, 1, -1, -1));
  }
}

}  // namespace scadagent::qt
