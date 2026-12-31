#include "route_controls.h"
#include <QtCore/qhashfunctions.h>
#include <QtWidgets/qwidget.h>
#include <QtCore/qnamespace.h>
#include <QtGui/qpalette.h>

#include "agent.h"
#include "live/live.h"
#include "layerchange/layerchange.h"
#include "routing/routing.h"
#include "shove/shove.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDoubleSpinBox>
#include <QKeyEvent>
#include <QVBoxLayout>
#include <set>
#include <QEvent>
#include <QGraphicsPathItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QLabel>
#include <QMouseEvent>
#include <QPainterPath>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <cstddef>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace scadagent::qt {
namespace {
constexpr double sceneLeft = 30.0;
constexpr double sceneTop = 78.0;
constexpr double sceneScale = 12.0;

QString idText(const Json& value, const char *field)
{
  return QString::fromStdString(value.value(field, std::string{}));
}
}  // namespace

RouteControls::RouteControls(std::filesystem::path root, QGraphicsView *boardView, QWidget *parent)
  : QWidget(parent), root_(std::move(root)), boardView_(boardView)
{
  if (!boardView_) throw std::invalid_argument("Route controls need a board view");
  setObjectName("routeControls");
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(6, 4, 6, 4);
  outer->setSpacing(3);
  auto *row = new QHBoxLayout;
  row->setSpacing(6);
  auto *label = new QLabel("Layer", this);
  label->setObjectName("routeLabel");
  row->addWidget(label);
  layer_ = new QComboBox(this);
  layer_->setObjectName("routeLayer");
  layer_->setToolTip("Copper layer for the new trace");
  row->addWidget(layer_);
  width_ = new QDoubleSpinBox(this);
  width_->setObjectName("routeWidth");
  width_->setAccessibleName("Trace width in millimetres");
  width_->setToolTip("Trace width");
  width_->setRange(0.01, 10.0);
  width_->setSingleStep(0.05);
  width_->setValue(0.45);
  width_->setSuffix(" mm");
  row->addWidget(width_);
  shoveEnabled_ = new QCheckBox("Shove", this);
  shoveEnabled_->setObjectName("routeShove");
  shoveEnabled_->setToolTip("Preview this route while pushing unlocked conflicting traces");
  row->addWidget(shoveEnabled_);
  maxPush_ = new QDoubleSpinBox(this);
  maxPush_->setObjectName("routeMaxPush");
  maxPush_->setAccessibleName("Maximum shove distance in millimetres");
  maxPush_->setToolTip("Bounded maximum displacement for a pushed trace");
  maxPush_->setRange(0.0, 20.0);
  maxPush_->setSingleStep(0.5);
  maxPush_->setValue(5.0);
  maxPush_->setSuffix(" mm push");
  maxPush_->setEnabled(false);
  row->addWidget(maxPush_);
  viaEnabled_ = new QCheckBox("Via", this);
  viaEnabled_->setObjectName("routeVia");
  viaEnabled_->setToolTip("Split the trace across layers at its first bend");
  row->addWidget(viaEnabled_);
  viaLayer_ = new QComboBox(this);
  viaLayer_->setObjectName("routeViaToLayer");
  viaLayer_->setToolTip("Copper layer after the via");
  row->addWidget(viaLayer_);
  outer->addLayout(row);
  auto *actions = new QHBoxLayout;
  actions->setSpacing(6);
  viaKind_ = new QComboBox(this);
  viaKind_->setObjectName("routeViaKind");
  viaKind_->setAccessibleName("Via span");
  viaKind_->addItem("Through", "through");
  viaKind_->addItem("Blind", "blind");
  viaKind_->addItem("Buried", "buried");
  viaKind_->setEnabled(false);
  actions->addWidget(viaKind_);
  routeButton_ = new QPushButton("Start route", this);
  routeButton_->setObjectName("routeStart");
  actions->addWidget(routeButton_);
  previewButton_ = new QPushButton("Preview", this);
  previewButton_->setObjectName("routePreview");
  previewButton_->setEnabled(false);
  actions->addWidget(previewButton_);
  applyButton_ = new QPushButton("Apply", this);
  applyButton_->setObjectName("routeApply");
  applyButton_->setEnabled(false);
  actions->addWidget(applyButton_);
  cancelButton_ = new QPushButton("Cancel", this);
  cancelButton_->setObjectName("routeCancel");
  cancelButton_->setEnabled(false);
  actions->addWidget(cancelButton_);
  outer->addLayout(actions);
  status_ = new QLabel(
    "Choose Route, then click a source pad, optional bend points, and a same-net target.", this);
  status_->setObjectName("routeStatus");
  status_->setWordWrap(true);
  status_->setTextFormat(Qt::PlainText);
  outer->addWidget(status_);
  boardView_->installEventFilter(this);
  boardView_->setMouseTracking(true);
  boardView_->viewport()->setMouseTracking(true);
  boardView_->viewport()->installEventFilter(this);
  connect(routeButton_, &QPushButton::clicked, this, [this] { startRoute(); });
  connect(previewButton_, &QPushButton::clicked, this, [this] { previewRoute(); });
  connect(applyButton_, &QPushButton::clicked, this, [this] { applyRoute(); });
  connect(cancelButton_, &QPushButton::clicked, this, [this] { cancelRoute(); });
  const auto invalidatePreview = [this] {
    shoveCandidate_ = nullptr;
    if (shoveTimer_) shoveTimer_->stop();
    if (!ready_) {
      if (active_) drawDraft();
      return;
    }
    ready_ = false;
    applyButton_->setEnabled(false);
    setMessage("Route settings changed · preview again before apply.");
  };
  connect(width_, &QDoubleSpinBox::valueChanged, this,
          [invalidatePreview](double) { invalidatePreview(); });
  connect(layer_, &QComboBox::currentIndexChanged, this,
          [invalidatePreview](int) { invalidatePreview(); });
  connect(viaLayer_, &QComboBox::currentIndexChanged, this,
          [invalidatePreview](int) { invalidatePreview(); });
  connect(viaKind_, &QComboBox::currentIndexChanged, this,
          [invalidatePreview](int) { invalidatePreview(); });
  connect(viaEnabled_, &QCheckBox::toggled, this, [this, invalidatePreview](bool enabled) {
    viaKind_->setEnabled(enabled && viaLayer_->count() >= 4);
    if (enabled && shoveEnabled_->isChecked()) {
      const QSignalBlocker blocker(shoveEnabled_);
      shoveEnabled_->setChecked(false);
      maxPush_->setEnabled(false);
    }
    invalidatePreview();
  });
  connect(shoveEnabled_, &QCheckBox::toggled, this, [this, invalidatePreview](bool enabled) {
    if (enabled) {
      viaEnabled_->setEnabled(false);
      viaKind_->setEnabled(false);
      if (viaEnabled_->isChecked()) {
        const QSignalBlocker blocker(viaEnabled_);
        viaEnabled_->setChecked(false);
      }
    }
    maxPush_->setEnabled(enabled);
    if (!enabled) viaEnabled_->setEnabled(viaLayer_->count() > 1 && board_.contains("layers"));
    shoveCandidate_ = nullptr;
    shoveTimer_->stop();
    invalidatePreview();
    drawDraft();
  });
  connect(maxPush_, &QDoubleSpinBox::valueChanged, this, [this, invalidatePreview](double) {
    shoveCandidate_ = nullptr;
    invalidatePreview();
  });
  shoveTimer_ = new QTimer(this);
  shoveTimer_->setSingleShot(true);
  shoveTimer_->setInterval(85);
  connect(shoveTimer_, &QTimer::timeout, this, [this] { updateShoveCandidate(); });
}

