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
#include <cstddef>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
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
  const bool hasVias = board.contains("vias") && !board.at("vias").empty();
  const double scale = std::min(380 / w, (hasVias ? 152. : 180.) / h);
  const double x = 215 - w * scale / 2, y = (hasVias ? 140. : 128.) + h * scale / 2;
  std::array<int, 3> viaKinds{};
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
      const auto kind = via.value("kind", std::string("through"));
      ++viaKinds[kind == "through" ? 0 : kind == "blind" ? 1 : 2];
    }
  if (hasVias)
    label(scene,
          QString("Vias    %1 through    %2 blind    %3 buried")
            .arg(viaKinds[0])
            .arg(viaKinds[1])
            .arg(viaKinds[2]),
          16, 32, "#ffdb98");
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

void fieldMap(QGraphicsScene& scene, const Json& result)
{
  const auto& field = result.at("potential");
  const auto& xs = field.at("xMm");
  const auto& ys = field.at("yMm");
  const auto& values = field.at("values");
  if (xs.size() < 2 || ys.size() < 2 || values.size() != ys.size() || xs.size() > 257 || ys.size() > 257)
    return;
  const double left = 26, top = 34, width = 378, height = 180;
  const double xMin = xs.front().get<double>(), xMax = xs.back().get<double>();
  const double yMin = ys.front().get<double>(), yMax = ys.back().get<double>();
  if (!(xMax > xMin) || !(yMax > yMin)) return;
  double maxAbs = 1e-12;
  for (const auto& row : values)
    if (row.is_array())
      for (const auto& sample : row)
        if (sample.is_number()) maxAbs = std::max(maxAbs, std::abs(sample.get<double>()));
  for (std::size_t row = 0; row < ys.size(); ++row) {
    if (!values.at(row).is_array() || values.at(row).size() != xs.size()) return;
    for (std::size_t col = 0; col < xs.size(); ++col) {
      const double v = std::clamp(values.at(row).at(col).get<double>() / maxAbs, -1.0, 1.0);
      QColor color;
      if (v >= 0) color = QColor::fromRgbF(0.97, 0.95 - 0.65 * v, 0.92 - 0.63 * v);
      else color = QColor::fromRgbF(0.94 + 0.03 * v, 0.95 + 0.15 * v, 0.94 - 0.62 * -v);
      const double xCenter = xs.at(col).get<double>(), yCenter = ys.at(row).get<double>();
      const double xLow = col == 0 ? xMin : (xs.at(col - 1).get<double>() + xCenter) / 2;
      const double xHigh = col + 1 == xs.size() ? xMax : (xCenter + xs.at(col + 1).get<double>()) / 2;
      const double yLow = row == 0 ? yMin : (ys.at(row - 1).get<double>() + yCenter) / 2;
      const double yHigh = row + 1 == ys.size() ? yMax : (yCenter + ys.at(row + 1).get<double>()) / 2;
      const double px = left + (xLow - xMin) / (xMax - xMin) * width;
      const double py = top + (yMax - yHigh) / (yMax - yMin) * height;
      const double pw = (xHigh - xLow) / (xMax - xMin) * width;
      const double ph = (yHigh - yLow) / (yMax - yMin) * height;
      scene.addRect(px, py, pw + 0.4, ph + 0.4, Qt::NoPen, color);
    }
  }
  scene.addRect(left, top, width, height, QPen(QColor("#c6d9e6"), 1), Qt::NoBrush);
  for (const auto& conductor : result.at("conductors")) {
    const auto& shape = conductor.at("shape");
    const double sx = left + (shape.at("xMm").get<double>() - xMin) / (xMax - xMin) * width;
    const double sy = top + height - (shape.at("yMm").get<double>() - yMin) / (yMax - yMin) * height;
    const double sw = shape.at("widthMm").get<double>() / (xMax - xMin) * width;
    const double sh = shape.at("heightMm").get<double>() / (yMax - yMin) * height;
    scene.addRect(sx, sy - sh, sw, sh, QPen(QColor("#101b23"), 1), QColor("#fff3c4"));
  }
  const QString title =
    QString("Potential · %1 Ω · εeff %2 · delay %3 ps/mm")
      .arg(number(result.at("impedanceOhm")), number(result.at("effectivePermittivity")),
           number(result.at("delayPsPerMm")));
  label(scene, title, 15, 8);
  label(scene, number(ys.back().get<double>()) + " mm", 16, 218);
  label(scene, number(xs.back().get<double>()) + " mm", 348, 218);
}

