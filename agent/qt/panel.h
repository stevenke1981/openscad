#pragma once

#include "agent.h"
#include "route_controls.h"

#include <QWidget>

#include <filesystem>

class QComboBox;
class QDoubleValidator;
class QColor;
class QGraphicsScene;
class QGraphicsView;
class QLabel;
class QLineEdit;
class QPushButton;
class QTimer;

namespace scadagent::qt {

// Draws the "board" of eda::routing's view: bodies, traces, pads, holes and vias.
void paintBoard(QGraphicsScene& scene, const Json& board);

class Panel final : public QWidget
{
public:
  explicit Panel(std::filesystem::path root, QWidget *parent = nullptr);

  std::size_t currentRevision() const;
  bool hasConflict() const;
  void refreshNow();

private:
  void buildUi();
  void acceptState(Json state, bool discardPending = true, bool preserveDraft = false);
  void refreshSelection();
  std::string customValue(const Json& part) const;
  void editPreview();
  void applyPreview();
  void runHistoryAction(const std::string& action);
  void pollState();
  void setStatus(const QString& text, const QColor& color, bool conflict = false);
  void drawSchematic();
  void drawSchematicFrom(const Json& state);
  void drawBoard();
  void drawBoardFrom(const Json& state);

  std::filesystem::path root_;
  Json state_;
  Json previewState_;
  Json pendingChanges_ = Json::array();
  std::size_t revision_ = 0;
  std::size_t previewRevision_ = 0;
  bool previewReady_ = false;
  bool conflict_ = false;
  bool draftDirty_ = false;

  QComboBox *componentSelector_ = nullptr;
  QLineEdit *nameEdit_ = nullptr;
  QLineEdit *valueEdit_ = nullptr;
  QDoubleValidator *valueValidator_ = nullptr;
  QPushButton *previewButton_ = nullptr;
  QPushButton *applyButton_ = nullptr;
  QPushButton *undoButton_ = nullptr;
  QPushButton *redoButton_ = nullptr;
  QLabel *liveStatus_ = nullptr;
  QLabel *revisionStatus_ = nullptr;
  QLabel *reportStatus_ = nullptr;
  QGraphicsScene *schematicScene_ = nullptr;
  QGraphicsScene *boardScene_ = nullptr;
  QGraphicsView *schematicView_ = nullptr;
  QGraphicsView *boardView_ = nullptr;
  RouteControls *routeControls_ = nullptr;
  QTimer *pollTimer_ = nullptr;
};

}  // namespace scadagent::qt