void RouteControls::syncState(Json state)
{
  const auto incomingRevision = state.value("revision", std::size_t{});
  if (stateReady_ && incomingRevision != revision_ && (active_ || ready_ || points_.size() >= 2)) {
    if (shoveTimer_) shoveTimer_->stop();
    shoveCandidate_ = nullptr;
    conflict_ = true;
    ready_ = false;
    applyButton_->setEnabled(false);
    setMessage("Workspace changed while routing. Cancel and start again from the current revision.",
               true);
  }
  state_ = std::move(state);
  revision_ = incomingRevision;
  stateReady_ = true;
  board_ = Json::object();
  if (state_.contains("project")) {
    try {
      board_ = eda::routing(Json{{"action", "view"}, {"project", state_.at("project")}}).at("board");
    } catch (const std::exception& error) {
      setMessage(QString("Board routing unavailable: %1").arg(QString::fromUtf8(error.what())), true);
    }
  }
  const bool hasExplicitStackup = board_.contains("layers") && board_.at("layers").is_number_integer();
  const int layers = board_.value("layers", 1);
  const int oldLayer = layer_->currentData().toInt();
  layer_->clear();
  viaLayer_->clear();
  for (int index = 1; index <= std::clamp(layers, 1, 8); ++index) {
    layer_->addItem(QString("L%1").arg(index), index);
    viaLayer_->addItem(QString("to L%1").arg(index), index);
  }
  const int found = layer_->findData(oldLayer);
  if (found >= 0) layer_->setCurrentIndex(found);
  if (viaLayer_->count() > 1)
    viaLayer_->setCurrentIndex((layer_->currentIndex() + 1) % viaLayer_->count());
  viaEnabled_->setEnabled(hasExplicitStackup && viaLayer_->count() > 1 && !shoveEnabled_->isChecked());
  if (!viaEnabled_->isEnabled()) viaEnabled_->setChecked(false);
  if (viaLayer_->count() < 4) viaKind_->setCurrentIndex(0);
  viaKind_->setEnabled(viaEnabled_->isChecked() && viaLayer_->count() >= 4);
  if (!active_ && !ready_ && !conflict_)
    setMessage(
      QString("Revision %1 · click source pad, bend points, then same-net target.").arg(revision_));
}

