#pragma once

#include "component_model.h"

#include <QColor>
#include <QTransform>
#include <QWidget>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

class QPainter;

namespace scadagent::qt {

// KiCad-like drawing area of one side of the component.
class ComponentCanvas final : public QWidget
{
public:
  ComponentCanvas(ComponentModel& model, Side side, QWidget *parent = nullptr);

  QPointF toScreen(QPointF mm) const;
  QPointF toDocument(QPointF screen) const;
  double pixelsPerMm() const { return scale_; }

  void setTool(Tool tool);
  Tool tool() const { return tool_; }
  void setGrid(double grid);
  double grid() const { return grid_; }
  void setSnap(bool on);
  void setLayer(const QString& layer);
  void zoomToFit();
  void zoom(double factor, QPointF at);
  void cancel();  // the Escape key

  std::function<void(Tool)> toolChanged;
  std::function<void(QPointF)> cursorMoved;
  std::function<void(const QString&)> message;
  std::function<void()> textPlaced;

  QSize sizeHint() const override { return {520, 420}; }
  QSize minimumSizeHint() const override { return {160, 120}; }

protected:
  void paintEvent(QPaintEvent *event) override;
  void resizeEvent(QResizeEvent *event) override;
  void wheelEvent(QWheelEvent *event) override;
  void mousePressEvent(QMouseEvent *event) override;
  void mouseMoveEvent(QMouseEvent *event) override;
  void mouseReleaseEvent(QMouseEvent *event) override;
  void mouseDoubleClickEvent(QMouseEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void leaveEvent(QEvent *event) override;

private:
  enum class Drag : std::uint8_t { None, Pan, Pending, Move, Band };

  QPointF snapped(QPointF mm) const;
  void setCursorPoint(QPointF mm);
  void addPoint(QPointF mm);
  void finishShape();
  std::size_t pointsNeeded() const;  // 0 for shapes that end on request
  Json preview() const;
  QRectF contentBounds() const;
  void selectInBand(Qt::KeyboardModifiers modifiers);

  void paintGrid(QPainter& painter) const;
  void paintItem(QPainter& painter, Ref ref, const Json& item, bool selected) const;
  void paintPin(QPainter& painter, const Json& pin, QColor ink, bool override) const;
  void paintPad(QPainter& painter, const Json& pad, bool selected) const;
  void paintGraphic(QPainter& painter, const Json& item, QColor ink, QColor fill, bool selected) const;
  void paintText(QPainter& painter, const QString& text, QPointF mm, double rotation, double size,
                 int horizontal, int vertical, const QColor& ink) const;

  ComponentModel& model_;
  Side side_;
  Tool tool_ = Tool::Select;
  double grid_ = symbolGrid;
  bool snap_ = true;
  std::string layer_ = "F.SilkS";

  double scale_ = 24;
  QPointF centre_;      // document point in the middle of the widget
  bool fitted_ = true;  // follow resizes until the user zooms or pans

  Drag drag_ = Drag::None;
  QPointF pressScreen_;
  QPointF pressPoint_;
  QPointF moveBy_;
  QPointF bandEnd_;
  std::optional<Ref> pressed_;
  bool pressedWasSelected_ = false;

  QPointF cursor_;
  bool cursorShown_ = false;
  std::vector<QPointF> points_;
  double placeRotation_ = 0;
};

}  // namespace scadagent::qt
