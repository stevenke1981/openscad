#include "workbench.h"
#include <qcontainerfwd.h>
#include <qnamespace.h>
#include <qtypes.h>
#include "engineering_plot.h"
#include <QTabWidget>

#include "agent.h"
#include "live/live.h"
#include "studio/studio.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>

#include <exception>
#include <cstddef>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <ios>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace scadagent::qt {
namespace {

QString toolTitle(const QString& tool)
{
  if (tool == "pairroute") return "Differential pair route";
  if (tool == "meander") return "Length tune";
  if (tool == "impedance") return "Controlled impedance";
  if (tool == "reroute") return "Reroute";
  if (tool == "subckt") return "SPICE subcircuit";
  return "Assembly / STEP";
}

QString summarize(const Json& result)
{
  const auto value = [](const Json& field) { return QString::number(field.get<double>(), 'g', 6); };
  QStringList lines;
  for (const auto *key : {"violations", "conflicts"}) {
    if (!result.contains(key) || result.at(key).empty()) continue;
    const auto& list = result.at(key);
    const auto& issue = list.front();
    QStringList parts;
    for (const auto *field : {"type", "placement", "first", "second", "message"})
      if (issue.contains(field) && issue.at(field).is_string())
        parts << QString::fromStdString(issue.at(field).get<std::string>());
    lines << QString("%1 findings · %2").arg(list.size()).arg(parts.join(" · "));
  }
  if (result.contains("metrics")) {
    const auto& m = result.at("metrics");
    lines << QString("P %1 mm    N %2 mm    Δ %3 mm")
               .arg(value(m.at("positiveLength")), value(m.at("negativeLength")), value(m.at("skew")));
    lines << QString("Edge gap %1 mm    %2 vias").arg(value(m.at("gap")), value(m.at("vias")));
  }
  if (result.contains("meander")) {
    const auto& m = result.at("meander");
    lines << QString("%1 → %2 mm    +%3 mm")
               .arg(value(m.at("originalLength")), value(m.at("actualLength")),
                    value(m.at("addedLength")));
    lines
      << QString("%1 periods    Amplitude %2 mm").arg(value(m.at("periods")), value(m.at("amplitude")));
  }
  if (result.contains("metadata")) {
    const auto& m = result.at("metadata");
    lines << QString("%1 attempts    %2 tracks    %3 vias")
               .arg(value(m.at("attemptCount")), value(m.at("traceCount")), value(m.at("viaCount")));
  }
  if (result.contains("changes"))
    lines << QString("%1 changes · %2")
               .arg(result.at("changes").size())
               .arg(result.value("valid", false) ? "Checks passed" : "Check DRC before applying");
  if (result.contains("ohms")) {
    lines << QString("%1 Ω    Width %2 mm").arg(value(result.at("ohms")), value(result.at("width")));
    if (result.contains("target"))
      lines << QString("Target %1 Ω    Error %2%")
                 .arg(value(result.at("target")), value(result.at("errorPercent")));
    lines << "Nominal estimate · uniform cross section";
  }
  if (result.contains("placements")) {
    if (!result.value("backendAvailable", false)) lines << "OCCT unavailable · mapping only";
    else if (result.value("checksPerformed", false))
      lines << QString("%1 parts    %2 drills    %3 conflicts")
                 .arg(result.at("placements").size())
                 .arg(value(result.at("drills")))
                 .arg(result.at("conflicts").size());
    if (result.contains("step")) lines << "STEP readback passed";
  }
  if (result.contains("samples"))
    lines << QString("%1 transient samples · publish to view in Waves").arg(result.at("samples").size());
  else if (result.contains("subcircuits"))
    lines << QString("%1 subcircuits · review ordered pins").arg(result.at("subcircuits").size());
  else if (result.contains("components"))
    lines << QString("%1 expanded components").arg(result.at("components").size());
  return lines.join('\n');
}

Json parseRequest(const std::string& input)
{
  if (input.size() > 1024uz * 1024) throw std::invalid_argument("Request exceeds 1 MiB");
  return Json::parse(input, [](int depth, Json::parse_event_t, Json&) {
    if (depth > 64) throw std::invalid_argument("Input nesting exceeds 64 levels");
    return true;
  });
}

std::filesystem::path localPath(const QString& value)
{
#ifdef _WIN32
  return {value.toStdWString()};
#else
  return std::filesystem::path(value.toStdString());
#endif
}

class Workbench final : public QWidget
{
public:
  Workbench(std::filesystem::path root, QWidget *parent) : QWidget(parent), root_(std::move(root))
  {
    if (!std::filesystem::is_directory(root_))
      throw std::invalid_argument("--root must name an existing directory");
    setObjectName("engineeringWorkbench");
    setMinimumSize(640, 420);
    setFont(QFont("Segoe UI", 10));
    buildUi();
    loadExample();
  }

private:
  void buildUi()
  {
    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(12, 10, 12, 10);
    outer->setSpacing(8);
    auto *top = new QHBoxLayout;
    auto *toolLabel = new QLabel("Engineering tool", this);
    tool_ = new QComboBox(this);
    tool_->setObjectName("engineeringTool");
    for (const auto *name : {"pairroute", "meander", "impedance", "reroute", "subckt", "assembly"})
      tool_->addItem(toolTitle(QString::fromLatin1(name)), QString::fromLatin1(name));
    tool_->setMinimumWidth(190);
    liveProject_ = new QCheckBox("Use current live project", this);
    liveProject_->setObjectName("useLiveProject");
    liveProject_->setToolTip("Inject the current project and revision for project-aware tools.");
    loadButton_ = new QPushButton("Load JSON / SPICE", this);
    loadButton_->setObjectName("loadEngineeringFile");
    top->addWidget(toolLabel);
    top->addWidget(tool_);
    top->addWidget(liveProject_);
    top->addStretch(1);
    top->addWidget(loadButton_);
    outer->addLayout(top);

    auto *body = new QHBoxLayout;
    body->setSpacing(10);
    auto *inputColumn = new QVBoxLayout;
    auto *inputLabel = new QLabel("Editable tool arguments · JSON", this);
    inputLabel->setObjectName("engineeringInputLabel");
    input_ = new QPlainTextEdit(this);
    input_->setObjectName("engineeringInput");
    input_->setLineWrapMode(QPlainTextEdit::NoWrap);
    input_->setFont(QFont("Consolas", 10));
    input_->setMinimumWidth(300);
    inputColumn->addWidget(inputLabel);
    inputColumn->addWidget(input_, 1);
    auto *actionRow = new QHBoxLayout;
    runButton_ = new QPushButton("Run preview", this);
    runButton_->setObjectName("runEngineering");
    applyButton_ = new QPushButton("Apply reviewed", this);
    applyButton_->setObjectName("applyEngineering");
    applyButton_->setEnabled(false);
    actionRow->addWidget(runButton_, 1);
    actionRow->addWidget(applyButton_, 1);
    inputColumn->addLayout(actionRow);
    body->addLayout(inputColumn, 1);

    auto *resultColumn = new QVBoxLayout;
    resultColumn->addWidget(new QLabel("Result summary", this));
    summary_ = new QLabel("Choose a tool and review its example input.", this);
    summary_->setObjectName("engineeringSummary");
    summary_->setWordWrap(true);
    summary_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    summary_->setTextFormat(Qt::PlainText);
    summary_->setMinimumHeight(54);
    resultColumn->addWidget(summary_);
    views_ = new QTabWidget(this);
    plot_ = new EngineeringPlot(views_);
    views_->addTab(plot_, "Geometry");
    output_ = new QPlainTextEdit(this);
    output_->setObjectName("engineeringOutput");
    output_->setReadOnly(true);
    output_->setLineWrapMode(QPlainTextEdit::NoWrap);
    output_->setFont(QFont("Consolas", 9));
    views_->addTab(output_, "JSON");
    resultColumn->addWidget(views_, 1);
    auto *resultActions = new QHBoxLayout;
    publishButton_ = new QPushButton("Publish waveform", this);
    publishButton_->setObjectName("publishWaveform");
    publishButton_->setEnabled(false);
    exportButton_ = new QPushButton("Export STEP…", this);
    exportButton_->setObjectName("exportEngineeringStep");
    exportButton_->setEnabled(false);
    resultActions->addWidget(publishButton_);
    resultActions->addWidget(exportButton_);
    resultColumn->addLayout(resultActions);
    body->addLayout(resultColumn, 1);
    outer->addLayout(body, 1);

    status_ = new QLabel("Ready", this);
    status_->setObjectName("engineeringStatus");
    status_->setTextFormat(Qt::PlainText);
    status_->setWordWrap(true);
    outer->addWidget(status_);

    poll_ = new QTimer(this);
    poll_->setInterval(30);
    connect(poll_, &QTimer::timeout, this, [this] { finishDispatch(); });
    connect(tool_, &QComboBox::currentIndexChanged, this, [this] { loadExample(); });
    connect(input_, &QPlainTextEdit::textChanged, this, [this] {
      clearResult();
      status_->setText("Input changed · run again to refresh the result.");
    });
    connect(liveProject_, &QCheckBox::toggled, this, [this] {
      clearResult();
      status_->setText("Project source changed · run again.");
    });
    connect(loadButton_, &QPushButton::clicked, this, [this] { loadFile(); });
    connect(runButton_, &QPushButton::clicked, this, [this] { runTool(); });
    connect(applyButton_, &QPushButton::clicked, this, [this] { applyPreview(); });
    connect(publishButton_, &QPushButton::clicked, this, [this] { publishWaveform(); });
    connect(exportButton_, &QPushButton::clicked, this, [this] { exportStep(); });
  }