std::optional<QPointF> RouteControls::padScenePoint(const std::string& name) const
{
  for (const auto& pad : board_.value("pads", Json::array()))
    if (pad.value("name", std::string{}) == name)
      return QPointF(
        sceneLeft + pad.at("x").get<double>() * sceneScale,
        sceneTop + (board_.at("height").get<double>() - pad.at("y").get<double>()) * sceneScale);
  return std::nullopt;
}

QPointF RouteControls::scenePointForPhysical(double x, double y) const
{
  return {sceneLeft + x * sceneScale, sceneTop + (board_.value("height", 0.0) - y) * sceneScale};
}

bool RouteControls::eventFilter(QObject *watched, QEvent *event)
{
  if (watched == boardView_ && event->type() == QEvent::KeyPress &&
      (active_ || cancelButton_->isEnabled())) {
    const auto key = static_cast<QKeyEvent *>(event)->key();
    if (key == Qt::Key_Escape) {
      cancelRoute();
      return true;
    }
    if (key == Qt::Key_Backspace && active_ && points_.size() > 1) {
      points_.erase(points_.size() - 1);
      shoveCandidate_ = nullptr;
      if (shoveTimer_) shoveTimer_->stop();
      drawDraft();
      setMessage("Last bend removed.");
      return true;
    }
  }
  if ((watched == boardView_->viewport() || watched == boardView_) && active_ && !conflict_ &&
      !points_.empty() && event->type() == QEvent::MouseMove) {
    const QPoint point = static_cast<QMouseEvent *>(event)->position().toPoint();
    const QPointF cursor =
      watched == boardView_->viewport()
        ? boardView_->mapToScene(point)
        : boardView_->mapToScene(boardView_->viewport()->mapFrom(boardView_, point));
    if (shoveEnabled_->isChecked()) scheduleShove(cursor);
    else drawDraft(cursor);
    return true;
  }
  if (watched == boardView_->viewport() && event->type() == QEvent::MouseButtonRelease && active_ &&
      !conflict_) {
    auto const *mouse = static_cast<QMouseEvent *>(event);
    if (mouse->button() == Qt::LeftButton) {
      acceptBoardClick(boardView_->mapToScene(mouse->position().toPoint()));
      return true;
    }
  }
  return QWidget::eventFilter(watched, event);
}