bool samplesPlot(QGraphicsScene& scene, const Json& result)
{
  const auto& samples = result.at("samples");
  if (samples.size() < 2 || samples.size() > 100000) return false;
  const auto& first = samples.front();
  const char *xKey = first.contains("vgs") ? "vgs" : first.contains("sweep") ? "sweep" : "time";
  const char *yKey = first.contains("id") ? "id" : "value";
  std::string voltageKey;
  if (!first.contains(yKey) && first.contains("voltages") && first.at("voltages").is_object() &&
      !first.at("voltages").empty()) {
    const auto& voltages = first.at("voltages");
    voltageKey = voltages.contains("out") ? "out" : voltages.begin().key();
    if (voltageKey == "0" && voltages.size() > 1) voltageKey = std::next(voltages.begin()).key();
    yKey = "voltages";
  }
  const auto getY = [&](const Json& sample) {
    return yKey == std::string_view("voltages") ? sample.at("voltages").at(voltageKey).get<double>()
                                                : sample.at(yKey).get<double>();
  };
  if (!first.contains(xKey) || !first.contains(yKey) ||
      (yKey != std::string_view("voltages") && !first.at(yKey).is_number()))
    return false;
  double xmin = std::numeric_limits<double>::infinity(), xmax = -xmin;
  double ymin = xmin, ymax = -xmin;
  for (const auto& item : samples) {
    if (!item.contains(xKey) || !item.at(xKey).is_number() || !item.contains(yKey) ||
        (yKey != std::string_view("voltages") && !item.at(yKey).is_number()) ||
        (yKey == std::string_view("voltages") && !item.at("voltages").contains(voltageKey)))
      return false;
    xmin = std::min(xmin, item.at(xKey).get<double>());
    xmax = std::max(xmax, item.at(xKey).get<double>());
    const double yValue = getY(item);
    ymin = std::min(ymin, yValue);
    ymax = std::max(ymax, yValue);
  }
  if (!(xmax > xmin)) return false;
  if (!(ymax > ymin)) {
    ymin -= 1;
    ymax += 1;
  }
  const QRectF area(42, 30, 360, 174);
  scene.addRect(area, QPen(QColor("#668291"), 1), Qt::NoBrush);
  for (int grid = 1; grid < 5; ++grid) {
    const double gx = area.left() + area.width() * grid / 5;
    const double gy = area.top() + area.height() * grid / 5;
    scene.addLine(gx, area.top(), gx, area.bottom(), QPen(QColor("#25404e"), 1, Qt::DotLine));
    scene.addLine(area.left(), gy, area.right(), gy, QPen(QColor("#25404e"), 1, Qt::DotLine));
  }
  QPainterPath curve;
  for (std::size_t i = 0; i < samples.size(); ++i) {
    const auto& item = samples.at(i);
    const double px = area.left() + (item.at(xKey).get<double>() - xmin) / (xmax - xmin) * area.width();
    const double py = area.bottom() - (getY(item) - ymin) / (ymax - ymin) * area.height();
    if (i == 0) curve.moveTo(px, py);
    else curve.lineTo(px, py);
  }
  scene.addPath(curve, QPen(QColor("#66e1ce"), 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  if (result.value("measurement", std::string{}) == "id_vg") {
    label(scene, "Drain current (A)  " + number(ymin) + " → " + number(ymax), 16, 7);
    label(scene, "Gate voltage (V)  " + number(xmin) + " → " + number(xmax), 16, 210);
  } else {
    label(scene, QString::fromStdString(result.value("measurement", std::string("Transient / sweep"))),
          16, 7);
    label(scene, number(xmin) + " → " + number(xmax), 16, 210);
    label(scene, number(ymin) + " → " + number(ymax), 225, 210);
  }
  return true;
}

void delayPlot(QGraphicsScene& scene, const Json& result)
{
  const auto& d = result.at("delay");
  const auto posAfter = d.at("positive").at("totalDelayPs").get<double>();
  const auto negAfter = d.at("negative").at("totalDelayPs").get<double>();
  const auto beforeSkew = d.at("skewBeforePs").get<double>();
  const auto afterSkew = d.at("skewAfterPs").get<double>();
  double posBefore = posAfter, negBefore = negAfter;
  const double skewDelta = beforeSkew - afterSkew;
  if (d.value("adjustedSide", std::string("none")) == "positive") posBefore += skewDelta;
  if (d.value("adjustedSide", std::string("none")) == "negative") negBefore -= skewDelta;
  const std::array<double, 4> values{posBefore, negBefore, posAfter, negAfter};
  const std::array<const char *, 4> names{"P before", "N before", "P after", "N after"};
  const std::array<const char *, 4> colors{"#75b5ff", "#ffb969", "#49dece", "#ef8b7a"};
  const double maximum = std::max({1.0, values[0], values[1], values[2], values[3]});
  for (std::size_t i = 0; i < values.size(); ++i) {
    const double bar = std::max(1.0, values[i] / maximum * 235);
    const double y = 48 + i * 42;
    scene.addRect(86, y, bar, 24, Qt::NoPen, QColor(colors[i]));
    label(scene, names[i], 16, y + 3);
    label(scene, number(values[i]) + " ps", 335, y + 3);
  }
  label(scene, "Pair delay · skew " + number(beforeSkew) + " → " + number(afterSkew) + " ps", 14, 8);
}

void copperPlot(QGraphicsScene& scene, const Json& result)
{
  const auto& layers = result.at("conductorsByLayer");
  if (!layers.is_array() || layers.empty()) return;
  std::array<double, 8> totals{};
  for (const auto& entry : layers) {
    totals.at(entry.at("layer").get<std::size_t>() - 1) += entry.at("volumeMm3").get<double>();
  }
  const double maxVolume = std::max(1e-12, std::ranges::max(totals));
  label(scene,
        QString("Copper model · %1 layers · %2 mm nominal")
          .arg(result.value("layerCount", 0))
          .arg(number(result.value("copperThicknessMm", 0.035))),
        14, 8);
  const auto count = result.at("layerCount").get<std::size_t>();
  for (std::size_t i = 0; i < count; ++i) {
    const double volume = totals.at(i);
    const double y = 38 + static_cast<double>(i) * 22;
    if (volume > 0)
      scene.addRect(68, y, std::max(2.0, volume / maxVolume * 175), 16, Qt::NoPen, QColor(copper.at(i)));
    label(scene, QString("L%1").arg(i + 1), 17, y);
    label(scene, number(volume) + " mm³", 260, y);
  }
  label(scene,
        QString("%1 clearance · %2 housing conflicts")
          .arg(result.value("clearanceConflicts", Json::array()).size())
          .arg(result.value("housingConflicts", Json::array()).size()),
        17, 222);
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
  if (result.contains("potential") && result.at("potential").is_object()) fieldMap(*scene(), result);
  else if (result.contains("delay") && result.at("delay").is_object()) delayPlot(*scene(), result);
  else if (result.contains("conductorsByLayer") && result.at("conductorsByLayer").is_array())
    copperPlot(*scene(), result);
  else if (result.contains("samples") && result.at("samples").is_array()) {
    if (!samplesPlot(*scene(), result)) return false;
  } else if (result.contains("ohms")) crossSection(*scene(), result);
  else if (result.contains("design") && result.at("design").contains("board") &&
           result.at("design").at("board").contains("traces"))
    routeMap(*scene(), result);
  else return false;
  scene()->setSceneRect(scene()->itemsBoundingRect().united(QRectF(0, 0, 430, 244)));
  fitInView(scene()->sceneRect(), Qt::KeepAspectRatio);
  return true;
}
}  // namespace scadagent::qt