  QString tool() const { return tool_->currentData().toString(); }

  void loadExample()
  {
    if (running_) return;
    try {
      liveProject_->setEnabled(tool() != "subckt" && tool() != "impedance");
      if (!liveProject_->isEnabled()) liveProject_->setChecked(false);
      const Json args = studio::engineeringExample(tool().toStdString());
      const QSignalBlocker blocker(input_);
      input_->setPlainText(QString::fromStdString(args.dump(2)));
      status_->setText("Loaded " + toolTitle(tool()) + " example. Live project injection is optional.");
      clearResult();
    } catch (const std::exception& error) {
      input_->clear();
      setError(QString::fromUtf8(error.what()));
    }
  }

  void clearResult()
  {
    if (running_) return;
    QPalette colors = status_->palette();
    colors.setColor(QPalette::WindowText, palette().color(QPalette::WindowText));
    status_->setPalette(colors);
    result_.reset();
    resultFromLive_ = false;
    output_->clear();
    views_->setTabVisible(0, false);
    summary_->setText("Run the selected tool to inspect a fresh result.");
    applyButton_->setEnabled(false);
    publishButton_->setEnabled(false);
    exportButton_->setEnabled(false);
  }

  void setError(const QString& message)
  {
    status_->setText("Error · " + message);
    auto colors = palette();
    colors.setColor(QPalette::WindowText, colors.color(QPalette::Window).lightness() < 128
                                            ? QColor("#ffb4a6")
                                            : QColor("#963c2c"));
    status_->setPalette(colors);
  }

