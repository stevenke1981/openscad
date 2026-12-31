#include "engineering_plot.h"
#include <qnamespace.h>
#include <qtypes.h>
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
#include <cmath>
#include <iterator>
#include <limits>
#include <string>
#include <string_view>
#include <vector>
#include <utility>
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
  const Json *boardPtr = nullptr;
  if (data.contains("design") && data.at("design").is_object() && data.at("design").contains("board"))
    boardPtr = &data.at("design").at("board");
  else if (data.contains("board") && data.at("board").is_object()) boardPtr = &data.at("board");
  if (!boardPtr) return;
  const auto& board = *boardPtr;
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
  if ((data.contains("caseFit") || data.contains("cutoffHz") || data.contains("changes")) &&
      board.contains("pads")) {
    for (const auto& p : board.at("pads")) {
      const double px = x + p.at("x").get<double>() * scale, py = y - p.at("y").get<double>() * scale;
      const double d = std::max(3., p.at("diameter").get<double>() * scale),
                   hole = p.value("drill", 0.) * scale;
      scene.addEllipse(px - d / 2, py - d / 2, d, d, Qt::NoPen, QColor("#ffd18c"));
      if (hole > 0)
        scene.addEllipse(px - hole / 2, py - hole / 2, hole, hole, Qt::NoPen, QColor("#102332"));
      if (data.contains("cutoffHz") && p.at("name").get<std::string>().ends_with(".1"))
        label(scene, QString::fromStdString(p.at("name").get<std::string>().substr(0, 2)), px - 10,
              py - 34);
    }
    if (data.contains("cutoffHz"))
      label(scene, "J1  IN      J2  OUT      Pin 2 of both headers = GND", 25, 221);
  }
  if (data.contains("caseFit")) {
    for (const auto& mount : data.at("mounts")) {
      const double r = mount.at("drill").get<double>() * scale / 2;
      scene.addEllipse(x + mount.at("x").get<double>() * scale - r,
                       y - mount.at("y").get<double>() * scale - r, 2 * r, 2 * r,
                       QPen(QColor("#72919d")), QColor("#091722"));
    }
    const bool revB = data.contains("thermal");
    for (const auto& part : data.at("parts")) {
      const auto& box = part.at("box");
      const auto ref = part.at("ref").get<std::string>();
      const double px = x + box[0].get<double>() * scale, py = y - box[1].get<double>() * scale;
      const double a = box[2].get<double>() * scale, b = box[3].get<double>() * scale;
      if (!ref.starts_with("TP"))
        scene.addRect(px - a / 2, py - b / 2, a, b, QPen(QColor("#c5d7dc"), 1));
      double tx = px - 10, ty = py - b / 2 - 19;
      if (revB) {
        if (ref == "J1") {
          tx = px - 10;
          ty = py - b / 2 - 19;
        } else if (ref == "U1" || ref == "R1" || ref == "F1" || ref == "D2") {
          ty = py + b / 2 + 2;
        } else if (ref == "R2" || ref == "R3") {
          tx = ref == "R2" ? px - 39 : px + 9;
          ty = py - 8;
        } else if (ref == "C1" || ref == "C2") {
          tx = ref == "C1" ? px - 34 : px + 14;
          ty = py + 2;
        } else if (ref == "D1") {
          tx = px - 31;
          ty = py - 3;
        } else if (ref.starts_with("TP")) tx = px - 14;
      } else if (ref == "J1") {
        tx = px - 18;
        ty = py - 7;
      } else if (ref == "R1" || ref == "U1") {
        ty = py + b / 2 + 2;
      } else if (ref == "D1") {
        tx = px - a / 2 - 22;
        ty = py - 3;
      } else if (ref == "C1") {
        tx = px - a / 2 - 23;
        ty = py + 2;
      } else if (ref == "C2") {
        tx = px + a / 2 + 2;
        ty = py + 2;
      } else if (ref.starts_with("TP")) {
        tx = px - 14;
        ty -= 3;
      }
      label(scene, QString::fromStdString(ref), tx, ty);
    }
    label(scene, "L2 GND     L3 3V3", 125, 8);
    label(scene, "TP1  5V      TP2  3V3      TP3  GND      M3 × 4", 58, 222);
    if (revB) {
      const auto& t = data.at("transient");
      const auto& heat = data.at("thermal");
      for (const bool electrical : {true, false}) {
        const auto& rows = (electrical ? t : heat).at("samples");
        const double start = electrical ? 0. : heat.at("ambientC").get<double>();
        const double span = electrical ? 3.6 : std::max(1., heat.at("riseC").get<double>());
        const double left = electrical ? 27 : 227;
        label(scene, electrical ? "Vout   0–1500 µs" : "Junction   0–180 s", left, 248);
        QPainterPath plot;
        for (const auto& row : rows) {
          const double u = left + 172 * row[0].get<double>() / rows.back()[0].get<double>();
          const double v = 310 - 40 * (row[electrical ? 2 : 1].get<double>() - start) / span;
          if (row[0] == 0) plot.moveTo(u, v);
          else plot.lineTo(u, v);
        }
        scene.addLine(left, 311, left + 172, 311, QPen(QColor("#72919d")));
        scene.addPath(plot, QPen(QColor(electrical ? copper[0] : copper[1]), 2));
      }
    }
  }
  if (data.contains("pads") && data.contains("summary")) {
    // Draw the pad at each physical ball centre. The blind drill remains hollow.
    const auto& pads = data.at("pads");
    for (const auto& pad : pads) {
      const double d = std::max(2., pad.at("diameter").get<double>() * scale);
      scene.addEllipse(x + pad.at("x").get<double>() * scale - d / 2,
                       y - pad.at("y").get<double>() * scale - d / 2, d, d, QPen(QColor("#e1ffff"), 1),
                       QColor(copper.front()));
    }
    scene.addEllipse(17, 222, 9, 9, Qt::NoPen, QColor(copper.front()));
    label(scene, QString("BGA pads (%1)").arg(pads.size()), 34, 217);
    scene.addEllipse(201, 222, 9, 9, QPen(QColor("#ffdb98"), 2), QColor("#0e1c28"));
    label(scene, "Stacked pair", 218, 217);
  }
  if (board.contains("vias"))
    for (const auto& via : board.at("vias")) {
      const double d =
        std::max(data.contains("pads") ? 2. : 5., via.at("diameter").get<double>() * scale);
      scene.addEllipse(x + via.at("x").get<double>() * scale - d / 2,
                       y - via.at("y").get<double>() * scale - d / 2, d, d,
                       QPen(QColor("#ffdb98"), data.contains("pads") ? 1 : 2), QColor("#0e1c28"));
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
  const char *xKey = first.contains("vgs")           ? "vgs"
                     : first.contains("sweep")       ? "sweep"
                     : first.contains("frequencyHz") ? "frequencyHz"
                     : first.contains("timeS")       ? "timeS"
                     : first.contains("time")        ? "time"
                                                     : "sweep";
  const char *yKey = first.contains("id")           ? "id"
                     : first.contains("peakField")  ? "peakField"
                     : first.contains("fieldVPerM") ? "fieldVPerM"
                                                    : "value";
  std::string channelKey;
  if (result.value("sweepUnit", "") == "V" && !first.contains(yKey) && first.contains("currents") &&
      first.at("currents").is_object() && !first.at("currents").empty()) {
    const auto& currents = first.at("currents");
    channelKey = currents.begin().key();
    for (auto current = currents.begin(); current != currents.end(); ++current)
      if (current.key().starts_with('m')) {
        channelKey = current.key();
        break;
      }
    yKey = "currents";
  } else if (!first.contains(yKey) && first.contains("voltages") && first.at("voltages").is_object() &&
             !first.at("voltages").empty()) {
    const auto& voltages = first.at("voltages");
    channelKey = voltages.contains("out") ? "out" : voltages.begin().key();
    if (channelKey == "0" && voltages.size() > 1) channelKey = std::next(voltages.begin()).key();
    yKey = "voltages";
  }
  const auto getY = [&](const Json& sample) {
    return yKey == std::string_view("voltages") || yKey == std::string_view("currents")
             ? sample.at(yKey).at(channelKey).get<double>()
             : sample.at(yKey).get<double>();
  };
  if (!first.contains(xKey) || !first.contains(yKey) ||
      (yKey != std::string_view("voltages") && yKey != std::string_view("currents") &&
       !first.at(yKey).is_number()))
    return false;
  double xmin = std::numeric_limits<double>::infinity(), xmax = -xmin;
  double ymin = xmin, ymax = -xmin;
  for (const auto& item : samples) {
    if (!item.contains(xKey) || !item.at(xKey).is_number() || !item.contains(yKey) ||
        (yKey != std::string_view("voltages") && yKey != std::string_view("currents") &&
         !item.at(yKey).is_number()) ||
        ((yKey == std::string_view("voltages") || yKey == std::string_view("currents")) &&
         !item.at(yKey).contains(channelKey)))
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
  if (result.value("backend", std::string{}) == "native-bsim34-subset") {
    label(scene, "Drain current (A)  " + number(ymin) + " → " + number(ymax), 16, 7);
    label(scene,
          QString::fromStdString(result.at("sweep").at("type").get<std::string>()).toUpper() + " (V)  " +
            number(xmin) + " → " + number(xmax),
          16, 210);
  } else if (result.value("measurement", std::string{}) == "id_vg") {
    label(scene, "Drain current (A)  " + number(ymin) + " → " + number(ymax), 16, 7);
    label(scene, "Gate voltage (V)  " + number(xmin) + " → " + number(xmax), 16, 210);
  } else if (yKey == std::string_view("currents")) {
    label(scene,
          "I(" + QString::fromStdString(channelKey) + ")  " + number(ymin) + " → " + number(ymax) + " A",
          16, 7);
    label(scene, "Source voltage (V)  " + number(xmin) + " → " + number(xmax), 16, 210);
  } else {
    label(scene, QString::fromStdString(result.value("measurement", std::string("Transient / sweep"))),
          16, 7);
    label(scene, number(xmin) + " → " + number(xmax), 16, 210);
    label(scene, number(ymin) + " → " + number(ymax), 225, 210);
  }
  return true;
}

void fieldSlicePlot(QGraphicsScene& scene, const Json& result)
{
  if (!result.contains("fieldSlice")) return;
  const Json *values = &result.at("fieldSlice");
  const Json *xs = nullptr, *ys = nullptr;
  QString units = "V/m";
  if (values->is_object()) {
    if (!values->contains("values") || !values->at("values").is_array()) return;
    const auto& slice = *values;
    values = &slice.at("values");
    if (slice.contains("x")) xs = &slice.at("x");
    else if (slice.contains("xMm")) xs = &slice.at("xMm");
    if (slice.contains("y")) ys = &slice.at("y");
    else if (slice.contains("yMm")) ys = &slice.at("yMm");
    if (slice.contains("units") && slice.at("units").is_string())
      units = QString::fromStdString(slice.at("units").get<std::string>());
  }
  if (result.contains("slice") && result.at("slice").is_object() &&
      result.at("slice").contains("units") && result.at("slice").at("units").is_string())
    units = QString::fromStdString(result.at("slice").at("units").get<std::string>());
  if (!values->is_array() || values->empty() || values->size() > 257 || !values->front().is_array() ||
      values->front().empty() || values->front().size() > 257)
    return;
  const std::size_t rows = values->size(), cols = values->front().size();
  for (const auto& row : *values)
    if (!row.is_array() || row.size() != cols) return;
  double maxAbs = 0;
  for (const auto& row : *values)
    for (const auto& cell : row) {
      if (!cell.is_number()) return;
      maxAbs = std::max(maxAbs, std::abs(cell.get<double>()));
    }
  const double left = 42, top = 32, width = 350, height = 174;
  for (std::size_t row = 0; row < rows; ++row)
    for (std::size_t col = 0; col < cols; ++col) {
      const double magnitude = std::abs(values->at(row).at(col).get<double>());
      const double value = maxAbs > 0 ? std::log1p(999 * magnitude / maxAbs) / std::log(1000.) : 0;
      const auto color = QColor::fromHsvF(0.60 * (1 - value), 0.75, 0.16 + 0.84 * value);
      scene.addRect(left + width * col / cols, top + height * (rows - row - 1) / rows,
                    width / cols + 0.8, height / rows + 0.8, Qt::NoPen, color);
    }
  scene.addRect(left, top, width, height, QPen(QColor("#c6d9e6"), 1), Qt::NoBrush);
  const auto solver = result.value("solver", Json("Field slice"));
  const auto method =
    result.value("method", solver.is_object() ? std::string("Sparse FEM") : solver.get<std::string>());
  QString sliceLabel;
  if (result.contains("slice") && result.at("slice").is_object()) {
    const auto& slice = result.at("slice");
    if (slice.contains("z") && slice.at("z").is_number())
      sliceLabel = " · z=" + number(slice.at("z").get<double>()) + " mm";
    else if (slice.contains("axis")) {
      sliceLabel = " · " + QString::fromStdString(slice.at("axis").get<std::string>()) + " slice";
      if (slice.contains("index") && slice.at("index").is_number_integer())
        sliceLabel += " " + QString::number(slice.at("index").get<int>());
    }
  }
  label(scene,
        QString::fromStdString(method) + " · " + QString::number(cols) + " × " + QString::number(rows) +
          sliceLabel,
        14, 8);
  if (!xs) {
    for (int i = 0; i < 174; ++i) {
      const double f = i / 173.;
      scene.addRect(400, top + 173 - i, 9, 1.3, Qt::NoPen,
                    QColor::fromHsvF(0.60 * (1 - f), 0.75, 0.16 + 0.84 * f));
    }
    label(scene, "Peak " + number(maxAbs) + " " + units, 42, 214);
    label(scene, "log magnitude", 276, 214);
  }
  if (xs && xs->is_array() && !xs->empty())
    label(scene, "x " + number(xs->front().get<double>()) + " → " + number(xs->back().get<double>()), 42,
          214);
  if (ys && ys->is_array() && !ys->empty())
    label(scene, "y " + number(ys->front().get<double>()) + " → " + number(ys->back().get<double>()),
          220, 214);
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

void jobPlot(QGraphicsScene& scene, const Json& data)
{
  label(scene, "Field jobs   /   Input order", 16, 10);
  int i = 0;
  for (const auto& job : data.at("results")) {
    if (i >= 7) {
      label(scene, "More jobs in JSON", 16, 217);
      break;
    }
    const double y = 40 + 24 * i;
    scene.addRect(14, y, 400, 22, Qt::NoPen, QColor(i % 2 == 0 ? "#183848" : "#112c3a"));
    const bool ok = job.at("valid") == true;
    label(scene, QString::fromStdString(job.at("id").get<std::string>()).left(16), 20, y);
    label(scene, QString::fromStdString(job.at("tool").get<std::string>()), 175, y);
    label(scene, ok ? QString::fromStdString(job.at("backend").get<std::string>()) : "Failed", 312, y,
          ok ? "#68e3ce" : "#ff8a73");
    ++i;
  }
}
void motionPlot(QGraphicsScene& scene, const Json& data)
{
  const auto& samples = data.at("samples");
  if (samples.empty()) return;
  const double limit = data.at("uncertaintyMm");
  double peak = 0;
  for (const auto& pose : samples) peak = std::max(peak, pose.at("minimumDistanceMm").get<double>());
  const double max = std::max({peak, 1e-6, limit});
  label(scene, "Sampled distance (mm)   /   Dashed line = allowance", 14, 8);
  scene.addRect(36, 44, 372, 154, QPen(QColor("#476779")), QColor("#102939"));
  const double step = 372. / samples.size();
  for (std::size_t i = 0; i < samples.size(); ++i) {
    const auto& pose = samples[i];
    const double height = std::max(2., 154 * pose.at("minimumDistanceMm").get<double>() / max);
    scene.addRect(36 + (i + 0.08) * step, 198 - height, 0.84 * step, height, Qt::NoPen,
                  QColor(pose.at("valid") == true ? "#43c7b1" : "#fa7b6c"));
  }
  const double y = 198 - 154 * limit / max;
  scene.addLine(36, y, 408, y, QPen(QColor("#ffd182"), 2, Qt::DashLine));
  label(scene, QString("Peak %1 mm").arg(number(peak)), 36, 207);
  label(scene, QString("%1 sampled poses").arg(samples.size()), 248, 207);
}
void assemblyBounds(QGraphicsScene& scene, const Json& result)
{
  const auto& board = result.at("boardBoundsMm");
  const auto& parts = result.at("parts");
  const auto& conflicts = result.at("interferences");
  label(scene, "Assembly bounds   /   Top view", 16, 8);
  double xmin = board.at("min")[0], ymin = board.at("min")[1], xmax = board.at("max")[0],
         ymax = board.at("max")[1];
  for (const auto& part : parts) {
    const auto& b = part.at("boundsMm");
    xmin = std::min(xmin, b.at("min")[0].get<double>());
    ymin = std::min(ymin, b.at("min")[1].get<double>());
    xmax = std::max(xmax, b.at("max")[0].get<double>());
    ymax = std::max(ymax, b.at("max")[1].get<double>());
  }
  const double k = std::min(390 / (xmax - xmin), 166 / (ymax - ymin));
  const auto box = [&](const Json& b, const QColor& color) {
    const double left = 215 + k * (b.at("min")[0].get<double>() - (xmin + xmax) / 2);
    const double top = 120 - k * (b.at("max")[1].get<double>() - (ymin + ymax) / 2);
    scene.addRect(left, top, k * b.at("size")[0].get<double>(), k * b.at("size")[1].get<double>(),
                  QPen(color.lighter(150), 1.2), color);
  };
  box(board, QColor("#146665"));
  for (const auto& part : parts) {
    const bool clash = std::ranges::any_of(conflicts, [&](const Json& row) {
      return row.at("first") == part.at("id") || row.at("second") == part.at("id");
    });
    box(part.at("boundsMm"), QColor(clash ? "#e85b52" : "#ce8944"));
  }
  label(scene, "Board", 16, 217, "#63d5cf");
  label(scene, QString("%1 parts").arg(parts.size()), 132, 217, "#ffbc73");
  label(scene, QString("%1 overlaps").arg(conflicts.size()), 280, 217,
        conflicts.empty() ? "#c8e2ed" : "#ff8277");
}

void zoneMap(QGraphicsScene& scene, const Json& result)
{
  int thermal = result.value("thermalCount", 0);
  if (result.contains("fills")) {
    thermal = 0;
    for (const auto& fill : result.at("fills"))
      if (fill.at("layer") == result.at("layer")) thermal += fill.value("thermalCount", 0);
  }
  Json polygons = result.value("regions", Json::array());
  if ((!polygons.is_array() || polygons.empty()) && result.contains("fills") &&
      result.at("fills").is_array()) {
    polygons = Json::array();
    for (const auto& fill : result.at("fills"))
      if (fill.at("layer") == result.at("layer") && fill.contains("regions") &&
          fill.at("regions").is_array())
        for (const auto& region : fill.at("regions")) polygons.push_back(region);
  }
  const bool artwork = result.contains("artwork");
  if (!polygons.is_array() || (polygons.empty() && !artwork)) return;
  double xmin = std::numeric_limits<double>::infinity(), ymin = xmin;
  double xmax = -xmin, ymax = -xmin;
  for (const auto& polygon : polygons)
    for (const auto& point : polygon) {
      xmin = std::min(xmin, point.at(0).get<double>());
      xmax = std::max(xmax, point.at(0).get<double>());
      ymin = std::min(ymin, point.at(1).get<double>());
      ymax = std::max(ymax, point.at(1).get<double>());
    }
  if (artwork) {
    xmin = 0;
    ymin = 0;
    if (result.contains("boundsMm")) {
      xmin = std::min(0., result.at("boundsMm")[0][0].get<double>());
      ymin = std::min(0., result.at("boundsMm")[0][1].get<double>());
    }
    xmax = xmin + result.at("artwork").at("width").get<double>();
    ymax = ymin + result.at("artwork").at("height").get<double>();
  }
  if (!(xmax > xmin) || !(ymax > ymin)) return;
  const double scale = std::min(360 / (xmax - xmin), 178 / (ymax - ymin));
  const double left = 215 - (xmax - xmin) * scale / 2;
  const double bottom = 228;
  scene.addRect(left - 12, bottom - (ymax - ymin) * scale - 12, (xmax - xmin) * scale + 24,
                (ymax - ymin) * scale + 24, QPen(QColor("#78909c"), 1), QColor("#132c39"));
  QPainterPath path;
  for (const auto& polygon : polygons) {
    if (!polygon.is_array() || polygon.size() < 3) continue;
    for (std::size_t i = 0; i < polygon.size(); ++i) {
      const auto& point = polygon.at(i);
      const QPointF p(left + (point.at(0).get<double>() - xmin) * scale,
                      bottom - (point.at(1).get<double>() - ymin) * scale);
      if (i == 0) path.moveTo(p);
      else path.lineTo(p);
    }
    path.closeSubpath();
  }
  scene.addPath(path, Qt::NoPen, QColor("#b8763b"));
  if (artwork) {
    const auto& art = result.at("artwork");
    const QColor color("#ffc67d");
    for (const auto& stroke : art.at("strokes")) {
      QPainterPath line;
      for (const auto& point : stroke.at("points")) {
        const QPointF p(left + (point[0].get<double>() - xmin) * scale,
                        bottom - (point[1].get<double>() - ymin) * scale);
        if (line.elementCount() == 0) line.moveTo(p);
        else line.lineTo(p);
      }
      scene.addPath(line, QPen(color, stroke.at("width").get<double>() * scale, Qt::SolidLine,
                               Qt::RoundCap, Qt::RoundJoin));
    }
    for (const auto& flash : art.at("flashes")) {
      const double w = scale * flash.value("width", flash.value("diameter", 0.0)),
                   h = scale * flash.value("height", flash.value("diameter", 0.0));
      const QPointF center(left + scale * (flash.at("x").get<double>() - xmin),
                           bottom - scale * (flash.at("y").get<double>() - ymin));
      const QRectF bounds(center.x() - w / 2, center.y() - h / 2, w, h);
      QPainterPath mark;
      if (flash.value("shape", "C") == "R") mark.addRect(bounds);
      else mark.addRoundedRect(bounds, std::min(w, h) / 2, std::min(w, h) / 2);
      const double hole = scale * flash.value("hole", 0.) / 2;
      if (hole > 0) mark.addEllipse(center, hole, hole);
      scene.addPath(mark, Qt::NoPen,
                    flash.value("polarity", "dark") == "clear" ? QColor("#132c39") : color);
    }
    if (result.value("kind", "") == "profile")
      scene.addRect(left, bottom - ymax * scale, xmax * scale, ymax * scale, QPen(color, 1.5));
    label(scene,
          QString("%1 · %2 objects")
            .arg(QString::fromStdString(result.at("fileFunction").get<std::string>()))
            .arg(result.at("objectCount").get<int>()),
          16, 10);
    return;
  }
  label(scene,
        QString("%1 · %2 regions · %3 thermal")
          .arg(result.contains("fills")
                 ? QString("Gerber L%1").arg(result.at("layer").get<int>())
                 : QString::fromStdString(result.value("net", std::string("Copper plane"))))
          .arg(static_cast<qulonglong>(polygons.size()))
          .arg(thermal),
        16, 10);
}

void stackupPlot(QGraphicsScene& scene, const Json& result)
{
  if (!result.contains("layers") || !result.at("layers").is_array() || result.at("layers").empty())
    return;
  double total = 0;
  for (const auto& layer : result.at("layers"))
    if (layer.contains("thicknessMm") && layer.at("thicknessMm").is_number())
      total += layer.at("thicknessMm").get<double>();
  if (!(total > 0)) return;
  const auto& layers = result.at("layers");
  double y = 35;
  std::size_t row = 0;
  for (auto it = layers.rbegin(); it != layers.rend(); ++it) {
    const auto& layer = *it;
    const double thickness = layer.at("thicknessMm").get<double>();
    const auto kind = layer.at("kind").get<std::string>();
    const QColor fill(kind == "copper" ? "#ebaa51" : kind == "soldermask" ? "#54c6a0" : "#34566a");
    const double h = 170 * thickness / total;
    scene.addRect(23, y, 90, h, Qt::NoPen, fill);
    if (row < 8 || (row == 8 && layers.size() == 9)) {
      const double line = 34 + 20.0 * static_cast<double>(row);
      const auto name = QString::fromStdString(layer.at("name").get<std::string>()).left(14);
      const auto material = QString::fromStdString(layer.at("material").get<std::string>()).left(12);
      scene.addRect(128, line + 3, 10, 10, Qt::NoPen, fill);
      label(scene, name + " · " + material + " · " + number(thickness) + " mm", 144, line);
    } else if (row == 8)
      label(scene, QString("+ %1 more layers in JSON").arg(layers.size() - row), 144, 194);
    y += h;
    ++row;
  }
  label(scene,
        QString("Stackup · total %1 mm · %2 layers")
          .arg(number(result.value("boardThicknessMm", total)))
          .arg(result.at("layers").size()),
        16, 8);
  if (result.contains("housingBoundsMm") && !result.at("housingBoundsMm").is_null())
    label(scene, "STEP housing bounds available · see JSON", 17, 222);
}

void maxwellPlot(QGraphicsScene& scene, const Json& result)
{
  const auto& samples = result.at("samples");
  if (samples.size() == 1) {
    const auto& point = samples.front();
    label(scene, number(point.at("frequencyHz")) + " Hz  ·  Z (Ω)", 18, 30);
    label(scene,
          number(point.at("impedanceOhm").at("real")) + " + j " +
            number(point.at("impedanceOhm").at("imag")),
          18, 62);
    label(scene, "S11 " + number(point.at("s11").at("db")) + " dB", 18, 110);
    label(scene, "S21 " + number(point.at("s21").at("db")) + " dB", 18, 140);
    return;
  }
  double const fMin = samples.front().at("frequencyHz").get<double>();
  double const fMax = samples.back().at("frequencyHz").get<double>();
  if (!(fMax > fMin)) return;

  const std::array<const char *, 4> colors{"#ff8b85", "#55dfcb", "#efb35e", "#9caaff"};
  double floorDb = -20;
  for (const auto& sample : samples)
    for (const auto *key : {"s11", "s21"})
      floorDb =
        std::max(-120., std::min(floorDb, 10 * std::floor(sample.at(key).at("db").get<double>() / 10)));
  const std::array<double, 4> mins{floorDb, floorDb, -180, -180}, maxs{0, 0, 180, 180};
  const std::array<QString, 4> titles{"S11 dB", "S21 dB", "S11 phase °", "S21 phase °"};
  const double left = 48, right = 406, plotWidth = right - left;
  for (int panel = 0; panel < 2; ++panel) {
    const double top = panel == 0 ? 25 : 122;
    const double height = 58;
    scene.addRect(left, top, plotWidth, height, QPen(QColor("#526b7a"), 0.8), Qt::NoBrush);
    for (int g = 1; g < 4; ++g) {
      const double gy = top + height * g / 4;
      scene.addLine(left, gy, right, gy, QPen(QColor("#25404e"), 0.8, Qt::DotLine));
    }
    label(scene, panel == 0 ? "0" : "180", 6, top - 3);
    label(scene, number(mins[panel == 0 ? 0 : 2]), 6, top + height - 12);
    for (int curve = 0; curve < 2; ++curve) {
      const int which = panel * 2 + curve;
      const auto stride = std::max<std::size_t>(1, samples.size() / 48);
      QPainterPath path;
      const QColor color(colors[which]);
      for (std::size_t i = 0; i < samples.size(); ++i) {
        const auto& sample = samples.at(i);
        const auto& datum = sample.at(curve == 0 ? "s11" : "s21");
        const double f = sample.at("frequencyHz").get<double>();
        const double v =
          std::clamp(datum.at(panel == 0 ? "db" : "phaseDeg").get<double>(), mins[which], maxs[which]);
        const double x = left + (f - fMin) / (fMax - fMin) * plotWidth;
        const double y = top + height - (v - mins[which]) / (maxs[which] - mins[which]) * height;
        if (i == 0) path.moveTo(x, y);
        else path.lineTo(x, y);
        if (i % stride == 0) scene.addEllipse(x - 2, y - 2, 4, 4, Qt::NoPen, color);
      }
      scene.addPath(path, QPen(color, 1.6));
      label(scene, titles[which], 124 + curve * 102, top - 21, colors[which]);
    }
    const double axisY = top + height + 1;
    label(scene, number(fMin / 1e9) + " GHz", left, axisY);
    label(scene, number(fMax / 1e9) + " GHz", right - 66, axisY);
  }
  const auto& summary = result.at("summary");
  label(scene,
        QString("%1 · cutoff %2 Hz · εr %3 → %4")
          .arg(QString::fromStdString(result.value("mode", std::string("TE10"))),
               number(summary.value("cutoffHz", 0.0)), number(summary.value("erInf", 0.0)),
               number(summary.value("erStatic",
                                    summary.value("erInf", 0.0) + summary.value("deltaEr", 0.0)))),
        14, 227);
}

void modelPlot(QGraphicsScene& scene, const Json& result)
{
  if (!result.contains("model") || !result.at("model").is_object() ||
      !result.at("model").contains("parameters") || !result.at("model").at("parameters").is_object())
    return;
  const auto& parameters = result.at("model").at("parameters");
  std::vector<std::pair<std::string, double>> values;
  for (const auto& [name, value] : parameters.items())
    if (value.is_number()) values.emplace_back(name, value.get<double>());
  if (values.empty()) return;
  std::ranges::sort(values, [](const auto& a, const auto& b) { return a.first < b.first; });
  values.resize(std::min<std::size_t>(values.size(), 8));
  // Model parameters mix physical dimensions. Keep their values in a table.
  label(scene,
        QString("%1 · %2 · %3")
          .arg(QString::fromStdString(result.value("corner", std::string("model"))),
               QString::fromStdString(result.at("model").value("type", std::string("MOS"))),
               QString::fromStdString(result.at("model").value("name", std::string{}))),
        14, 8);
  for (std::size_t i = 0; i < values.size(); ++i) {
    const double y = 37 + i * 24;
    scene.addRect(14, y - 2, 395, 22, Qt::NoPen, QColor(i % 2 == 0 ? "#183544" : "#132c39"));
    label(scene, QString::fromStdString(values[i].first), 24, y, "#66e1ce");
    label(scene, number(values[i].second), 208, y);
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
  if (result.contains("ordered") && result.contains("results")) jobPlot(*scene(), result);
  else if (result.contains("sampling") && result.contains("minimumDistanceMm"))
    motionPlot(*scene(), result);
  else if (result.contains("boardBoundsMm")) assemblyBounds(*scene(), result);
  else if (result.contains("fieldSlice")) fieldSlicePlot(*scene(), result);
  else if (result.contains("potential") && result.at("potential").is_object())
    fieldMap(*scene(), result);
  else if (result.contains("delay") && result.at("delay").is_object()) delayPlot(*scene(), result);
  else if (result.contains("summary") && result.contains("samples") && result.at("samples").is_array() &&
           !result.at("samples").empty() && result.at("samples").front().contains("s11"))
    maxwellPlot(*scene(), result);
  else if (result.contains("corner") && result.contains("model")) modelPlot(*scene(), result);
  else if (result.contains("conductorsByLayer") && result.at("conductorsByLayer").is_array())
    copperPlot(*scene(), result);
  else if ((result.contains("regions") && result.at("regions").is_array()) ||
           (result.contains("fills") && result.at("fills").is_array()))
    zoneMap(*scene(), result);
  else if (result.contains("layers") && result.at("layers").is_array()) stackupPlot(*scene(), result);
  else if (result.contains("samples") && result.at("samples").is_array()) {
    if (!samplesPlot(*scene(), result)) return false;
  } else if (result.contains("ohms")) crossSection(*scene(), result);
  else if ((result.contains("design") && result.at("design").contains("board") &&
            result.at("design").at("board").contains("traces")) ||
           (result.contains("board") && result.at("board").contains("traces")))
    routeMap(*scene(), result);
  else return false;
  scene()->setSceneRect(scene()->itemsBoundingRect().united(QRectF(0, 0, 430, 244)));
  fitInView(scene()->sceneRect(), Qt::KeepAspectRatio);
  return true;
}
}  // namespace scadagent::qt