void RouteControls::changeEvent(QEvent *event)
{
  QWidget::changeEvent(event);
  if (event->type() == QEvent::PaletteChange || event->type() == QEvent::ApplicationPaletteChange)
    recolorStatus();
}

void RouteControls::startRoute()
{
  if (!state_.is_object() || conflict_) return;
  active_ = true;
  ready_ = false;
  sourcePad_.clear();
  net_.clear();
  points_ = Json::array();
  changes_ = Json::array();
  preview_ = nullptr;
  shoveCandidate_ = nullptr;
  traceId_.clear();
  previewButton_->setEnabled(false);
  applyButton_->setEnabled(false);
  cancelButton_->setEnabled(true);
  routeButton_->setEnabled(false);
  drawDraft();
  boardView_->setFocus();
  setMessage("Click a source pad. Backspace removes a bend. Esc cancels.");
}

void RouteControls::cancelRoute()
{
  if (shoveTimer_) shoveTimer_->stop();
  active_ = false;
  ready_ = false;
  conflict_ = false;
  sourcePad_.clear();
  net_.clear();
  points_ = Json::array();
  changes_ = Json::array();
  preview_ = nullptr;
  shoveCandidate_ = nullptr;
  traceId_.clear();
  previewButton_->setEnabled(false);
  applyButton_->setEnabled(false);
  cancelButton_->setEnabled(false);
  routeButton_->setEnabled(true);
  drawDraft();
  setMessage(QString("Revision %1 · route cancelled.").arg(revision_));
}

void RouteControls::acceptBoardClick(const QPointF& scenePoint)
{
  if (board_.empty() || !board_.contains("pads") || !board_.at("pads").is_array()) return;
  const double height = board_.at("height").get<double>();
  const QPointF physical((scenePoint.x() - sceneLeft) / sceneScale,
                         height - (scenePoint.y() - sceneTop) / sceneScale);
  const Json *hit = nullptr;
  double best = 1e9;
  for (const auto& pad : board_.at("pads")) {
    const double dx = physical.x() - pad.at("x").get<double>();
    const double dy = physical.y() - pad.at("y").get<double>();
    const double distance = std::hypot(dx, dy);
    const double radius = std::max(0.9, pad.value("diameter", 1.0) / 2 + 0.45);
    if (distance <= radius && distance < best) {
      hit = &pad;
      best = distance;
    }
  }
  if (sourcePad_.empty()) {
    if (!hit) {
      setMessage("Start on a copper pad.", true);
      return;
    }
    sourcePad_ = hit->at("name").get<std::string>();
    net_ = hit->at("net").get<std::string>();
    shoveCandidate_ = nullptr;
    points_ = Json::array({{hit->at("x"), hit->at("y")}});
    setMessage(QString("Source %1 · net %2 · add bends or click a same-net target.")
                 .arg(QString::fromStdString(sourcePad_), QString::fromStdString(net_)));
    drawDraft();
    return;
  }
  if (hit) {
    const std::string targetNet = hit->at("net").get<std::string>();
    if (targetNet != net_) {
      setMessage(QString("Target %1 belongs to net %2, expected %3.")
                   .arg(QString::fromStdString(hit->at("name").get<std::string>()),
                        QString::fromStdString(targetNet), QString::fromStdString(net_)),
                 true);
      return;
    }
    if (hit->at("name").get<std::string>() == sourcePad_) {
      setMessage("Choose another pad on the same net.", true);
      return;
    }
    finishRoute(*hit);
    return;
  }
  const Json point = Json::array({physical.x(), physical.y()});
  if (points_.empty() || points_.back() != point) points_.push_back(point);
  shoveCandidate_ = nullptr;
  if (shoveTimer_) shoveTimer_->stop();
  setMessage(QString("Bend added · %1 waypoints. Click target pad to finish.").arg(points_.size()));
  drawDraft();
}