  void loadFile()
  {
    QFileDialog dialog(this, "Load engineering input");
    dialog.setObjectName("engineeringFileDialog");
    dialog.setFileMode(QFileDialog::ExistingFile);
    dialog.setNameFilter(
      "Engineering inputs (*.json *.cir *.sp *.net *.lib *.sub *.spice);;All files (*)");
    dialog.setOption(QFileDialog::DontUseNativeDialog);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().empty()) return;
    const auto path = localPath(dialog.selectedFiles().front());
    try {
      if (std::filesystem::file_size(path) > 1024uz * 1024)
        throw std::invalid_argument("Input file exceeds 1 MiB");
      std::ifstream stream(path, std::ios::binary);
      if (!stream) throw std::runtime_error("Could not open input file");
      std::string contents((std::istreambuf_iterator<char>(stream)), {});
      if (path.extension() == ".json") {
        const auto parsed = parseRequest(contents);
        if (!parsed.is_object()) throw std::invalid_argument("Input JSON must be an object");
        input_->setPlainText(QString::fromStdString(parsed.dump(2)));
      } else {
        const auto index = tool_->findData(QStringLiteral("subckt"));
        if (index >= 0) tool_->setCurrentIndex(index);
        input_->setPlainText(
          QString::fromStdString(Json{{"action", "inspect"}, {"text", std::move(contents)}}.dump(2)));
      }
      status_->setText("Loaded " + QString::fromStdWString(path.filename().wstring()));
      clearResult();
    } catch (const std::exception& error) {
      setError(QString::fromUtf8(error.what()));
    }
  }

