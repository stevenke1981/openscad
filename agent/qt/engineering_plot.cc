#include "engineering_plot.h"
#include <qnamespace.h>
#include <qwidget.h>
#include <qevent.h>
#include <QBrush>
#include <QColor>
#include <QFont>
#include <QGraphicsScene>
#include <QGraphicsSimpleTextItem>
#include <QPainter>
#include <QPainterPath>
#include <QPen>
#include <QPointF>
#include <QString>
#include <algorithm>
#include <array>
#include "agent.h"

namespace scadagent::qt {
namespace {
constexpr std::array<const char *, 8> copper{"#49dece", "#ffb969", "#a5acff", "#eb95c1",
                                             "#93ca65", "#75b5ff", "#ef8b7a", "#f5da78"};
QString number(double value)
{
  return QString::number(value, 'g', 5);
}
void label(QGraphicsScene& scene, const QString& text, double x, double y, const char *ink = "#d9ebf6")
{
  auto *item = scene.addSimpleText(text);
  QFont face = item->font();
  face.setPixelSize(14);
  item->setFont(face);
  item->setBrush(QColor(ink));
  item->setPos(x, y);
}

void crossSection(QGraphicsScene& scene, const Json& data)
{
  const bool strip = data.at("geometry") == "stripline";
  const bool pair = data.at("differential").get<bool>();
  const double width = data.at("width").get<double>();
  const double gap = data.value("gap", 0.0);
  const double height = data.at("height").get<double>();
  const double thickness = data.at("thickness").get<double>();
  const double scale =
    std::min(320 / (width * (pair ? 2 : 1) + gap), 124 / ((strip ? 2 : 1) * height + thickness));
  const double w = width * scale;
  const double t = std::max(2.0, thickness * scale);
  const double y = 174 - height * scale - t;
  const double x = 215 - (pair ? w + gap * scale / 2 : w / 2);
  const double top = strip ? y - height * scale : y + t;
  scene.addRect(24, top, 382, 174 - top, Qt::NoPen, QColor("#214158"));
  scene.addRect(24, 174, 382, 7, Qt::NoPen, QColor("#c38253"));
  if (strip) scene.addRect(24, top - 7, 382, 7, Qt::NoPen, QColor("#c38253"));
  scene.addRect(x, y, w, t, Qt::NoPen, QColor(copper[0]));
  if (pair) scene.addRect(430 - x - w, y, w, t, Qt::NoPen, QColor(copper[1]));
  label(scene,
        (strip ? "Stripline" : "Microstrip") +
          QString("   ·   εr %1   ·   %2 Ω").arg(number(data.at("er")), number(data.at("ohms"))),
        20, 8);
  label(scene, "w " + number(width) + " mm" + (pair ? "     gap " + number(gap) + " mm" : QString()), 23,
        189);
  label(scene, "h " + number(height) + " mm     t " + number(thickness) + " mm", 23, 211);
}

void routeMap(QGraphicsScene& scene, const Json& data)
{
  const auto& board = data.at("design").at("board");
  const double w = board.at("width"), h = board.at("height");
  const double scale = std::min(380 / w, 180 / h);
  const double x = 215 - w * scale / 2, y = 128 + h * scale / 2;
  scene.addRect(x, y - h * scale, w * scale, h * scale, QPen(QColor("#517486")), QColor("#123341"));
  for (int i = 1; i < 10; ++i) {
    const auto divider = QPen(QColor("#1d4352"));
    scene.addLine(x + w * scale * i / 10, y, x + w * scale * i / 10, y - h * scale, divider);
    scene.addLine(x, y - h * scale * i / 10, x + w * scale, y - h * scale * i / 10, divider);
  }
  std::array<bool, 8> shown{};
  for (const auto& trace : board.at("traces")) {
    const int layer = trace.value("layer", 1);
    if (layer < 1 || layer > 8) continue;
    shown[layer - 1] = true;
    QPainterPath path;
    bool first = true;
    for (const auto& p : trace.at("points")) {
      const QPointF v(x + p.at(0).get<double>() * scale, y - p.at(1).get<double>() * scale);
      if (first) path.moveTo(v);
      else path.lineTo(v);
      first = false;
    }
    scene.addPath(path,
                  QPen(QColor(copper[layer - 1]), std::max(1.7, trace.at("width").get<double>() * scale),
                       Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  }
  if (board.contains("vias"))
    for (const auto& via : board.at("vias")) {
      const double d = std::max(5., via.at("diameter").get<double>() * scale);
      scene.addEllipse(x + via.at("x").get<double>() * scale - d / 2,
                       y - via.at("y").get<double>() * scale - d / 2, d, d, QPen(QColor("#ffdb98"), 2),
                       QColor("#0e1c28"));
    }
  double key = 14;
  for (int i = 0; i < 8; ++i)
    if (shown[i]) {
      scene.addLine(key, 17, key + 13, 17, QPen(QColor(copper[i]), 4));
      label(scene, "L" + QString::number(i + 1), key + 18, 8);
      key += 50;
    }
  if (data.contains("impedance")) {
    QString values;
    for (const auto& rule : data.at("impedance"))
      values += QString("L%1   %2 Ω     ").arg(rule.at("layer").get<int>()).arg(number(rule.at("ohms")));
    if (!values.isEmpty()) label(scene, values, 14, 222);
  }
}
}  // namespace
EngineeringPlot::EngineeringPlot(QWidget *parent) : QGraphicsView(parent)
{
  setObjectName("engineeringPlot");
  setScene(new QGraphicsScene(this));
  setRenderHint(QPainter::Antialiasing);
  setBackgroundBrush(QColor("#0e1c28"));
  setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  setMinimumSize(185, 105);
}
void EngineeringPlot::resizeEvent(QResizeEvent *event)
{
  QGraphicsView::resizeEvent(event);
  if (scene()) fitInView(scene()->sceneRect(), Qt::KeepAspectRatio);
}
bool EngineeringPlot::showResult(const Json& result)
{
  scene()->clear();
  if (result.contains("ohms")) crossSection(*scene(), result);
  else if (result.contains("design") && result.at("design").contains("board") &&
           result.at("design").at("board").contains("traces"))
    routeMap(*scene(), result);
  else return false;
  scene()->setSceneRect(scene()->itemsBoundingRect().united(QRectF(0, 0, 430, 244)));
  fitInView(scene()->sceneRect(), Qt::KeepAspectRatio);
  return true;
}
}  // namespace scadagent::qt