void RouteControls::finishRoute(const Json& destination)
{
  if (shoveTimer_) shoveTimer_->stop();
  points_.push_back(Json::array({destination.at("x"), destination.at("y")}));
  if (traceId_.empty()) allocateTraceId();
  shoveCandidate_ = nullptr;
  active_ = false;
  routeButton_->setEnabled(true);
  previewButton_->setEnabled(true);
  cancelButton_->setEnabled(true);
  setMessage(QString("Route from %1 to %2 · inspect and preview.")
               .arg(QString::fromStdString(sourcePad_),
                    QString::fromStdString(destination.at("name").get<std::string>())));
  drawDraft();
}

void RouteControls::allocateTraceId()
{
  std::set<std::string> occupied;
  for (const auto *kind : {"traces", "vias"})
    for (const auto& item : state_.at("design").at("board").value(kind, Json::array()))
      occupied.insert(item.at("id").get<std::string>());
  for (std::size_t i = 0;; ++i) {
    traceId_ = "route_" + std::to_string(revision_) + "_" + std::to_string(i);
    if (!occupied.contains(traceId_) && !occupied.contains(traceId_ + "_layer") &&
        !occupied.contains(traceId_ + "_via"))
      break;
  }
}

void RouteControls::scheduleShove(const QPointF& scenePoint)
{
  pendingCursor_ = scenePoint;
  shoveCandidate_ = nullptr;
  drawDraft(scenePoint);
  setMessage("Shove candidate pending · checking the latest cursor position.");
  if (!shoveTimer_->isActive()) shoveTimer_->start();
}

void RouteControls::updateShoveCandidate()
{
  if (!active_ || conflict_ || !shoveEnabled_->isChecked() || points_.empty()) return;
  const double height = board_.at("height").get<double>();
  const QPointF physical((pendingCursor_.x() - sceneLeft) / sceneScale,
                         height - (pendingCursor_.y() - sceneTop) / sceneScale);
  Json candidatePoints = points_;
  const Json tail = Json::array({physical.x(), physical.y()});
  if (candidatePoints.back() != tail) candidatePoints.push_back(tail);
  if (candidatePoints.size() < 2) return;
  if (traceId_.empty()) allocateTraceId();
  try {
    shoveCandidate_ = eda::shove(Json{{"action", "preview"},
                                      {"project", state_.at("project")},
                                      {"expectedRevision", revision_},
                                      {"id", traceId_},
                                      {"net", net_},
                                      {"width", width_->value()},
                                      {"layer", layer_->currentData().toInt()},
                                      {"points", candidatePoints},
                                      {"mode", "45"},
                                      {"grid", 0.5},
                                      {"maxPush", maxPush_->value()}});
    const auto moved = shoveCandidate_.value("pushed", Json::array()).size();
    setMessage(moved == 0 ? "Shove preview · no tracks needed moving."
                          : QString("Shove preview · %1 track(s) displaced · max %2 mm.")
                              .arg(moved)
                              .arg(maxPush_->value(), 0, 'g', 3));
  } catch (const std::exception& error) {
    shoveCandidate_ = nullptr;
    setMessage(QString("Shove blocked: %1").arg(QString::fromUtf8(error.what())), true);
  }
  drawDraft(pendingCursor_);
}