  void runTool()
  {
    if (running_) return;
    try {
      Json args = parseRequest(input_->toPlainText().toStdString());
      if (!args.is_object()) throw std::invalid_argument("Tool arguments must be a JSON object");
      QString const name = tool();
      Json request{{"tool", name.toStdString()}, {"arguments", args}};
      bool fromLive = false;
      liveRevision_ = 0;
      if (name == "subckt" && args.value("action", "") == "simulate") {
        const auto prior = live::scope(root_, {{"action", "read"}});
        scopeRevision_ = prior.is_null() ? 0 : prior.at("revision").get<std::size_t>();
      }
      if (liveProject_->isChecked() &&
          (name == "pairroute" || name == "meander" || name == "reroute" || name == "assembly")) {
        const Json liveState = live::execute(root_, {{"action", "read"}});
        if (!liveState.contains("project") || !liveState.contains("revision"))
          throw std::invalid_argument("No live project is available");
        args["project"] = liveState.at("project");
        if (name != "assembly") args["expectedRevision"] = liveState.at("revision");
        request["arguments"] = args;
        liveRevision_ = liveState.at("revision").get<std::size_t>();
        liveProjectId_ = liveState.at("project").at("id").get<std::string>();
        fromLive = name != "assembly";
      }
      clearResult();
      resultFromLive_ = fromLive;
      running_ = true;
      runButton_->setEnabled(false);
      tool_->setEnabled(false);
      liveProject_->setEnabled(false);
      loadButton_->setEnabled(false);
      input_->setEnabled(false);
      status_->setText("Running " + toolTitle(name) + "…");
      future_ = std::async(std::launch::async,
                           [request = std::move(request)] { return studio::dispatch(request); });
      poll_->start();
    } catch (const std::exception& error) {
      running_ = false;
      runButton_->setEnabled(true);
      tool_->setEnabled(true);
      liveProject_->setEnabled(tool() != "subckt" && tool() != "impedance");
      loadButton_->setEnabled(true);
      input_->setEnabled(true);
      setError(QString::fromUtf8(error.what()));
    }
  }

