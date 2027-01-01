#include "agent.h"
#include <QtCore/qnamespace.h>
#include <QtCore/qtypes.h>
#include <array>
#include <cstddef>
#include <filesystem>
#include <utility>
#include <exception>
#include "panel.h"

#include "component_editor.h"
#include "editor/editor.h"
#include "electrical/library.h"
#include "footprints/footprints.h"
#include "live/live.h"
#include "pads/pads.h"
#include "qt/route_controls.h"
#include "routing/routing.h"
#include "waves.h"
#include "workbench.h"

#include <QBrush>
#include <QComboBox>
#include <QDoubleValidator>
#include <QFont>
#include <QFrame>
#include <QGraphicsEllipseItem>
#include <QGraphicsLineItem>
#include <QGraphicsPathItem>
#include <QGraphicsRectItem>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QGraphicsView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QPainter>
#include <QPainterPath>
#include <QPainterPathStroker>
#include <QPen>
#include <QPushButton>
#include <QSignalBlocker>
#include <QResizeEvent>
#include <optional>
#include <QSplitter>
#include <QTabWidget>
#include <QTimer>
#include <QTransform>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <map>
#include <stdexcept>
#include <string>

namespace scadagent::qt {
namespace {

QColor color(const char *value)
{
  return {QString::fromLatin1(value)};
}

void inkFor(QLabel *label, const char *hex)
{
  QPalette ink = label->palette();
  ink.setColor(QPalette::WindowText, color(hex));
  label->setPalette(ink);
}

class Canvas final : public QGraphicsView
{
public:
  Canvas(QGraphicsScene *scene, QWidget *parent) : QGraphicsView(scene, parent)
  {
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(scene, &QGraphicsScene::sceneRectChanged, this, [this] { fit(); });
  }
  void fit()
  {
    if (scene() && !scene()->sceneRect().isEmpty()) fitInView(scene()->sceneRect(), Qt::KeepAspectRatio);
  }

protected:
  void resizeEvent(QResizeEvent *event) override
  {
    QGraphicsView::resizeEvent(event);
    fit();
  }
};
QGraphicsSimpleTextItem *addText(QGraphicsScene *scene, double x, double y, const QString& text,
                                 int size, QColor ink, bool bold = false)
{
  auto *item =
    scene->addSimpleText(text, QFont("Segoe UI", size, bold ? QFont::DemiBold : QFont::Normal));
  item->setBrush(ink);
  item->setPos(x, y);
  return item;
}

void addLine(QGraphicsScene *scene, double x1, double y1, double x2, double y2,
             QColor ink = color("#628179"), double width = 2.0)
{
  QPen const pen(ink, width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  scene->addLine(x1, y1, x2, y2, pen);
}

void addNode(QGraphicsScene *scene, double x, double y, QColor ink)
{
  scene->addEllipse(x - 4, y - 4, 8, 8, QPen(ink, 1), QBrush(ink));
}

void paintSymbol(QGraphicsScene *scene, const Json& component, double cx, double cy)
{
  const std::string type = component.value("type", std::string("R"));
  const QColor ink = color("#17364a");
  if (type == "R") {
    QPainterPath path;
    path.moveTo(cx - 44, cy);
    path.lineTo(cx - 34, cy);
    path.lineTo(cx - 26, cy - 12);
    path.lineTo(cx - 14, cy + 12);
    path.lineTo(cx - 2, cy - 12);
    path.lineTo(cx + 10, cy + 12);
    path.lineTo(cx + 22, cy - 12);
    path.lineTo(cx + 34, cy);
    path.lineTo(cx + 44, cy);
    auto *symbol = scene->addPath(path, QPen(ink, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    symbol->setZValue(2);
  } else if (type == "C") {
    addLine(scene, cx - 44, cy, cx - 8, cy, ink, 3);
    addLine(scene, cx - 8, cy - 18, cx - 8, cy + 18, ink, 4);
    addLine(scene, cx + 8, cy - 18, cx + 8, cy + 18, ink, 4);
    addLine(scene, cx + 8, cy, cx + 44, cy, ink, 3);
  } else if (type == "V" || type == "I") {
    addLine(scene, cx - 44, cy, cx - 22, cy, ink, 3);
    addLine(scene, cx + 22, cy, cx + 44, cy, ink, 3);
    scene->addEllipse(cx - 22, cy - 22, 44, 44, QPen(ink, 3), QBrush(color("#f6fbfb")));
    addText(scene, cx - 7, cy - 11, type == "V" ? "+" : "↗", 15, ink, true);
  } else if (type == "L") {
    addLine(scene, cx - 44, cy, cx - 34, cy, ink, 3);
    QPainterPath coil;
    coil.moveTo(cx - 34, cy);
    for (int i = 0; i < 4; ++i) coil.arcTo(cx - 34 + i * 17, cy - 17, 34, 34, 180, -180);
    scene->addPath(coil, QPen(ink, 3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    addLine(scene, cx + 34, cy, cx + 44, cy, ink, 3);
  } else {
    scene->addRect(cx - 30, cy - 22, 60, 44, QPen(ink, 3), QBrush(color("#f6fbfb")));
    addText(scene, cx - 7, cy - 12, QString::fromStdString(type), 14, ink, true);
  }
}

// Wire ends of a custom component in scene coordinates.
std::map<std::string, QPointF> customPins(const Json& symbol, const std::string& id, double cx,
                                          double cy, double scale)
{
  std::map<std::string, QPointF> result;
  for (const auto& pin : symbol.at("pins"))
    result.emplace(
      "pin:" + id + "." + pin.at("number").get<std::string>(),
      QPointF(cx + pin.at("x").get<double>() * scale, cy + pin.at("y").get<double>() * scale));
  return result;
}

void paintCustom(QGraphicsScene *scene, const Json& symbol, double cx, double cy, double scale)
{
  const QColor ink = color("#17364a");
  const QPen pen(ink, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
  const auto at = [&](double x, double y) { return QPointF(cx + x * scale, cy + y * scale); };
  for (const auto& stroke : symbol.at("strokes")) {
    QPainterPath path;
    for (std::size_t i = 0; i < stroke.size(); ++i) {
      const auto point = at(stroke[i][0].get<double>(), stroke[i][1].get<double>());
      if (i == 0) path.moveTo(point);
      else path.lineTo(point);
    }
    scene->addPath(path, pen)->setZValue(2);
  }
  for (const auto& pin : symbol.at("pins")) {
    const auto tip = at(pin.at("x").get<double>(), pin.at("y").get<double>()),
               body = at(pin.at("bodyX").get<double>(), pin.at("bodyY").get<double>());
    scene->addLine(QLineF(tip, body), pen);
    addNode(scene, tip.x(), tip.y(), color("#288b79"));
    auto label = QString::fromStdString(pin.at("name").get<std::string>());
    if (label.isEmpty() || label == "~")
      label = QString::fromStdString(pin.at("number").get<std::string>());
    auto *text = addText(scene, 0, 0, label, 8, color("#526b78"));
    const auto box = text->boundingRect();
    // Inside the body, next to the end of the pin.
    if (body.x() != tip.x())
      text->setPos(body.x() > tip.x() ? body.x() + 3 : body.x() - 3 - box.width(),
                   body.y() - box.height() / 2);
    else
      text->setPos(body.x() - box.width() / 2,
                   body.y() > tip.y() ? body.y() + 2 : body.y() - 2 - box.height());
    text->setZValue(3);
  }
}

// A line or an outline widened to `width` with round ends and corners, in scene units.
QPainterPath widened(const QPainterPath& path, double width)
{
  QPainterPathStroker stroker;
  stroker.setWidth(width);
  stroker.setCapStyle(Qt::RoundCap);
  stroker.setJoinStyle(Qt::RoundJoin);
  return stroker.createStroke(path);
}

// Board millimetres, Y up, to the scene.
struct BoardMap {
  double left = 0, top = 0, height = 0, scale = 1;
  QPointF operator()(const Point& p) const
  {
    return {left + p[0] * scale, top + (height - p[1]) * scale};
  }
};

// Copper of a pad in the scene. A pad with shapes is the union of widened convex polygons.
QPainterPath padPath(const pads::Outline& shape, const BoardMap& toScene)
{
  if (shape.shapes.empty()) {
    const double width = shape.width * toScene.scale, height = shape.height * toScene.scale,
                 corner = shape.corner * toScene.scale;
    QPainterPath path;
    path.addRoundedRect(QRectF(-width / 2, -height / 2, width, height), corner, corner);
    const QPointF center = toScene(shape.center);
    return QTransform().rotate(-shape.rotation).map(path).translated(center.x(), center.y());
  }
  QPainterPath copper;
  for (const auto& item : pads::shapes(shape)) {
    const double radius = item.radius * toScene.scale;
    QPainterPath part;
    if (item.points.size() == 1) {
      part.addEllipse(toScene(item.points.front()), radius, radius);
    } else {
      part.moveTo(toScene(item.points.front()));
      for (const auto& point : item.points) part.lineTo(toScene(point));
      if (item.points.size() > 2) part.closeSubpath();
      const auto edge = radius > 0 ? widened(part, 2 * radius) : QPainterPath();
      // A line has no area of its own.
      part = item.points.size() > 2 ? part.united(edge) : edge;
    }
    copper = copper.united(part);
  }
  return copper;
}

// A slot as a stadium: the centres of its round ends widened by its width.
QPainterPath slotPath(const pads::Hole& hole, const BoardMap& toScene)
{
  const auto axis = hole.axis();
  QPainterPath line(toScene(axis.first));
  line.lineTo(toScene(axis.second));
  return widened(line, hole.diameter * toScene.scale);
}

QPen tracePen(const std::string& net, double width)
{
  static const std::array<QColor, 8> colors{color("#36b49f"), color("#eba655"), color("#6d93eb"),
                                            color("#b582dc"), color("#e27174"), color("#79ad65"),
                                            color("#d8ca62"), color("#4eabbc")};
  std::size_t hash = 0;
  for (const unsigned char character : net) hash = hash * 33U + character;
  return {colors[hash % colors.size()], width, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin};
}

}  // namespace

Panel::Panel(std::filesystem::path root, QWidget *parent) : QWidget(parent), root_(std::move(root))
{
  if (!std::filesystem::is_directory(root_)) {
    throw std::invalid_argument("--root must name an existing directory");
  }
  buildUi();
  refreshNow();
  pollTimer_ = new QTimer(this);
  pollTimer_->setInterval(300);
  connect(pollTimer_, &QTimer::timeout, this, [this] { pollState(); });
  pollTimer_->start();
}

void Panel::buildUi()
{
  setObjectName("edaPanel");
  setMinimumSize(900, 620);
  setFont(QFont("Segoe UI", 10));
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(20, 16, 20, 16);
  outer->setSpacing(14);

  auto *top = new QWidget(this);
  top->setObjectName("studioHeader");
  top->setAutoFillBackground(true);
  QPalette topPalette = top->palette();
  topPalette.setColor(QPalette::Window, color("#17334a"));
  top->setPalette(topPalette);
  auto *topLayout = new QHBoxLayout(top);
  topLayout->setContentsMargins(18, 12, 18, 12);
  auto *heading = new QVBoxLayout;
  auto *kicker = new QLabel("OPENSCAD  /  EDA LIVE WORKSPACE", top);
  kicker->setFont(QFont("Segoe UI", 9, QFont::DemiBold));
  inkFor(kicker, "#86ded0");
  auto *title = new QLabel("Circuit Studio", top);
  title->setObjectName("studioTitle");
  title->setFont(QFont("Segoe UI", 21, QFont::DemiBold));
  inkFor(title, "#f1f7fb");
  heading->addWidget(kicker);
  heading->addWidget(title);
  topLayout->addLayout(heading, 1);
  liveStatus_ = new QLabel("Connecting to live workspace…", top);
  liveStatus_->setObjectName("liveStatus");
  liveStatus_->setAlignment(Qt::AlignCenter);
  liveStatus_->setMinimumWidth(210);
  liveStatus_->setMargin(8);
  liveStatus_->setFont(QFont("Segoe UI", 9, QFont::DemiBold));
  liveStatus_->setWordWrap(true);
  topLayout->addWidget(liveStatus_, 0, Qt::AlignVCenter);
  revisionStatus_ = new QLabel("Revision —", top);
  revisionStatus_->setObjectName("revisionStatus");
  revisionStatus_->setFont(QFont("Consolas", 9));
  inkFor(revisionStatus_, "#c2d0dc");
  topLayout->addWidget(revisionStatus_);
  outer->addWidget(top);

  auto *body = new QSplitter(Qt::Horizontal, this);
  body->setObjectName("workspaceSplitter");
  body->setChildrenCollapsible(false);
  auto *inspector = new QFrame(body);
  inspector->setObjectName("componentInspector");
  inspector->setFrameShape(QFrame::StyledPanel);
  inspector->setMinimumWidth(238);
  inspector->setMaximumWidth(340);
  auto *inspectorLayout = new QVBoxLayout(inspector);
  inspectorLayout->setContentsMargins(16, 16, 16, 16);
  inspectorLayout->setSpacing(12);
  auto *inspectKicker = new QLabel("COMPONENT EDITOR", inspector);
  inspectKicker->setFont(QFont("Segoe UI", 11, QFont::DemiBold));
  inspectorLayout->addWidget(inspectKicker);
  auto *selectLabel = new QLabel("Selected component", inspector);
  inspectorLayout->addWidget(selectLabel);
  componentSelector_ = new QComboBox(inspector);
  componentSelector_->setObjectName("componentSelector");
  componentSelector_->setMinimumHeight(34);
  inspectorLayout->addWidget(componentSelector_);
  auto *nameLabel = new QLabel("Reference", inspector);
  inspectorLayout->addWidget(nameLabel);
  nameEdit_ = new QLineEdit(inspector);
  nameEdit_->setObjectName("componentName");
  nameEdit_->setPlaceholderText("R1");
  inspectorLayout->addWidget(nameEdit_);
  auto *valueLabel = new QLabel("Value", inspector);
  inspectorLayout->addWidget(valueLabel);
  valueEdit_ = new QLineEdit(inspector);
  valueEdit_->setObjectName("componentValue");
  valueEdit_->setPlaceholderText("1000");
  valueValidator_ = new QDoubleValidator(-1e12, 1e12, 9, valueEdit_);
  valueValidator_->setNotation(QDoubleValidator::ScientificNotation);
  valueEdit_->setValidator(valueValidator_);
  inspectorLayout->addWidget(valueEdit_);

  auto *divider = new QFrame(inspector);
  divider->setFrameShape(QFrame::HLine);
  divider->setFrameShadow(QFrame::Sunken);
  inspectorLayout->addWidget(divider);
  reportStatus_ = new QLabel("Loading circuit checks…", inspector);
  reportStatus_->setObjectName("reportStatus");
  reportStatus_->setWordWrap(true);
  inspectorLayout->addWidget(reportStatus_);
  auto *fieldHint =
    new QLabel("Preview checks circuit and board rules. Apply publishes valid edits.", inspector);
  fieldHint->setWordWrap(true);
  inspectorLayout->addWidget(fieldHint);
  inspectorLayout->addStretch(1);
  auto *refreshButton = new QPushButton("Refresh live state", inspector);
  refreshButton->setObjectName("refreshButton");
  inspectorLayout->addWidget(refreshButton);
  auto *historyRow = new QHBoxLayout;
  undoButton_ = new QPushButton("Undo", inspector);
  undoButton_->setObjectName("undoButton");
  redoButton_ = new QPushButton("Redo", inspector);
  redoButton_->setObjectName("redoButton");
  historyRow->addWidget(undoButton_);
  historyRow->addWidget(redoButton_);
  inspectorLayout->addLayout(historyRow);
  auto *actions = new QHBoxLayout;
  previewButton_ = new QPushButton("Preview", inspector);
  previewButton_->setObjectName("previewButton");
  applyButton_ = new QPushButton("Apply", inspector);
  applyButton_->setObjectName("applyButton");
  applyButton_->setEnabled(false);
  actions->addWidget(previewButton_);
  actions->addWidget(applyButton_);
  inspectorLayout->addLayout(actions);

  auto *viewFrame = new QFrame(body);
  viewFrame->setObjectName("designPanel");
  viewFrame->setFrameShape(QFrame::StyledPanel);
  auto *viewLayout = new QVBoxLayout(viewFrame);
  viewLayout->setContentsMargins(8, 8, 8, 8);
  auto *tabs = new QTabWidget(viewFrame);
  tabs->setObjectName("designTabs");
  schematicScene_ = new QGraphicsScene(this);
  schematicScene_->setObjectName("schematicScene");
  boardScene_ = new QGraphicsScene(this);
  boardScene_->setObjectName("boardScene");
  schematicView_ = new Canvas(schematicScene_, tabs);
  schematicView_->setObjectName("schematicView");
  schematicView_->setRenderHint(QPainter::Antialiasing);
  schematicView_->setDragMode(QGraphicsView::ScrollHandDrag);
  schematicView_->setViewportUpdateMode(QGraphicsView::BoundingRectViewportUpdate);
  boardView_ = new Canvas(boardScene_, tabs);
  boardView_->setObjectName("boardView");
  boardView_->setRenderHint(QPainter::Antialiasing);
  boardView_->setDragMode(QGraphicsView::ScrollHandDrag);
  boardView_->setViewportUpdateMode(QGraphicsView::BoundingRectViewportUpdate);
  auto *boardTab = new QWidget(tabs);
  boardTab->setObjectName("boardTab");
  auto *boardLayout = new QVBoxLayout(boardTab);
  boardLayout->setContentsMargins(4, 4, 4, 4);
  boardLayout->setSpacing(4);
  routeControls_ = new RouteControls(root_, boardView_, boardTab);
  boardLayout->addWidget(routeControls_);
  boardLayout->addWidget(boardView_, 1);
  tabs->addTab(schematicView_, "Schematic");
  tabs->addTab(boardTab, "Board layout");
  tabs->addTab(makeWaves(root_, tabs), "Waves");
  tabs->addTab(makeWorkbench(root_, tabs), "Engineering");
  tabs->addTab(makeComponentEditor(root_, tabs), "Component");
  viewLayout->addWidget(tabs);
  body->addWidget(inspector);
  body->addWidget(viewFrame);
  body->setStretchFactor(0, 0);
  body->setStretchFactor(1, 1);
  body->setSizes({270, 940});
  outer->addWidget(body, 1);
  for (auto *b : inspector->findChildren<QPushButton *>()) b->setMinimumHeight(30);
  applyButton_->setDefault(true);
  for (auto *field : {nameEdit_, valueEdit_}) field->setMinimumHeight(28);

  connect(componentSelector_, &QComboBox::currentIndexChanged, this, [this](int) {
    if (previewReady_) {
      previewReady_ = false;
      applyButton_->setEnabled(false);
      drawSchematic();
      drawBoard();
      setStatus("Selection changed · preview again", color("#176f62"));
    }
    refreshSelection();
  });
  const auto markEdit = [this] {
    draftDirty_ = true;
    if (previewReady_) {
      previewReady_ = false;
      applyButton_->setEnabled(false);
      setStatus("Edit changed · preview again before apply", color("#99702c"));
    }
  };
  connect(nameEdit_, &QLineEdit::textChanged, this, [markEdit](const QString&) { markEdit(); });
  connect(valueEdit_, &QLineEdit::textChanged, this, [markEdit](const QString&) { markEdit(); });
  connect(previewButton_, &QPushButton::clicked, this, [this] { editPreview(); });
  connect(applyButton_, &QPushButton::clicked, this, [this] { applyPreview(); });
  connect(undoButton_, &QPushButton::clicked, this, [this] { runHistoryAction("undo"); });
  connect(redoButton_, &QPushButton::clicked, this, [this] { runHistoryAction("redo"); });
  connect(refreshButton, &QPushButton::clicked, this, [this] { refreshNow(); });
}

std::size_t Panel::currentRevision() const
{
  return revision_;
}
bool Panel::hasConflict() const
{
  return conflict_;
}

void Panel::setStatus(const QString& text, const QColor& ink, bool conflict)
{
  liveStatus_->setText(text);
  QPalette palette = liveStatus_->palette();
  palette.setColor(QPalette::WindowText, ink);
  palette.setColor(QPalette::Window, conflict ? color("#fff0e9") : color("#e8f4f1"));
  liveStatus_->setAutoFillBackground(true);
  liveStatus_->setPalette(palette);
  conflict_ = conflict;
}

void Panel::acceptState(Json state, bool discardPending, bool preserveDraft)
{
  state_ = std::move(state);
  revision_ = state_.value("revision", state_.value("project", Json::object()).value("revision", 0uz));
  revisionStatus_->setText(QString("Revision %1").arg(static_cast<qulonglong>(revision_)));
  const bool valid = state_.value("valid", false);
  const auto& violations = state_.at("report").value("violations", Json::array());
  reportStatus_->setText(
    valid ? QString("All checks pass · %1 components · %2 nets")
              .arg(state_.at("report").value("summary", Json::object()).value("parts", 0))
              .arg(state_.at("report").value("summary", Json::object()).value("nets", 0))
          : QString("%1 validation findings").arg(violations.size()));
  if (discardPending) {
    pendingChanges_ = Json::array();
    previewReady_ = false;
    conflict_ = false;
    applyButton_->setEnabled(false);
  }
  int applied = 0, undone = 0;
  for (const auto& e : state_.at("project").at("events")) {
    if (e.at("action") == "apply") {
      ++applied;
      undone = 0;
    } else if (e.at("action") == "undo") {
      --applied;
      ++undone;
    } else {
      ++applied;
      --undone;
    }
  }
  undoButton_->setEnabled(applied > 0);
  redoButton_->setEnabled(undone > 0);
  setStatus(valid ? "Live workspace synchronized" : "Review circuit findings before apply",
            valid ? color("#176f62") : color("#a34c38"));
  const QString selectedId = componentSelector_->currentData().toString();
  const QSignalBlocker blocker(componentSelector_);
  componentSelector_->clear();
  for (const auto& part : state_.at("design").at("parts")) {
    const QString label = QString::fromStdString(part.at("name").get<std::string>()) + "  ·  " +
                          QString::fromStdString(part.value("type", std::string("?")));
    componentSelector_->addItem(label, QString::fromStdString(part.at("id").get<std::string>()));
    if (componentSelector_->itemData(componentSelector_->count() - 1).toString() == selectedId)
      componentSelector_->setCurrentIndex(componentSelector_->count() - 1);
  }
  if (!preserveDraft) refreshSelection();
  drawSchematic();
  drawBoard();
  if (routeControls_) routeControls_->syncState(state_);
}

// Value of the library component, for parts that do not set their own.
std::string Panel::customValue(const Json& part) const
{
  return electrical::libraryEntry(state_.at("design"), part.at("component").get<std::string>())
    .at("component")
    .at("value")
    .get<std::string>();
}

void Panel::refreshSelection()
{
  draftDirty_ = false;
  if (componentSelector_->count() == 0 || !state_.contains("design")) {
    const QSignalBlocker nameBlock(nameEdit_);
    const QSignalBlocker valueBlock(valueEdit_);
    nameEdit_->clear();
    valueEdit_->clear();
    return;
  }
  const std::string id = componentSelector_->currentData().toString().toStdString();
  for (const auto& part : state_.at("design").at("parts")) {
    if (part.at("id").get<std::string>() != id) continue;
    const QSignalBlocker nameBlock(nameEdit_);
    const QSignalBlocker valueBlock(valueEdit_);
    nameEdit_->setText(QString::fromStdString(part.at("name").get<std::string>()));
    const bool custom = part.at("type") == "U";
    valueEdit_->setValidator(custom ? nullptr : valueValidator_);
    const Json value = custom ? part.value("value", Json(customValue(part))) : part.at("value");
    valueEdit_->setText(value.is_string() ? QString::fromStdString(value.get<std::string>())
                                          : QString::number(value.get<double>(), 'g', 12));
    break;
  }
}

void Panel::refreshNow()
{
  try {
    acceptState(live::execute(root_, Json{{"action", "read"}}));
  } catch (const std::exception& error) {
    setStatus(QString("Workspace unavailable: %1").arg(QString::fromUtf8(error.what())),
              color("#a34c38"), true);
    applyButton_->setEnabled(false);
  }
}

void Panel::editPreview()
{
  if (!state_.is_object() || componentSelector_->currentIndex() < 0) return;
  const std::string id = componentSelector_->currentData().toString().toStdString();
  const auto& parts = state_.at("design").at("parts");
  const bool custom = std::ranges::any_of(
    parts, [&](const Json& part) { return part.at("id") == id && part.at("type") == "U"; });
  bool valueOk = custom;
  const double value = custom ? 0 : QLocale::c().toDouble(valueEdit_->text(), &valueOk);
  if (!valueOk || !std::isfinite(value)) {
    setStatus("Enter a finite numeric component value", color("#a34c38"), true);
    applyButton_->setEnabled(false);
    return;
  }
  Json after;
  for (const auto& part : state_.at("design").at("parts")) {
    if (part.at("id").get<std::string>() == id) {
      after = part;
      break;
    }
  }
  if (after.is_null()) return;
  after["name"] = nameEdit_->text().trimmed().toStdString();
  if (custom) after["value"] = valueEdit_->text().trimmed().toStdString();
  else after["value"] = value;
  draftDirty_ = false;
  pendingChanges_ =
    Json::array({Json{{"collection", "parts"}, {"id", id}, {"after", std::move(after)}}});
  previewRevision_ = revision_;
  try {
    previewState_ = live::execute(
      root_, Json{{"action", "preview"}, {"expectedRevision", revision_}, {"changes", pendingChanges_}});
    previewReady_ = true;
    conflict_ = false;
    const bool valid = previewState_.value("valid", false);
    applyButton_->setEnabled(valid);
    setStatus(valid ? "Preview ready · not published" : "Preview has validation findings",
              valid ? color("#176f62") : color("#a34c38"), !valid);
    if (valid) {
      drawSchematicFrom(previewState_);
      drawBoardFrom(previewState_);
    }
  } catch (const std::exception& error) {
    previewReady_ = false;
    applyButton_->setEnabled(false);
    setStatus(QString("Preview rejected: %1").arg(QString::fromUtf8(error.what())), color("#a34c38"),
              true);
  }
}

void Panel::applyPreview()
{
  if (!previewReady_ || conflict_ || pendingChanges_.empty()) return;
  try {
    Json applied = live::execute(
      root_,
      Json{{"action", "apply"}, {"expectedRevision", previewRevision_}, {"changes", pendingChanges_}});
    acceptState(std::move(applied));
  } catch (const std::exception& error) {
    previewReady_ = false;
    applyButton_->setEnabled(false);
    setStatus(QString("Apply stopped: %1").arg(QString::fromUtf8(error.what())), color("#a34c38"), true);
  }
}

void Panel::runHistoryAction(const std::string& action)
{
  try {
    acceptState(live::execute(root_, Json{{"action", action}, {"expectedRevision", revision_}}));
  } catch (const std::exception& error) {
    setStatus(
      QString("%1 stopped: %2").arg(QString::fromStdString(action), QString::fromUtf8(error.what())),
      color("#a34c38"), true);
  }
}

void Panel::pollState()
{
  try {
    const auto file = live::snapshot(root_);
    if (file.is_null()) throw std::runtime_error("Live project missing");
    if (file.at("revision") == revision_) return;
    Json latest = live::execute(root_, Json{{"action", "read"}});
    const std::size_t latestRevision =
      latest.value("revision", latest.value("project", Json::object()).value("revision", 0uz));
    if (latestRevision != revision_) {
      if (draftDirty_ || (previewReady_ && latestRevision != previewRevision_)) {
        previewState_ = Json::object();
        applyButton_->setEnabled(false);
        setStatus("Remote edit · refresh to discard local draft", color("#a34c38"), true);
      } else if (!previewReady_) {
        acceptState(std::move(latest), true, draftDirty_);
      }
    }
  } catch (const std::exception& error) {
    setStatus(QString("Live poll delayed: %1").arg(QString::fromUtf8(error.what())), color("#a34c38"));
  }
}

void paintBoard(QGraphicsScene& scene, const Json& board)
{
  const double scale = 12.0;
  const double width = board.at("width").get<double>();
  const double height = board.at("height").get<double>();
  const double left = 30.0;
  const double top = 78.0;
  const BoardMap toScene{.left = left, .top = top, .height = height, .scale = scale};
  bool underside = false;
  scene.setSceneRect(0, 0, width * scale + 60, height * scale + 135);
  addText(&scene, 26, 20, "PCB  /  ROUTING VIEW", 11, color("#257d76"), true);
  addText(&scene, 26, 42,
          QString("%1 × %2 mm  ·  %3 actual pads")
            .arg(width, 0, 'g', 5)
            .arg(height, 0, 'g', 5)
            .arg(static_cast<qulonglong>(board.value("pads", Json::array()).size())),
          12, color("#526b78"));
  scene.addRect(left, top, width * scale, height * scale, QPen(color("#1e4d54"), 3),
                QBrush(color("#dfece6")));
  for (int x = 0; x <= width; x += 5)
    addLine(&scene, left + x * scale, top, left + x * scale, top + height * scale, color("#d1e0db"),
            0.7);
  for (int y = 0; y <= height; y += 5)
    addLine(&scene, left, top + y * scale, left + width * scale, top + y * scale, color("#d1e0db"), 0.7);

  std::map<std::string, Json> footprintInfo;
  for (const auto& placement : board.value("placements", Json::array())) {
    const std::string footprint = placement.at("footprint").get<std::string>();
    const bool custom = placement.contains("land");
    if (!custom && !footprintInfo.contains(footprint)) {
      const Json found = scadagent::footprints(Json{{"id", footprint}}).at("footprints").at(0);
      footprintInfo[footprint] = found;
    }
    const Json& definition = custom ? placement.at("land") : footprintInfo.at(footprint);
    const Json& size = definition.at("body");
    const double rotation = placement.value("rotation", 0.0);
    const bool bottom = placement.value("side", std::string("top")) == "bottom";
    underside = underside || bottom;
    // The reserved area of a custom footprint need not be centred on its origin. On the bottom the
    // footprint is mirrored first, then turned.
    const double cx = custom ? size.at("x").get<double>() * (bottom ? -1 : 1) : 0,
                 cy = custom ? size.at("y").get<double>() : 0;
    const double bodyWidth = size.at("width").get<double>(),
                 bodyHeight = size.at("height").get<double>();
    QPainterPath local;
    local.addRoundedRect(QRectF(cx - bodyWidth / 2, cy - bodyHeight / 2, bodyWidth, bodyHeight),
                         4 / scale, 4 / scale);
    const QPointF origin = toScene({placement.at("x").get<double>(), placement.at("y").get<double>()});
    QTransform turned;
    turned.translate(origin.x(), origin.y());
    turned.scale(scale, -scale);
    turned.rotate(rotation);
    const QPainterPath body = turned.map(local);
    const QRectF area = body.boundingRect();
    QPen edge(color(bottom ? "#344e88" : "#395b5a"), 1.5);
    if (bottom) edge.setStyle(Qt::DashLine);
    scene.addPath(body, edge, QBrush(color(bottom ? "#e4e9f8" : "#f7f4e9")))->setZValue(2);
    auto name = QString::fromStdString(placement.value("name", std::string{}));
    if (bottom) name += " (bottom)";
    addText(&scene, area.center().x() - 10, area.top() - 25, name, 11,
            color(bottom ? "#344e88" : "#294447"), true)
      ->setZValue(3);
  }
  for (const auto& trace : board.value("traces", Json::array())) {
    const Json& points = trace.at("points");
    if (points.size() < 2) continue;
    QPainterPath path;
    path.moveTo(left + points[0][0].get<double>() * scale,
                top + (height - points[0][1].get<double>()) * scale);
    for (std::size_t i = 1; i < points.size(); ++i)
      path.lineTo(left + points[i][0].get<double>() * scale,
                  top + (height - points[i][1].get<double>()) * scale);
    const std::string net = trace.value("net", std::string{});
    const double traceWidth = std::max(1.4, trace.value("width", 0.4) * scale);
    scene.addPath(path, tracePen(net, traceWidth))->setZValue(4);
  }
  for (const auto& pad : board.value("pads", Json::array())) {
    const std::string net = pad.value("net", std::string{});
    const auto bore = pads::hole(pad);
    // A pad without a hole on a lower layer is copper on the bottom side only.
    const bool bottom = !bore && pad.value("layer", 1) > 1;
    underside = underside || bottom;
    QPen copper(tracePen(net, 1).color(), 1.6);
    if (bottom) copper.setStyle(Qt::DashLine);
    scene
      .addPath(padPath(pads::outline(pad), toScene), copper,
               QBrush(color(bottom ? "#c9d8f5" : "#fcf6d7")))
      ->setZValue(bottom ? 5.5 : 6);
    if (!bore) continue;
    if (bore->slot()) {
      scene.addPath(slotPath(*bore, toScene), QPen(Qt::NoPen), QBrush(color("#294447")))->setZValue(7);
      continue;
    }
    const auto centre = toScene(bore->center);
    const double width = bore->diameter * scale;
    scene
      .addEllipse(centre.x() - width / 2, centre.y() - width / 2, width, width, QPen(Qt::NoPen),
                  QBrush(color("#294447")))
      ->setZValue(7);
  }
  for (const auto& hole : pads::unplated(board)) {
    const QPen edge(color("#395b5a"), 1.5);
    const QBrush air(color("#eef3f3"));
    if (hole.slot()) {
      scene.addPath(slotPath(hole, toScene), edge, air)->setZValue(7);
      continue;
    }
    const auto centre = toScene(hole.center);
    const double width = hole.diameter * scale;
    scene.addEllipse(centre.x() - width / 2, centre.y() - width / 2, width, width, edge, air)
      ->setZValue(7);
  }
  for (const auto& via : board.value("vias", Json::array())) {
    const double x = left + via.at("x").get<double>() * scale;
    const double y = top + (height - via.at("y").get<double>()) * scale;
    const double diameter = std::max(5.0, via.value("diameter", 0.8) * scale);
    scene
      .addEllipse(x - diameter / 2, y - diameter / 2, diameter, diameter, QPen(color("#344e88"), 1.5),
                  QBrush(color("#b9c6e9")))
      ->setZValue(5);
  }
  addText(&scene, left, top + height * scale + 14,
          underside ? "Copper overlay  ·  all layers  ·  dashed blue is the bottom side"
                    : "Copper overlay  ·  all layers",
          10, color("#627887"));
}

void Panel::drawSchematic()
{
  drawSchematicFrom(state_);
}

void Panel::drawSchematicFrom(const Json& source)
{
  schematicScene_->clear();
  schematicScene_->setBackgroundBrush(color("#f8fbfa"));
  if (!source.contains("project") || !source.contains("design") || !source.contains("report")) {
    schematicScene_->setSceneRect(0, 0, 900, 560);
    return;
  }
  try {
    const Json editorView = eda::editor(Json{{"action", "view"}, {"project", source.at("project")}});
    Json layout = editorView.at("layout");
    std::map<std::string, Json> currentParts;
    for (const auto& part : source.at("design").value("parts", Json::array()))
      currentParts[part.at("id").get<std::string>()] = part;
    for (auto& part : layout["parts"]) {
      const auto found = currentParts.find(part.at("id").get<std::string>());
      if (found != currentParts.end()) {
        for (const auto *key : {"name", "value", "type"})
          if (found->second.contains(key)) part[key] = found->second.at(key);
      }
    }

    const Json& components = source.at("report").at("components");
    std::map<std::string, Json> byName;
    for (const auto& component : components) byName[component.at("name").get<std::string>()] = component;

    std::map<std::string, Json> customByName;
    for (const auto& part : source.at("report").value("custom", Json::array()))
      customByName[part.at("name").get<std::string>()] = part;

    addText(schematicScene_, 30, 20, "SCHEMATIC  /  EDITOR LAYOUT", 11, color("#257d76"), true);
    addText(schematicScene_, 30, 42,
            QString("%1 devices  ·  revision %2")
              .arg(static_cast<qulonglong>(components.size() + customByName.size()))
              .arg(static_cast<qulonglong>(source.value("revision", 0uz))),
            13, color("#526b78"));

    // The drawing of a part without a model, or null.
    const auto customSymbol = [&](const Json& part) -> const Json * {
      const auto found = customByName.find(part.at("name").get<std::string>());
      return found == customByName.end()
               ? nullptr
               : &layout.at("symbols").at(found->second.at("component").get<std::string>());
    };
    std::map<std::string, QPointF> endpoints;
    std::map<std::string, double> outward;  // side on which a custom pin leaves its body, 0 if upright
    std::map<std::string, QPointF> junctions;
    constexpr double scale = 1.45;
    for (const auto& part : layout.at("parts")) {
      const auto id = part.at("id").get<std::string>();
      const auto name = part.at("name").get<std::string>();
      const double cx = 90 + part.at("x").get<double>() * scale;
      const double cy = 100 + part.at("y").get<double>() * scale;
      if (const auto *symbol = customSymbol(part)) {
        endpoints.merge(customPins(*symbol, id, cx, cy, scale));
        for (const auto& pin : symbol->at("pins")) {
          const double side = pin.at("x").get<double>() - pin.at("bodyX").get<double>();
          outward["pin:" + id + "." + pin.at("number").get<std::string>()] =
            side == 0 ? 0.0 : std::copysign(1.0, side);
        }
        continue;
      }
      const auto found = byName.find(name);
      if (found == byName.end()) continue;
      endpoints["pin:" + id + ".1"] = QPointF(cx - 50, cy);
      endpoints["pin:" + id + ".2"] = QPointF(cx + 50, cy);
      addNode(schematicScene_, cx - 50, cy, color("#288b79"));
      addNode(schematicScene_, cx + 50, cy, color("#288b79"));
    }
    for (const auto& junction : layout.value("junctions", Json::array())) {
      const double x = 90 + junction.at("x").get<double>() * scale;
      const double y = 100 + junction.at("y").get<double>() * scale;
      junctions["junction:" + junction.at("id").get<std::string>()] = QPointF(x, y);
    }
    std::size_t wireCount = 0;
    for (const auto& wire : layout.value("wires", Json::array())) {
      const std::string from = wire.value("from", std::string{});
      const std::string to = wire.value("to", std::string{});
      const auto point = [&](const std::string& endpoint) -> std::optional<QPointF> {
        if (const auto found = endpoints.find(endpoint); found != endpoints.end()) return found->second;
        if (const auto found = junctions.find(endpoint); found != junctions.end()) return found->second;
        return std::nullopt;
      };
      const auto a = point(from);
      const auto b = point(to);
      if (!a || !b) continue;
      const bool firstPin = endpoints.contains(from);
      const auto& pin = firstPin ? *a : *b;
      const auto& joint = firstPin ? *b : *a;
      const auto& pinRef = firstPin ? from : to;
      const auto known = outward.find(pinRef);
      const auto direction = known != outward.end()   ? known->second
                             : pinRef.ends_with(".1") ? -1.0
                                                      : 1.0;
      // Leave a terminal on its outward side before turning back toward the net label.
      if (firstPin != endpoints.contains(to) && direction * (joint.x() - pin.x()) < 0 &&
          std::abs(joint.y() - pin.y()) > 45) {
        const double elbow = pin.x() + direction * 22;
        QPainterPath path(pin);
        path.lineTo(elbow, pin.y());
        path.lineTo(elbow, joint.y());
        path.lineTo(joint);
        schematicScene_->addPath(path, QPen(color("#258b7c"), 2.7));
      } else addLine(schematicScene_, a->x(), a->y(), b->x(), b->y(), color("#258b7c"), 2.7);
      ++wireCount;
    }
    for (const auto& part : layout.at("parts")) {
      const std::string id = part.at("id").get<std::string>();
      const std::string name = part.at("name").get<std::string>();
      const double cx = 90 + part.at("x").get<double>() * scale;
      const double cy = 100 + part.at("y").get<double>() * scale;
      if (const auto *symbol = customSymbol(part)) {
        paintCustom(schematicScene_, *symbol, cx, cy, scale);
        const double x = cx + symbol->at("left").get<double>() * scale;
        const double y = cy + symbol->at("top").get<double>() * scale;
        addText(schematicScene_, x, y - 44, QString::fromStdString(name), 13, color("#17364a"), true);
        addText(schematicScene_, x, y - 22,
                QString::fromStdString(customByName.at(name).at("value").get<std::string>()), 11,
                color("#627887"));
        continue;
      }
      const auto found = byName.find(name);
      if (found == byName.end()) continue;
      const Json& component = found->second;
      paintSymbol(schematicScene_, component, cx, cy);
      addText(schematicScene_, cx - 38, cy - 58, QString::fromStdString(name), 13, color("#17364a"),
              true);
      const auto value = component.at("value").is_string()
                           ? QString::fromStdString(component.at("value").get<std::string>())
                           : QString::number(component.at("value").get<double>(), 'g', 8);
      addText(schematicScene_, cx - 30, cy + 26,
              value + (component.at("type") == "R"   ? " Ω"
                       : component.at("type") == "V" ? " V"
                       : component.at("type") == "C" ? " F"
                       : component.at("type") == "L" ? " H"
                                                     : " A"),
              11, color("#627887"));
      (void)id;
    }
    for (const auto& junction : layout.value("junctions", Json::array())) {
      const std::string id = junction.at("id").get<std::string>();
      const QPointF point = junctions.at("junction:" + id);
      addNode(schematicScene_, point.x(), point.y(), color("#167d70"));
      const std::string name = junction.value("name", id);
      addText(schematicScene_, point.x() - 25, point.y() - 24, QString::fromStdString(name), 10,
              color("#237b70"), true);
    }
    if (layout.at("parts").empty())
      addText(schematicScene_, 34, 100, "No components on this sheet", 15, color("#788b96"));
    if (wireCount == 0 && !layout.at("parts").empty())
      addText(schematicScene_, 32, 650, "No explicit wires · inspect matching net labels", 10,
              color("#748992"));
    schematicScene_->setSceneRect(schematicScene_->itemsBoundingRect().adjusted(-26, -20, 54, 32));
  } catch (const std::exception& error) {
    schematicScene_->setSceneRect(0, 0, 900, 560);
    addText(schematicScene_, 30, 40,
            QString("Schematic view unavailable: %1").arg(QString::fromUtf8(error.what())), 13,
            color("#a34c38"));
  }
}

void Panel::drawBoard()
{
  drawBoardFrom(state_);
}

void Panel::drawBoardFrom(const Json& source)
{
  boardScene_->clear();
  boardScene_->setBackgroundBrush(color("#eef3f3"));
  if (!source.contains("project") || !source.at("design").contains("board")) {
    boardScene_->setSceneRect(0, 0, 900, 560);
    addText(boardScene_, 36, 40, "No board layout in this project", 15, color("#70848c"));
    return;
  }
  try {
    const Json routed = eda::routing(Json{{"action", "view"}, {"project", source.at("project")}});
    paintBoard(*boardScene_, routed.at("board"));
  } catch (const std::exception& error) {
    boardScene_->setSceneRect(0, 0, 900, 560);
    addText(boardScene_, 30, 40,
            QString("Board view unavailable: %1").arg(QString::fromUtf8(error.what())), 13,
            color("#a34c38"));
  }
}

}  // namespace scadagent::qt