void RouteControls::previewRoute()
{
  if (points_.size() < 2 || conflict_) return;
  try {
    const int fromLayer = layer_->currentData().toInt();
    Json route;
    if (viaEnabled_->isChecked()) {
      const int toLayer = viaLayer_->currentData().toInt();
      if (toLayer == fromLayer || points_.size() < 3)
        throw std::invalid_argument("A via needs a different target layer and at least one bend");
      route = eda::layerchange(Json{{"action", "preview"},
                                    {"project", state_.at("project")},
                                    {"expectedRevision", revision_},
                                    {"id", traceId_},
                                    {"net", net_},
                                    {"width", width_->value()},
                                    {"layer", fromLayer},
                                    {"toLayer", toLayer},
                                    {"kind", viaKind_->currentData().toString().toStdString()},
                                    {"viaIndex", 1},
                                    {"points", points_},
                                    {"diameter", 0.8},
                                    {"drill", 0.35}});
    } else if (shoveEnabled_->isChecked()) {
      route = eda::shove(Json{{"action", "preview"},
                              {"project", state_.at("project")},
                              {"expectedRevision", revision_},
                              {"id", traceId_},
                              {"net", net_},
                              {"width", width_->value()},
                              {"layer", fromLayer},
                              {"mode", "45"},
                              {"grid", 0.5},
                              {"maxPush", maxPush_->value()},
                              {"points", points_}});
    } else {
      route = eda::routing(Json{{"action", "preview"},
                                {"project", state_.at("project")},
                                {"expectedRevision", revision_},
                                {"id", traceId_},
                                {"net", net_},
                                {"width", width_->value()},
                                {"layer", fromLayer},
                                {"mode", "45"},
                                {"grid", 0.5},
                                {"points", points_}});
    }
    changes_ = route.at("changes");
    if (shoveEnabled_->isChecked()) shoveCandidate_ = route;
    preview_ = live::execute(
      root_, Json{{"action", "preview"}, {"expectedRevision", revision_}, {"changes", changes_}});
    ready_ = preview_.value("valid", false);
    applyButton_->setEnabled(ready_ && !conflict_);
    if (!ready_) {
      QString errors;
      const Json& report = preview_.at("report");
      const Json drc = report.value("drc", Json::object());
      const Json violations = drc.value("violations", report.value("violations", Json::array()));
      for (const auto& violation : violations) {
        if (!errors.isEmpty()) errors += " · ";
        QString description = idText(violation, "message");
        if (description.isEmpty()) description = idText(violation, "type");
        if (description.isEmpty()) description = "Design rule violation";
        if (violation.contains("a") && violation.contains("b") && violation.at("a").is_string() &&
            violation.at("b").is_string()) {
          description += QString(" (%1 / %2)").arg(idText(violation, "a"), idText(violation, "b"));
        } else if (violation.contains("net") && violation.at("net").is_string()) {
          description += QString(" (%1)").arg(idText(violation, "net"));
        }
        errors += description;
        if (errors.size() > 110) {
          errors.truncate(110);
          errors += "…";
          break;
        }
      }
      setMessage(errors.isEmpty() ? "DRC rejected this route." : QString("DRC: %1").arg(errors), true);
    } else {
      auto layers = QString("L%1").arg(fromLayer);
      if (viaEnabled_->isChecked()) layers += QString(" → L%1").arg(viaLayer_->currentData().toInt());
      const auto moved = route.value("pushed", Json::array()).size();
      const auto extra = moved > 0 ? QString(" · %1 tracks displaced").arg(moved) : QString{};
      setMessage(
        QString("Preview passed · %1 routed points · %2%3.").arg(points_.size()).arg(layers, extra));
      if (route.contains("trace")) points_ = route.at("trace").at("points");
    }
    drawDraft();
  } catch (const std::exception& error) {
    ready_ = false;
    applyButton_->setEnabled(false);
    setMessage(QString("Route preview failed: %1").arg(QString::fromUtf8(error.what())), true);
  }
}

void RouteControls::applyRoute()
{
  if (!ready_ || conflict_) return;
  try {
    const Json applied = live::execute(
      root_, Json{{"action", "apply"}, {"expectedRevision", revision_}, {"changes", changes_}});
    syncState(applied);
    cancelRoute();
    setMessage(QString("Route published at revision %1.").arg(revision_));
  } catch (const std::exception& error) {
    ready_ = false;
    applyButton_->setEnabled(false);
    conflict_ = true;
    setMessage(QString("Route apply stopped: %1").arg(QString::fromUtf8(error.what())), true);
  }
}

