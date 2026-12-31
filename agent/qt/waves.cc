#include "waves.h"
#include <QtCore/qnamespace.h>
#include <QtWidgets/qdialog.h>
#include <QtCore/qtypes.h>

#include "agent.h"
#include "live/live.h"

#include <QApplication>
#include <QComboBox>
#include <QDateTime>
#include <QFileDialog>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSlider>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace scadagent::qt {
namespace {

struct SignalData {
  QString key;
  QString unit;
  std::vector<double> values;
};

struct WaveData {
  Json source;
  bool dc = false;
  double axisSign = 1;
  std::vector<double> times;
  std::vector<SignalData> channels;
  std::size_t revision = 0;
  std::size_t cursor = 0;
  QString selected;
};

double finite(const Json& value, const std::string& field)
{
  if (!value.is_number()) throw std::invalid_argument(field + " must be numeric");
  const double number = value.get<double>();
  if (!std::isfinite(number)) throw std::invalid_argument(field + " must be finite");
  return number;
}

WaveData parseWave(Json document)
{
  if (!document.is_object() ||
      (document.value("analysis", std::string()) != "tran" &&
       !(document.at("analysis") == "dc" && document.value("sweepUnit", "") == "V")) ||
      !document.contains("samples") || !document.at("samples").is_array() ||
      document.at("samples").size() < 2 || document.at("samples").size() > 100'000)
    throw std::invalid_argument("Expected transient or DC voltage sweep JSON with 2-100000 samples");

  WaveData output;
  output.source = std::move(document);
  const auto& samples = output.source.at("samples");
  output.dc = output.source.at("analysis") == "dc";
  const auto *axis = output.dc ? "sweep" : "time";
  // Keep the search coordinate increasing, including negative-going gate sweeps.
  if (output.dc && samples[1].at(axis) < samples[0].at(axis)) output.axisSign = -1;
  output.times.reserve(samples.size());
  std::map<std::string, SignalData> channelMap;
  for (std::size_t i = 0; i < samples.size(); ++i) {
    const auto& sample = samples.at(i);
    if (!sample.is_object() || !sample.contains(axis) || !sample.contains("voltages") ||
        !sample.contains("currents") || !sample.at("voltages").is_object() ||
        !sample.at("currents").is_object())
      throw std::invalid_argument("Each waveform sample needs an axis value, voltages, and currents");
    const double time = output.axisSign * finite(sample.at(axis), axis);
    if (i > 0 && time <= output.times.back()) throw std::invalid_argument("Invalid waveform axis order");
    output.times.push_back(time);
    for (const auto& [key, value] : sample.at("voltages").items()) {
      const std::string signal = "V(" + key + ")";
      auto& destination = channelMap[signal];
      destination.key = QString::fromStdString(signal);
      destination.unit = "V";
      destination.values.push_back(finite(value, signal));
    }
    for (const auto& [key, value] : sample.at("currents").items()) {
      const std::string signal = "I(" + key + ")";
      auto& destination = channelMap[signal];
      destination.key = QString::fromStdString(signal);
      destination.unit = "A";
      destination.values.push_back(finite(value, signal));
    }
  }
  if (channelMap.empty()) throw std::invalid_argument("Waveform samples contain no signals");
  for (auto& [name, signal] : channelMap) {
    (void)name;
    if (signal.values.size() != output.times.size())
      throw std::invalid_argument("Every signal must contain a value for every sample");
    output.channels.push_back(std::move(signal));
  }
  if (output.source.contains("revision") && output.source.at("revision").is_number_integer()) {
    const auto revision = output.source.at("revision").get<std::int64_t>();
    if (revision >= 0) output.revision = static_cast<std::size_t>(revision);
  }
  if (output.source.contains("index") && output.source.at("index").is_number_integer()) {
    const auto index = output.source.at("index").get<std::int64_t>();
    if (index >= 0) output.cursor = std::min(static_cast<std::size_t>(index), output.times.size() - 1);
  }
  if (output.source.contains("signal") && output.source.at("signal").is_string())
    output.selected = QString::fromStdString(output.source.at("signal").get<std::string>());
  if (output.selected.isEmpty()) output.selected = output.channels.front().key;
  if (std::ranges::none_of(output.channels,
                           [&](const SignalData& item) { return item.key == output.selected; }))
    output.selected = output.channels.front().key;
  return output;
}

Json loadJson(const std::filesystem::path& path)
{
  const auto status = std::filesystem::symlink_status(path);
  if (!std::filesystem::is_regular_file(status))
    throw std::invalid_argument("Select a regular waveform JSON file");
  if (std::filesystem::file_size(path) > 16uz * 1024 * 1024)
    throw std::invalid_argument("Waveform JSON exceeds 16 MiB");
  std::ifstream stream(path, std::ios::binary);
  if (!stream) throw std::runtime_error("Could not open waveform JSON");
  return Json::parse(stream, [](int depth, Json::parse_event_t, Json&) {
    if (depth > 64) throw std::invalid_argument("Waveform JSON exceeds 64 levels");
    return true;
  });
}

QString formatNumber(double value)
{
  if (value == 0) return QStringLiteral("0");
  const double magnitude = std::abs(value);
  if (magnitude >= 1e4 || magnitude < 1e-3) return QString::number(value, 'e', 3);
  return QString::number(value, 'g', 4);
}

QString formatTime(double time)
{
  if (std::abs(time) >= 1.0) return formatNumber(time) + " s";
  if (std::abs(time) >= 1e-3) return formatNumber(time * 1e3) + " ms";
  if (std::abs(time) >= 1e-6) return formatNumber(time * 1e6) + " µs";
  if (std::abs(time) >= 1e-9) return formatNumber(time * 1e9) + " ns";
  return formatNumber(time * 1e12) + " ps";
}

class WavePlot final : public QWidget
{
public:
  explicit WavePlot(QWidget *parent = nullptr) : QWidget(parent)
  {
    setObjectName("wavePlot");
    setMinimumSize(480, 320);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);
    setAccessibleName("Transient waveform plot");
  }

  void setData(const WaveData *data)
  {
    data_ = data;
    update();
  }
  void setSignal(const QString& signal)
  {
    selected_ = signal;
    update();
  }
  void setZoom(int zoom)
  {
    zoom_ = std::clamp(zoom, 1, 16);
    update();
  }
  void setScroll(int value)
  {
    scroll_ = std::clamp(value, 0, 1000);
    update();
  }
  void onCursor(std::function<void(std::size_t)> callback) { cursorCallback_ = std::move(callback); }

  std::pair<double, double> timeRange() const
  {
    const double firstTime = data_->times.front();
    const double total = data_->times.back() - firstTime;
    const double visible = total / static_cast<double>(zoom_);
    double start = firstTime + (total - visible) * static_cast<double>(scroll_) / 1000.0;
    double stop = start + visible;
    const auto first = std::ranges::lower_bound(data_->times, start);
    const auto after = std::ranges::upper_bound(data_->times, stop);
    if (std::distance(first, after) < 2) {
      auto anchor = static_cast<std::size_t>(std::distance(data_->times.begin(), first));
      if (anchor >= data_->times.size()) anchor = data_->times.size() - 1;
      start = data_->times[anchor == 0 ? 0 : anchor - 1];
      stop = data_->times[std::min(anchor + 1, data_->times.size() - 1)];
      if (stop <= start) {
        start = data_->times[data_->times.size() - 2];
        stop = data_->times.back();
      }
    }
    return {start, stop};
  }

protected:
  void paintEvent(QPaintEvent *) override
  {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const auto colors = palette();
    const QColor surface = colors.color(QPalette::Base);
    const QColor ink = colors.color(QPalette::Text);
    const QColor gridColor = colors.color(QPalette::Mid);
    const QColor accent = colors.color(QPalette::Highlight);
    painter.fillRect(rect(), surface);
    const QRectF plot(126, 42, std::max(1, width() - 154), std::max(1, height() - 100));
    painter.setPen(QPen(gridColor, 1));
    painter.drawRect(plot);
    if (!data_ || data_->times.size() < 2) {
      painter.setPen(ink);
      painter.drawText(plot, Qt::AlignCenter, "Waiting for waveform data");
      return;
    }
    const auto signal = std::ranges::find_if(
      data_->channels, [&](const SignalData& item) { return item.key == selected_; });
    if (signal == data_->channels.end()) return;

    const auto [start, stop] = timeRange();
    const double visible = stop - start;
    double low = std::numeric_limits<double>::infinity();
    double high = -std::numeric_limits<double>::infinity();
    for (std::size_t i = 0; i < data_->times.size(); ++i) {
      if (data_->times[i] < start || data_->times[i] > stop) continue;
      low = std::min(low, signal->values[i]);
      high = std::max(high, signal->values[i]);
    }
    if (!std::isfinite(low) || !std::isfinite(high)) {
      low = signal->values.front();
      high = signal->values.back();
    }
    if (std::abs(high - low) < 1e-15) {
      const double pad = std::max(1e-6, std::abs(high) * 0.1);
      low -= pad;
      high += pad;
    } else {
      const double pad = (high - low) * 0.08;
      low -= pad;
      high += pad;
    }

    painter.setFont(QFont("Segoe UI", 9));
    painter.setPen(QPen(gridColor, 1));
    for (int grid = 0; grid <= 5; ++grid) {
      const double ratio = static_cast<double>(grid) / 5.0;
      const double y = plot.bottom() - ratio * plot.height();
      painter.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
      painter.setPen(ink);
      painter.drawText(QRectF(32, y - 10, 86, 20), Qt::AlignRight | Qt::AlignVCenter,
                       formatNumber(low + ratio * (high - low)));
      painter.setPen(QPen(gridColor, 1));
      const double time = start + ratio * visible;
      const double x = plot.left() + ratio * plot.width();
      painter.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
      painter.setPen(ink);
      painter.drawText(QRectF(x - 42, plot.bottom() + 7, 84, 20), Qt::AlignHCenter,
                       data_->dc ? formatNumber(time * data_->axisSign) + " V" : formatTime(time));
      painter.setPen(QPen(gridColor, 1));
    }

    const auto xFor = [&](double value) {
      return plot.left() + (value - start) / visible * plot.width();
    };
    const auto yFor = [&](double value) {
      return plot.bottom() - (value - low) / (high - low) * plot.height();
    };
    QPainterPath path;
    bool started = false;
    for (std::size_t i = 0; i < data_->times.size(); ++i) {
      const double time = data_->times[i];
      if (time < start || time > stop) continue;
      const QPointF point(xFor(time), yFor(signal->values[i]));
      if (!started) {
        path.moveTo(point);
        started = true;
      } else path.lineTo(point);
    }
    painter.setPen(QPen(accent, 2.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
    painter.setBrush(Qt::NoBrush);
    painter.drawPath(path);

    const std::size_t index = std::min(data_->cursor, data_->times.size() - 1);
    const double cursorTime = data_->times[index];
    if (cursorTime >= start && cursorTime <= stop) {
      const QPointF cursorPoint(xFor(cursorTime), yFor(signal->values[index]));
      painter.setPen(QPen(QColor("#f2a65a"), 1.5, Qt::DashLine));
      painter.drawLine(QPointF(cursorPoint.x(), plot.top()), QPointF(cursorPoint.x(), plot.bottom()));
      painter.setPen(QPen(QColor("#f2a65a"), 1));
      painter.setBrush(QColor("#fff2d8"));
      painter.drawEllipse(cursorPoint, 4, 4);
    }
    painter.setPen(ink);
    painter.setFont(QFont("Segoe UI", 12, QFont::DemiBold));
    painter.drawText(QRectF(plot.left(), 6, plot.width(), 25), Qt::AlignCenter,
                     selected_ + " [" + signal->unit + "]");
    painter.save();
    painter.translate(16, plot.center().y());
    painter.rotate(-90);
    painter.drawText(QRectF(-plot.height() / 2, -12, plot.height(), 22), Qt::AlignCenter,
                     "Signal [" + signal->unit + "]");
    painter.restore();
    painter.drawText(QRectF(plot.left(), height() - 25, plot.width(), 20), Qt::AlignCenter,
                     data_->dc ? "Source voltage" : "Time");
  }

  void mouseReleaseEvent(QMouseEvent *event) override
  {
    if (event->button() == Qt::LeftButton && data_ && data_->times.size() > 1 && cursorCallback_) {
      const QRectF plot(126, 42, std::max(1, width() - 154), std::max(1, height() - 100));
      const double x = std::clamp(event->position().x(), plot.left(), plot.right());
      const auto [start, stop] = timeRange();
      const double visible = stop - start;
      const double time = start + (x - plot.left()) / plot.width() * visible;
      const auto found = std::ranges::lower_bound(data_->times, time);
      auto index = static_cast<std::size_t>(std::distance(data_->times.begin(), found));
      if (index == data_->times.size() ||
          (index > 0 && std::abs(data_->times[index - 1] - time) < std::abs(data_->times[index] - time)))
        --index;
      cursorCallback_(index);
    }
    QWidget::mouseReleaseEvent(event);
  }

  void keyPressEvent(QKeyEvent *event) override
  {
    if (data_ && data_->times.size() > 1 && cursorCallback_) {
      std::size_t index = std::min(data_->cursor, data_->times.size() - 1);
      if (event->key() == Qt::Key_Left && index > 0) index--;
      else if (event->key() == Qt::Key_Right && index + 1 < data_->times.size()) index++;
      else if (event->key() == Qt::Key_Home) index = 0;
      else if (event->key() == Qt::Key_End) index = data_->times.size() - 1;
      else {
        QWidget::keyPressEvent(event);
        return;
      }
      cursorCallback_(index);
      event->accept();
      return;
    }
    QWidget::keyPressEvent(event);
  }

private:
  const WaveData *data_ = nullptr;
  QString selected_;
  int zoom_ = 1;
  int scroll_ = 0;
  std::function<void(std::size_t)> cursorCallback_;
};

class Waves final : public QWidget
{
public:
  Waves(std::filesystem::path root, QWidget *parent)
    : QWidget(parent),
      root_(std::move(root)),
      livePath_(root_ / ".openscad-scope.json"),
      sourcePath_(livePath_)
  {
    if (!std::filesystem::is_directory(root_))
      throw std::invalid_argument("--root must name an existing directory");
    setObjectName("wavesWorkspace");
    setMinimumSize(640, 420);
    setFont(QFont("Segoe UI", 10));
    QPalette colors = palette();
    colors.setColor(QPalette::Window, QColor("#111921"));
    colors.setColor(QPalette::WindowText, QColor("#e3ebf2"));
    colors.setColor(QPalette::Base, QColor("#0e171f"));
    colors.setColor(QPalette::Text, QColor("#e3ebf2"));
    colors.setColor(QPalette::Button, QColor("#1e2b37"));
    colors.setColor(QPalette::ButtonText, QColor("#e3ebf2"));
    colors.setColor(QPalette::Mid, QColor("#2b3946"));
    colors.setColor(QPalette::Highlight, QColor("#6de4bf"));
    colors.setColor(QPalette::HighlightedText, QColor("#10212a"));
    setPalette(colors);
    setAutoFillBackground(true);
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(14, 12, 14, 12);
    outer->setSpacing(8);
    auto *controls = new QVBoxLayout;
    auto *sourceRow = new QHBoxLayout;
    auto *load = new QPushButton("Load waveform JSON", this);
    load->setObjectName("openWaveform");
    auto *follow = new QPushButton("Follow live scope", this);
    follow->setObjectName("followWaveform");
    signalSelector_ = new QComboBox(this);
    signalSelector_->setObjectName("waveSignal");
    signalSelector_->setMinimumWidth(180);
    zoom_ = new QSlider(Qt::Horizontal, this);
    zoom_->setObjectName("waveZoom");
    zoom_->setRange(1, 16);
    zoom_->setValue(1);
    zoom_->setMinimumWidth(120);
    zoom_->setMaximumWidth(240);
    scroll_ = new QSlider(Qt::Horizontal, this);
    scroll_->setObjectName("waveScroll");
    scroll_->setRange(0, 1000);
    scroll_->setMinimumWidth(120);
    scroll_->setMaximumWidth(240);
    sourceRow->addWidget(load);
    sourceRow->addWidget(follow);
    sourceRow->addWidget(signalSelector_, 1);
    auto *scaleRow = new QHBoxLayout;
    scaleRow->setSpacing(8);
    scaleRow->addWidget(new QLabel("Zoom", this));
    scaleRow->addWidget(zoom_, 1);
    scaleRow->addSpacing(8);
    scaleRow->addWidget(new QLabel("View range", this));
    scaleRow->addWidget(scroll_, 1);
    controls->addLayout(sourceRow);
    controls->addLayout(scaleRow);
    outer->addLayout(controls);
    plot_ = new WavePlot(this);
    outer->addWidget(plot_, 1);
    status_ = new QLabel("Waiting for .openscad-scope.json", this);
    status_->setObjectName("waveStatus");
    cursor_ = new QLabel("Cursor · —", this);
    cursor_->setObjectName("waveCursor");
    status_->setTextFormat(Qt::PlainText);
    cursor_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    outer->addWidget(status_);
    outer->addWidget(cursor_);

    connect(load, &QPushButton::clicked, this, [this] { openFile(); });
    connect(follow, &QPushButton::clicked, this, [this] { followLive(); });
    connect(signalSelector_, &QComboBox::currentIndexChanged, this, [this](int index) {
      if (index < 0 || !data_) return;
      data_->selected = signalSelector_->itemData(index).toString();
      plot_->setSignal(data_->selected);
      updateCursorText();
      publishSelection();
    });
    connect(zoom_, &QSlider::valueChanged, this, [this](int value) {
      plot_->setZoom(value);
      plot_->update();
    });
    connect(scroll_, &QSlider::valueChanged, this, [this](int value) {
      plot_->setScroll(value);
      plot_->update();
    });
    plot_->onCursor([this](std::size_t index) {
      if (!data_) return;
      data_->cursor = std::min(index, data_->times.size() - 1);
      plot_->update();
      updateCursorText();
      publishSelection();
    });

    timer_ = new QTimer(this);
    timer_->setObjectName("waveReloadTimer");
    timer_->setInterval(250);
    connect(timer_, &QTimer::timeout, this, [this] { pollFile(); });
    timer_->start();
    pollFile(true);
  }

private:
  void openFile()
  {
    QFileDialog dialog(this, "Load saved waveform JSON");
    dialog.setObjectName("waveFileDialog");
    dialog.setFileMode(QFileDialog::ExistingFile);
    dialog.setNameFilter("Waveform JSON (*.json)");
    dialog.setOption(QFileDialog::DontUseNativeDialog);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().empty()) return;
    loadPath(std::filesystem::path(dialog.selectedFiles().front().toStdWString()), false);
  }

  void followLive()
  {
    sourcePath_ = livePath_;
    followsLive_ = true;
    plot_->setData(nullptr);
    data_.reset();
    signalSelector_->clear();
    cursor_->clear();
    lastWrite_.reset();
    pollFile(true);
  }

  void pollFile(bool force = false)
  {
    std::error_code error;
    const auto status = std::filesystem::symlink_status(sourcePath_, error);
    if (error || !std::filesystem::is_regular_file(status)) {
      if (followsLive_)
        status_->setText("Waiting for live waveform · " + QString::fromStdWString(livePath_.wstring()));
      return;
    }
    const auto stamp = std::filesystem::last_write_time(sourcePath_, error);
    if (error) return;
    if (!followsLive_) {
      if (!force && lastWrite_ && stamp == *lastWrite_) return;
      loadPath(sourcePath_, false, stamp);
      return;
    }
    try {
      const Json shared = live::scope(root_, {{"action", "read"}});
      if (shared.is_null()) {
        status_->setText("Waiting for live waveform · " + QString::fromStdWString(livePath_.wstring()));
        return;
      }
      if (!force && data_ && shared.at("revision") == data_->revision) return;
      acceptWave(parseWave(shared), true, livePath_, stamp);
    } catch (const std::exception& exception) {
      status_->setText("Live waveform not loaded · " + QString::fromUtf8(exception.what()));
    }
  }

  void loadPath(const std::filesystem::path& path, bool live,
                std::optional<std::filesystem::file_time_type> stamp = std::nullopt)
  {
    try {
      WaveData parsed = parseWave(loadJson(path));
      if (!live) {
        sourcePath_ = path;
        followsLive_ = false;
      }
      if (!stamp) stamp = std::filesystem::last_write_time(path);
      acceptWave(std::move(parsed), live, path, *stamp);
    } catch (const std::exception& error) {
      status_->setText("Waveform not loaded · " + QString::fromUtf8(error.what()));
    }
  }

  void acceptWave(WaveData parsed, bool live, const std::filesystem::path& path,
                  std::filesystem::file_time_type stamp)
  {
    if (data_ && data_->dc != parsed.dc) {
      zoom_->setValue(zoom_->minimum());
      scroll_->setValue(scroll_->minimum());
    }
    const auto& current = data_.emplace(std::move(parsed));
    lastWrite_ = stamp;
    populateSignals();
    plot_->setData(&current);
    plot_->setSignal(current.selected);
    updateCursorText();
    status_->setText((live ? "Live scope · revision " : "Loaded · ") +
                     (live ? QString::number(static_cast<qulonglong>(current.revision))
                           : QString::fromStdWString(path.filename().wstring())) +
                     QStringLiteral(" · ") +
                     QString::number(static_cast<qulonglong>(current.times.size())) + " samples");
  }

  void populateSignals()
  {
    const QSignalBlocker blocker(signalSelector_);
    signalSelector_->clear();
    if (!data_) return;
    int selected = 0;
    for (int i = 0; std::cmp_less(i, data_->channels.size()); ++i) {
      const auto& signal = data_->channels[static_cast<std::size_t>(i)];
      signalSelector_->addItem(signal.key + " [" + signal.unit + "]", signal.key);
      if (signal.key == data_->selected) selected = i;
    }
    signalSelector_->setCurrentIndex(selected);
  }

  void updateCursorText()
  {
    if (!data_ || data_->channels.empty()) return;
    const auto signal = std::ranges::find_if(
      data_->channels, [&](const SignalData& item) { return item.key == data_->selected; });
    if (signal == data_->channels.end()) return;
    const auto index = std::min(data_->cursor, data_->times.size() - 1);
    cursor_->setText("Cursor · " +
                     (data_->dc ? formatNumber(data_->times[index] * data_->axisSign) + " V"
                                : formatTime(data_->times[index])) +
                     " · " + signal->key + " = " + formatNumber(signal->values[index]) + " " +
                     signal->unit);
  }

  void publishSelection()
  {
    if (!followsLive_ || !data_) return;
    try {
      Json update = live::scope(root_, {{"action", "select"},
                                        {"expectedRevision", data_->revision},
                                        {"index", data_->cursor},
                                        {"signal", data_->selected.toStdString()}});
      acceptWave(parseWave(std::move(update)), true, livePath_,
                 std::filesystem::last_write_time(livePath_));
    } catch (const std::exception& error) {
      status_->setText("Live scope update failed · " + QString::fromUtf8(error.what()));
      lastWrite_.reset();
    }
  }

  std::filesystem::path root_;
  std::filesystem::path livePath_;
  std::filesystem::path sourcePath_;
  std::optional<std::filesystem::file_time_type> lastWrite_;
  std::optional<WaveData> data_;
  bool followsLive_ = true;
  QComboBox *signalSelector_ = nullptr;
  QSlider *zoom_ = nullptr;
  QSlider *scroll_ = nullptr;
  WavePlot *plot_ = nullptr;
  QLabel *status_ = nullptr;
  QLabel *cursor_ = nullptr;
  QTimer *timer_ = nullptr;
};

}  // namespace

QWidget *makeWaves(const std::filesystem::path& root, QWidget *parent)
{
  return new Waves(root, parent);
}

}  // namespace scadagent::qt
