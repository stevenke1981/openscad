#pragma once

#include "agent.h"

#include <QPointF>
#include <QWidget>

#include <filesystem>
#include <optional>
#include <string>

class QComboBox;
class QDoubleSpinBox;
class QCheckBox;
class QGraphicsView;
class QLabel;
class QPushButton;
class QEvent;
class QTimer;

namespace scadagent::qt {

class RouteControls final : public QWidget
{
public:
  RouteControls(std::filesystem::path root, QGraphicsView *boardView, QWidget *parent = nullptr);

  void syncState(Json state);
  std::optional<QPointF> padScenePoint(const std::string& name) const;
  QPointF scenePointForPhysical(double x, double y) const;

  bool eventFilter(QObject *watched, QEvent *event) override;

protected:
  void changeEvent(QEvent *event) override;

private:
  void startRoute();
  void cancelRoute();
  void acceptBoardClick(const QPointF& scenePoint);
  void finishRoute(const Json& destination);
  void scheduleShove(const QPointF& scenePoint);
  void updateShoveCandidate();
  void allocateTraceId();
  void previewRoute();
  void applyRoute();
  void drawDraft(std::optional<QPointF> hover = std::nullopt);
  void setMessage(const QString& message, bool error = false);
  void recolorStatus();

  std::filesystem::path root_;
  QGraphicsView *boardView_ = nullptr;
  Json state_;
  Json board_;
  Json points_ = Json::array();
  Json changes_ = Json::array();
  Json preview_;
  Json shoveCandidate_;
  std::string sourcePad_;
  std::string net_;
  std::string traceId_;
  std::size_t revision_ = 0;
  bool active_ = false;
  bool ready_ = false;
  bool conflict_ = false;
  bool stateReady_ = false;
  bool statusError_ = false;
  QPointF pendingCursor_;
  QDoubleSpinBox *width_ = nullptr;
  QComboBox *layer_ = nullptr;
  QComboBox *viaLayer_ = nullptr;
  QComboBox *viaKind_ = nullptr;
  QCheckBox *viaEnabled_ = nullptr;
  QCheckBox *shoveEnabled_ = nullptr;
  QDoubleSpinBox *maxPush_ = nullptr;
  QTimer *shoveTimer_ = nullptr;
  QPushButton *routeButton_ = nullptr;
  QPushButton *previewButton_ = nullptr;
  QPushButton *applyButton_ = nullptr;
  QPushButton *cancelButton_ = nullptr;
  QLabel *status_ = nullptr;
};

}  // namespace scadagent::qt