void RouteControls::drawDraft(std::optional<QPointF> hover)
{
  if (!boardView_ || !boardView_->scene()) return;
  auto *scene = boardView_->scene();
  for (auto const *item : scene->items())
    if (item->data(0).toString() == "route-draft" || item->data(0).toString() == "shove-draft")
      delete item;
  if (points_.empty() || (points_.size() < 2 && !hover)) return;
  const auto scenePoint = [&](const Json& point) {
    return QPointF(
      sceneLeft + point.at(0).get<double>() * sceneScale,
      sceneTop + (board_.at("height").get<double>() - point.at(1).get<double>()) * sceneScale);
  };
  Json visiblePoints = points_;
  if (shoveCandidate_.is_object() && shoveCandidate_.contains("trace"))
    visiblePoints = shoveCandidate_.at("trace").at("points");
  QPainterPath path;
  path.moveTo(scenePoint(visiblePoints.at(0)));
  for (std::size_t index = 1; index < visiblePoints.size(); ++index)
    path.lineTo(scenePoint(visiblePoints.at(index)));
  if (hover && !shoveCandidate_.is_object()) path.lineTo(hover.value());
  auto *item =
    scene->addPath(path, QPen(QColor(177, 65, 45), std::clamp(width_->value() * sceneScale, 2.0, 6.0),
                              Qt::DashLine, Qt::RoundCap, Qt::RoundJoin));
  item->setZValue(12);
  item->setData(0, shoveEnabled_->isChecked() ? "shove-draft" : "route-draft");
  if (shoveCandidate_.is_object()) {
    const auto drawTrace = [&](const Json& trace, QColor ink, Qt::PenStyle style, const QString& tag) {
      const auto& tracePoints = trace.at("points");
      if (!tracePoints.is_array() || tracePoints.size() < 2) return;
      QPainterPath tracePath;
      tracePath.moveTo(scenePoint(tracePoints.at(0)));
      for (std::size_t i = 1; i < tracePoints.size(); ++i)
        tracePath.lineTo(scenePoint(tracePoints.at(i)));
      auto *overlay =
        scene->addPath(tracePath, QPen(ink, std::clamp(trace.value("width", 0.5) * sceneScale, 2.0, 7.0),
                                       style, Qt::RoundCap, Qt::RoundJoin));
      overlay->setZValue(13);
      overlay->setData(0, tag);
    };
    for (const auto& change : shoveCandidate_.value("changes", Json::array())) {
      if (change.value("collection", std::string{}) != "traces" ||
          change.value("id", std::string{}) == traceId_ || !change.contains("after"))
        continue;
      const auto id = change.at("id").get<std::string>();
      for (const auto& original : board_.value("traces", Json::array()))
        if (original.value("id", std::string{}) == id) {
          drawTrace(original, QColor(105, 115, 129, 130), Qt::DashLine, "shove-draft");
          break;
        }
      drawTrace(change.at("after"), QColor("#a653c9"), Qt::SolidLine, "shove-draft");
    }
  }
  if (viaEnabled_->isChecked() && points_.size() > 2) {
    const auto at = scenePoint(points_.at(1));
    auto *via = scene->addEllipse(at.x() - 7, at.y() - 7, 14, 14, QPen(QColor("#8b5623"), 2),
                                  QBrush(QColor("#efbc62")));
    via->setZValue(13);
    via->setData(0, "route-draft");
    auto *label = scene->addSimpleText("VIA");
    label->setBrush(QColor("#76502c"));
    label->setPos(at.x() + 8, at.y() - 10);
    label->setZValue(13);
    label->setData(0, "route-draft");
  }
}

void RouteControls::setMessage(const QString& message, bool error)
{
  status_->setText(message);
  statusError_ = error;
  recolorStatus();
}

void RouteControls::recolorStatus()
{
  if (!status_) return;
  if (!statusError_) {
    status_->setPalette(QPalette());
    return;
  }
  QPalette colors = palette();
  colors.setColor(QPalette::WindowText, colors.color(QPalette::Window).lightness() < 128
                                          ? QColor("#ffb4a6")
                                          : QColor("#963c2c"));
  status_->setPalette(colors);
}

}  // namespace scadagent::qt