  void finishDispatch()
  {
    if (!running_ || !future_.valid() ||
        future_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return;
    poll_->stop();
    try {
      result_ = future_.get();
      running_ = false;
      runButton_->setEnabled(true);
      tool_->setEnabled(true);
      liveProject_->setEnabled(tool() != "subckt" && tool() != "impedance");
      loadButton_->setEnabled(true);
      input_->setEnabled(true);
      if (!result_->is_object()) throw std::invalid_argument("Tool returned a non-object result");
      summary_->setText(summarize(*result_));
      const bool plotted = plot_->showResult(*result_);
      views_->setTabVisible(0, plotted);
      views_->setCurrentIndex(plotted ? 0 : 1);
      Json display = *result_;
      for (const auto *key : {"step", "text"})
        if (display.contains(key) && display.at(key).is_string() &&
            (std::string_view(key) == "step" || result_->contains("valid")))
          display[key] = "[omitted from detail view; available through validated export]";
      output_->setPlainText(QString::fromStdString(display.dump(2)));
      const bool valid = result_->contains("valid") && result_->at("valid") == true;
      const bool hasChanges = result_->contains("changes") && result_->at("changes").is_array() &&
                              !result_->at("changes").empty();
      applyButton_->setEnabled(valid && hasChanges && resultFromLive_);
      publishButton_->setEnabled(result_->contains("analysis") && result_->at("analysis") == "tran" &&
                                 result_->contains("samples") && result_->at("samples").is_array() &&
                                 !result_->at("samples").empty());
      exportButton_->setEnabled(valid &&
                                ((result_->contains("step") && result_->at("step").is_string()) ||
                                 (result_->contains("text") && result_->at("text").is_string())));
      const bool hasValidity = result_->contains("valid") && result_->at("valid").is_boolean();
      status_->setText(applyButton_->isEnabled()
                         ? "Valid preview · review the change summary before Apply."
                       : valid       ? "Tool completed · no live project changes to apply."
                       : hasValidity ? "Review tool findings before exporting or publishing."
                                     : "Tool completed. Review the result details.");
    } catch (const std::exception& error) {
      running_ = false;
      runButton_->setEnabled(true);
      tool_->setEnabled(true);
      liveProject_->setEnabled(tool() != "subckt" && tool() != "impedance");
      loadButton_->setEnabled(true);
      input_->setEnabled(true);
      result_.reset();
      resultFromLive_ = false;
      setError(QString::fromUtf8(error.what()));
    }
  }

  void applyPreview()
  {
    if (!result_ || !resultFromLive_ || !result_->contains("changes") || result_->at("valid") != true)
      return;
    try {
      const Json latest = live::execute(root_, {{"action", "read"}});
      if (latest.at("revision").get<std::size_t>() != liveRevision_ ||
          latest.at("project").at("id") != liveProjectId_)
        throw std::invalid_argument("Live project changed after preview. Run the tool again.");
      const Json applied = live::execute(
        root_,
        {{"action", "apply"}, {"expectedRevision", liveRevision_}, {"changes", result_->at("changes")}});
      status_->setText("Applied to live project · revision " +
                       QString::number(applied.at("revision").get<qulonglong>()));
      clearResult();
    } catch (const std::exception& error) {
      setError(QString::fromUtf8(error.what()));
    }
  }

  void publishWaveform()
  {
    if (!result_ || !result_->contains("samples") || !result_->at("samples").is_array() ||
        result_->at("samples").empty())
      return;
    try {
      QString signal;
      const auto& first = result_->at("samples").at(0);
      if (first.contains("voltages") && first.at("voltages").is_object() &&
          !first.at("voltages").empty()) {
        auto node = first.at("voltages").begin().key();
        if (first.at("voltages").contains("out")) node = "out";
        else if (first.at("voltages").size() > 1 && node == "0")
          node = std::next(first.at("voltages").begin()).key();
        signal = "V(" + QString::fromStdString(node) + ")";
      } else if (first.contains("currents") && first.at("currents").is_object() &&
                 !first.at("currents").empty()) {
        const auto part = first.at("currents").begin().key();
        signal = "I(" + QString::fromStdString(part) + ")";
      } else throw std::invalid_argument("Waveform output contains no selectable voltage or current");
      const Json published = live::scope(root_, {{"action", "publish"},
                                                 {"expectedRevision", scopeRevision_},
                                                 {"index", 0},
                                                 {"signal", signal.toStdString()},
                                                 {"result", *result_}});
      publishButton_->setEnabled(false);
      status_->setText("Published waveform · scope revision " +
                       QString::number(published.at("revision").get<qulonglong>()));
    } catch (const std::exception& error) {
      setError(QString::fromUtf8(error.what()));
    }
  }

  void exportStep()
  {
    if (!result_) return;
    if (!result_->contains("valid") || result_->at("valid") != true) return;
    const Json *step = nullptr;
    if (result_->contains("step") && result_->at("step").is_string()) step = &result_->at("step");
    else if (result_->contains("text") && result_->at("text").is_string() &&
             result_->contains("valid") && result_->at("valid") == true)
      step = &result_->at("text");
    if (!step) return;
    QFileDialog dialog(this, "Export STEP model");
    dialog.setObjectName("workbenchStepDialog");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilter("STEP models (*.step *.stp)");
    dialog.setDefaultSuffix("step");
    dialog.setOption(QFileDialog::DontUseNativeDialog);
    if (dialog.exec() != QDialog::Accepted || dialog.selectedFiles().empty()) return;
    const auto path = localPath(dialog.selectedFiles().front());
    try {
      QFile file(QString::fromStdWString(path.wstring()));
      if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        throw std::runtime_error("Export requires a new writable path; existing files are preserved.");
      const auto& bytes = step->get_ref<const std::string&>();
      if (file.write(bytes.data(), static_cast<qint64>(bytes.size())) !=
          static_cast<qint64>(bytes.size())) {
        file.close();
        QFile::remove(file.fileName());
        throw std::runtime_error("STEP export could not write the complete model.");
      }
      if (!file.flush()) {
        file.close();
        QFile::remove(file.fileName());
        throw std::runtime_error("STEP export could not flush the complete model");
      }
      file.close();
      status_->setText("Exported STEP · " + QString::fromStdWString(path.filename().wstring()));
    } catch (const std::exception& error) {
      setError(QString::fromUtf8(error.what()));
    }
  }

  std::filesystem::path root_;
  QComboBox *tool_ = nullptr;
  QCheckBox *liveProject_ = nullptr;
  QPushButton *loadButton_ = nullptr;
  QPushButton *runButton_ = nullptr;
  QPushButton *applyButton_ = nullptr;
  QPushButton *publishButton_ = nullptr;
  QPushButton *exportButton_ = nullptr;
  QPlainTextEdit *input_ = nullptr;
  QPlainTextEdit *output_ = nullptr;
  QLabel *summary_ = nullptr;
  QTabWidget *views_ = nullptr;
  EngineeringPlot *plot_ = nullptr;
  std::size_t scopeRevision_ = 0;
  QLabel *status_ = nullptr;
  QTimer *poll_ = nullptr;
  std::future<Json> future_;
  std::optional<Json> result_;
  bool running_ = false;
  bool resultFromLive_ = false;
  std::size_t liveRevision_ = 0;
  std::string liveProjectId_;
};

}  // namespace

QWidget *makeWorkbench(std::filesystem::path root, QWidget *parent)
{
  return new Workbench(std::move(root), parent);
}

}  // namespace scadagent::qt
