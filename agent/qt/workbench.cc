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
#include <QPalette>
#include <QPushButton>
#include <QSignalBlocker>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <exception>
#include <cstddef>
#include <chrono>
#include <cstdlib>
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
  if (tool == "vias") return "Via transitions";
  if (tool == "delay") return "Pair delay match";
  if (tool == "field") return "Electric field";
  if (tool == "dense") return "Dense routing";
  if (tool == "bsim") return "BSIM transistor";
  if (tool == "copper") return "3D copper check";
  if (tool == "maxwell") return "Waveguide / TEM dispersion";
  if (tool == "compact") return "Compact BSIM circuit";
  if (tool == "pdk") return "PDK model selection";
  if (tool == "hdi") return "HDI project route";
  if (tool == "escape") return "BGA escape routing";
  if (tool == "zones") return "Copper zones / thermal relief";
  if (tool == "stackup") return "Material stackup / STEP";
  if (tool == "fdtd") return "FDTD field solver";
  if (tool == "fem") return "FEM field solver";
  if (tool == "mos") return "Native MOS sweep";
  if (tool == "process") return "Process model selection";
  if (tool == "fanout") return "BGA fanout";
  if (tool == "planes") return "Copper planes / Gerber";
  if (tool == "finish") return "Finished stackup / STEP";
  if (tool == "boardem") return "Board EM preview";
  if (tool == "gpufdtd") return "GPU FDTD preview";
  if (tool == "sparsefem") return "Sparse FEM solver";
  if (tool == "bsimdc") return "BSIM DC sweep";
  if (tool == "foundry") return "Foundry model selection";
  if (tool == "globalroute") return "Global board route";
  if (tool == "x2") return "Gerber X2 export";
  if (tool == "dfm") return "Design for manufacturing";
  if (tool == "cam") return "Gerber X2 readback";
  if (tool == "multigpu") return "Multi-GPU field sweep";
  if (tool == "motion") return "Motion and tolerance";
  if (tool == "wholeboard") return "Whole-board reroute";
  if (tool == "partition") return "Spatial field partitions";
  if (tool == "powerboard") return "USB-C power board";
  if (tool == "filterboard") return "RC filter board";
  if (tool == "bga") return "BGA breakout";
  if (tool == "ecadfit") return "ECAD mechanical fit / STEP";
  if (tool == "pairroute") return "Differential pair route";
  if (tool == "meander") return "Length tune";
  if (tool == "impedance") return "Controlled impedance";
  if (tool == "reroute") return "Reroute";
  if (tool == "subckt") return "SPICE subcircuit";
  if (tool == "assembly") return "Assembly / STEP";
  return tool;
}

bool usesProject(const QString& tool)
{
  return tool == "pairroute" || tool == "vias" || tool == "delay" || tool == "dense" ||
         tool == "copper" || tool == "meander" || tool == "reroute" || tool == "assembly" ||
         tool == "hdi" || tool == "stackup" || tool == "zones" || tool == "planes" || tool == "finish" ||
         tool == "boardem" || tool == "x2" || tool == "dfm" || tool == "motion" || tool == "ecadfit";
}

std::filesystem::path localPath(const QString& value);

std::filesystem::path ngspiceExecutable()
{
  if (const char *configured = std::getenv("NGSPICE_BIN"); configured && *configured)
    return {configured};
#ifdef _WIN32
  for (const auto *program : {"ngspice_con.exe", "ngspice.exe", "ngspice"}) {
#else
  for (const auto *program : {"ngspice"}) {
#endif
    const auto found = QStandardPaths::findExecutable(QString::fromLatin1(program));
    if (!found.isEmpty()) return localPath(found);
  }
  return {};
}

QString summarize(const Json& result)
{
  const auto value = [](const Json& field) {
    if (!field.is_number()) return QStringLiteral("—");
    return QString::number(field.get<double>(), 'g', 6);
  };
  const auto metric = [&](const Json& object, const char *key) {
    return object.is_object() && object.contains(key) ? value(object.at(key)) : QStringLiteral("—");
  };
  QStringList lines;
  for (const auto *key : {"violations", "issues", "conflicts", "clearanceConflicts", "housingConflicts",
                          "interferences"}) {
    if (!result.contains(key) || result.at(key).empty()) continue;
    const auto& list = result.at(key);
    const auto& issue = list.front();
    QStringList parts;
    for (const auto *field : {"type", "code", "id", "placement", "first", "second", "message"})
      if (issue.contains(field) && issue.at(field).is_string())
        parts << QString::fromStdString(issue.at(field).get<std::string>());
    lines << QString("%1 findings · %2").arg(list.size()).arg(parts.join(" · "));
  }
  if (result.contains("backendAvailable") && result.at("backendAvailable") == false)
    lines << "OCCT unavailable · mapping and validation only";
  if (result.contains("metrics") && result.at("metrics").is_object()) {
    const auto& m = result.at("metrics");
    lines << QString("P %1 mm    N %2 mm    Δ %3 mm")
               .arg(metric(m, "positiveLength"), metric(m, "negativeLength"), metric(m, "skew"));
    lines << QString("Edge gap %1 mm    %2 vias").arg(metric(m, "gap"), metric(m, "vias"));
  }
  if (result.contains("meander")) {
    const auto& m = result.at("meander");
    lines << QString("%1 → %2 mm    +%3 mm")
               .arg(metric(m, "originalLength"), metric(m, "actualLength"), metric(m, "addedLength"));
    lines << QString("%1 periods    Amplitude %2 mm").arg(metric(m, "periods"), metric(m, "amplitude"));
  }
  if (result.contains("metadata") && result.at("metadata").is_object()) {
    const auto& m = result.at("metadata");
    if (m.value("hdi", false))
      lines << QString("Fanout %1 · %2 routed tracks · %3 new vias")
                 .arg(metric(m, "escapeViaCount"), metric(m, "routingTraceCount"),
                      metric(m, "routingViaCount"));
    if (m.contains("attemptCount"))
      lines << QString("%1 attempts    %2 tracks    %3 vias")
                 .arg(metric(m, "attemptCount"), metric(m, "traceCount"), metric(m, "viaCount"));
    else if (m.contains("traceCount"))
      lines << QString("%1 tracks    %2 vias").arg(metric(m, "traceCount"), metric(m, "viaCount"));
    if (m.contains("nets") && m.at("nets").is_array()) {
      lines << QString("%1 routed nets    %2 search cells    %3 spatial checks")
                 .arg(static_cast<qulonglong>(m.at("nets").size()))
                 .arg(metric(m, "cells"))
                 .arg(metric(m, "spatialChecks"));
    }
  }
  if (result.contains("delay") && result.at("delay").is_object()) {
    const auto& d = result.at("delay");
    const double p = d.contains("positive") ? d.at("positive").value("totalDelayPs", 0.0) : 0.0;
    const double n = d.contains("negative") ? d.at("negative").value("totalDelayPs", 0.0) : 0.0;
    lines << QString("P %1 ps    N %2 ps").arg(QString::number(p, 'g', 6), QString::number(n, 'g', 6));
    lines << QString("Skew %1 → %2 ps").arg(metric(d, "skewBeforePs"), metric(d, "skewAfterPs"));
    lines << QString("Added %1 mm    adjusted %2")
               .arg(metric(d, "addedLengthMm"),
                    QString::fromStdString(d.value("adjustedSide", std::string("none"))));
    if (d.contains("positive") && d.at("positive").is_object() && d.contains("negative") &&
        d.at("negative").is_object()) {
      const auto& positive = d.at("positive");
      const auto& negative = d.at("negative");
      lines << QString("Copper %1 / %2 mm    via delay %3 / %4 ps")
                 .arg(metric(positive, "copperLengthMm"), metric(negative, "copperLengthMm"),
                      metric(positive, "viaDelayPs"), metric(negative, "viaDelayPs"));
    }
  }
  if (result.contains("changes") && result.at("changes").is_object() && result.contains("report") &&
      result.at("report").contains("rolledBack")) {
    const auto& changes = result.at("changes");
    lines << QString("%1 removed · %2 added · %3")
               .arg(changes.at("removed").size())
               .arg(changes.at("addedTraces").size() + changes.at("addedVias").size())
               .arg(result.at("report").at("rolledBack").get<bool>() ? "Rolled back" : "Checks passed");
  } else if (result.contains("changes"))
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
  if (result.contains("impedanceOhm")) {
    lines << QString("%1 Ω    εeff %2    delay %3 ps/mm")
               .arg(metric(result, "impedanceOhm"), metric(result, "effectivePermittivity"),
                    metric(result, "delayPsPerMm"));
    if (result.contains("convergence") && result.at("convergence").is_object()) {
      const auto& convergence = result.at("convergence");
      lines << QString("Field %1    residual %2 / %3")
                 .arg(convergence.value("converged", false) ? "converged" : "not converged",
                      metric(convergence, "residual"), metric(convergence, "tolerance"));
    }
  }
  if (!result.contains("corner") && result.value("backend", std::string{}) != "native-bsimdc-subset" &&
      result.value("backend", std::string{}) != "native-bsim34-subset" && result.contains("model") &&
      result.at("model").is_object()) {
    const auto& model = result.at("model");
    lines << QString("BSIM %1 · level %2 · %3")
               .arg(QString::fromStdString(model.value("type", std::string("model"))),
                    QString::number(model.value("level", 0)),
                    QString::fromStdString(result.value("status", result.contains("samples")
                                                                    ? std::string("measured")
                                                                    : std::string("inspected"))));
    if (result.contains("samples"))
      lines << QString("%1 VGS samples · Id = −i(VDS)").arg(result.at("samples").size());
  }
  if (result.contains("corner") && result.at("corner").is_string() && result.contains("model") &&
      result.at("model").is_object())
    lines << QString("PDK %1 · %2 %3 · level %4")
               .arg(QString::fromStdString(result.at("corner").get<std::string>()),
                    QString::fromStdString(result.at("model").value("type", std::string("MOS"))),
                    QString::fromStdString(result.at("model").value("name", std::string{})),
                    QString::number(result.at("model").value("level", 0)));
  if (result.contains("corner") && result.contains("unsupportedNativeParameters"))
    lines << (result.at("unsupportedNativeParameters").empty() ? "Supported by reduced DC model"
                                                               : "Unsupported DC parameters · see JSON");
  if (result.contains("modelScope")) lines << "Reduced BSIM3 channel · DC only";
  if (result.contains("residuals") && result.at("residuals").is_object())
    lines << QString("KCL %1 · KVL %2 · %3 iterations")
               .arg(metric(result.at("residuals"), "maxKcl"), metric(result.at("residuals"), "maxKvl"),
                    result.contains("iterations") && result.at("iterations").is_object()
                      ? metric(result.at("iterations"), "total")
                    : result.contains("iterations") && result.at("iterations").is_number()
                      ? QString::number(result.at("iterations").get<int>())
                      : QStringLiteral("—"));
  if (result.contains("mode") && result.contains("samples") && result.contains("summary") &&
      result.at("summary").is_object()) {
    const auto& m = result.at("summary");
    lines << QString("Cutoff %1 Hz · length %2 mm · ε∞ %3")
               .arg(metric(m, "cutoffHz"), metric(m, "lengthMm"),
                    QString::number(m.value("erInf", 0.0), 'g', 6));
  }
  if (result.contains("summary") && result.at("summary").contains("escapedPins")) {
    const auto& m = result.at("summary");
    lines << QString("%1 escaped pins · %2 blind vias to L%3")
               .arg(metric(m, "escapedPins"), metric(m, "vias"), metric(m, "targetLayer"));
  }
  if (result.contains("areaMm2"))
    lines << QString("Zone area %1 mm² · %2 islands · %3 thermal reliefs · %4 removed")
               .arg(metric(result, "areaMm2"), metric(result, "islandCount"),
                    metric(result, "thermalCount"), metric(result, "removedCount"));
  if (result.contains("layers") && result.at("layers").is_array() && result.contains("boardThicknessMm"))
    lines << QString("%1 layers · %2 copper · %3 mm · %4 packages")
               .arg(result.value("layerCount", static_cast<int>(result.at("layers").size())))
               .arg(result.value("copperLayerCount", 0))
               .arg(metric(result, "boardThicknessMm"))
               .arg(result.value("componentCount", 0));
  if (result.contains("maskOpeningCount") || result.contains("silkStrokeCount"))
    lines << QString("%1 mask openings · %2 silk strokes · %3 thermal reliefs")
               .arg(metric(result, "maskOpeningCount"), metric(result, "silkStrokeCount"),
                    metric(result, "thermalReliefCount"));
  if (result.contains("fieldSlice") && result.contains("validation") &&
      result.at("validation").is_object() && result.at("validation").value("applicable", false))
    lines << QString("FEM peak %1 Hz · analytic %2 Hz · relative error %3")
               .arg(metric(result.at("validation"), "peakFrequencyHz"),
                    metric(result.at("validation"), "analyticModeHz"),
                    metric(result.at("validation"), "relativeError"));
  if (result.contains("validation") && result.contains("fieldSlice") &&
      !result.at("validation").value("applicable", false))
    lines << QString("FEM peak %1 Hz · %2 tetrahedra")
               .arg(metric(result.at("validation"), "peakFrequencyHz"),
                    metric(result.at("mesh"), "tetrahedra"));
  if ((result.value("backend", std::string{}) == "native-bsim34-subset" ||
       result.value("backend", std::string{}) == "native-bsimdc-subset") &&
      result.contains("samples") && result.at("samples").is_array() && !result.at("samples").empty())
    lines << QString("Native MOS subset · %1 · %2 samples · drain current %3 A")
               .arg(QString::fromStdString(result.at("sweep").value("type", std::string("VGS"))))
               .arg(static_cast<qulonglong>(result.at("samples").size()))
               .arg(metric(result.at("samples").back(), "id"));

  if (result.contains("backend") && result.at("backend").is_string() && result.contains("device"))
    lines << QString("Backend %1 · %2")
               .arg(QString::fromStdString(result.at("backend").get<std::string>()),
                    QString::fromStdString(result.value("device", std::string("device"))));
  if (result.contains("samples") && result.at("samples").is_array() && !result.at("samples").empty() &&
      result.at("samples").front().contains("residual")) {
    double worst = 0;
    for (const auto& sample : result.at("samples"))
      if (sample.contains("residual") && sample.at("residual").is_number())
        worst = std::max(worst, sample.at("residual").get<double>());
    lines << QString("Maximum FEM residual %1").arg(QString::number(worst, 'g', 6));
  }
  if (result.contains("frequencyResponse") && result.at("frequencyResponse").is_array())
    lines << QString("%1 frequency samples · Δt %2 ps · probe peak %3 V/m")
               .arg(static_cast<qulonglong>(result.at("frequencyResponse").size()))
               .arg(result.contains("dtS") && result.at("dtS").is_number()
                      ? QString::number(result.at("dtS").get<double>() * 1e12, 'g', 5)
                      : QStringLiteral("—"),
                    metric(result, "maxAbsFieldVPerM"));
  if (result.contains("summary") && result.at("summary").is_object() &&
      result.at("summary").contains("mappedPads"))
    lines << QString("%1 fanout pads · %2 dogbones · %3 microvias")
               .arg(metric(result.at("summary"), "mappedPads"),
                    metric(result.at("summary"), "dogboneTraces"),
                    metric(result.at("summary"), "microvias"));
  if (result.contains("sampling"))
    lines << QString("%1 poses · minimum %2 mm · allowance %3 mm")
               .arg(metric(result, "sampleCount"), metric(result, "minimumDistanceMm"),
                    metric(result, "uncertaintyMm"));
  if (result.contains("caseFit")) {
    const auto& power = result.at("power");
    const auto& fit = result.at("caseFit");
    lines << QString("USB-C %1 V   ·   OUT %2 V   ·   LED %3 mA")
               .arg(metric(power, "inputV"), metric(power, "outputV"), metric(power, "ledMa"));
    lines << QString("4 layers   ·   %1 tracks   ·   2 planes   ·   DRC passed")
               .arg(result.at("board").at("traces").size());
    if (!fit.at("checksPerformed").get<bool>()) lines << "OCCT unavailable · enclosure unchecked";
    else if (!fit.at("valid").get<bool>()) lines << "Enclosure conflict · check lid or tolerance";
    else if (fit.contains("worstGapMm"))
      lines << QString("OCCT   ·   case %1 mm   ·   parts %2 mm")
                 .arg(metric(fit, "worstGapMm"), metric(fit.at("componentPairs"), "worstGapMm"));
    else lines << QString("OCCT   ·   minimum enclosure gap %1 mm").arg(metric(fit, "minimumGapMm"));
    if (result.contains("thermal")) {
      const auto& m = result.at("manufacturing");
      const auto cam = m.contains("independentCam")
                         ? (m.at("independentCam").at("valid") == true ? "pass" : "FAIL")
                         : "not run";
      lines << QString("Rev B   ·   Tj %1 °C   ·   CAM %2")
                 .arg(metric(result.at("thermal"), "steadyJunctionC"), cam);
    }
  }
  if (result.contains("cutoffHz"))
    lines << QString("RC low-pass · %1 Hz · 8 plated holes\n%2 files · %3 DFM checks")
               .arg(metric(result, "cutoffHz"))
               .arg(result.at("files").size())
               .arg(metric(result, "dfmChecks"));
  if (result.contains("partitionAxis"))
    lines << QString("Z slabs · %1 iterations · residual %2")
               .arg(metric(result, "iterations"), metric(result, "residual"));
  if (result.contains("continuousMotionProven"))
    lines << (result.value("continuousMotionProven", false) ? "Continuous clearance verified"
                                                            : "Continuous clearance unproven");
  if (result.contains("ordered"))
    lines << QString("%1 jobs · GPU count %2")
               .arg(result.at("results").size())
               .arg(metric(result, "deviceCount"));
  if (result.contains("compared"))
    lines << QString("CAM · %1 objects · %2")
               .arg(metric(result, "objectCount"),
                    result.at("compared") == true ? "reference matched" : "no reference");
  if (result.contains("command") && result.contains("reason"))
    lines << QString("Command %1 · %2")
               .arg(metric(result, "command"),
                    QString::fromStdString(result.at("reason").get<std::string>()));
  if (result.contains("attributeCount") && result.contains("objectCount"))
    lines << QString("Gerber X2 · layer %1 · %2 attributes · %3 objects")
               .arg(metric(result, "layer"), metric(result, "attributeCount"),
                    metric(result, "objectCount"));
  if (result.contains("issues") && result.at("issues").is_array())
    lines << QString("DFM %1 issues · %2 checks")
               .arg(static_cast<qulonglong>(result.at("issues").size()))
               .arg(metric(result, "checks"));
  if (!result.contains("caseFit") && result.contains("parts") && result.at("parts").is_array())
    lines << QString("%1 fitted parts · %2 intersections")
               .arg(static_cast<qulonglong>(result.at("parts").size()))
               .arg(result.value("interferences", Json::array()).size());
  if (result.contains("fills") && result.at("fills").is_array())
    lines << QString("%1 copper fills · %2 regions · %3 thermal reliefs")
               .arg(static_cast<qulonglong>(result.at("fills").size()))
               .arg(result.value("regionCount", 0))
               .arg(result.value("thermalCount", 0));
  if (result.contains("conductorsByLayer")) {
    lines << QString("%1 tracks    %2 vias    %3 holes")
               .arg(metric(result, "traceCount"), metric(result, "viaCount"),
                    metric(result, "physicalDrillCount"));
    lines << (result.value("valid", false) ? "Geometry checks passed" : "Check geometry conflicts");
    if (result.contains("step")) lines << "STEP readback passed";
  }
  if (result.contains("placements")) {
    if (!result.value("backendAvailable", false)) lines << "Assembly backend unavailable · mapping only";
    else if (result.value("checksPerformed", false))
      lines << QString("%1 parts    %2 drills    %3 conflicts")
                 .arg(result.at("placements").size())
                 .arg(value(result.at("drills")))
                 .arg(result.at("conflicts").size());
    if (result.contains("step")) lines << "STEP readback passed";
  }
  if (result.contains("samples") && result.at("samples").is_array()) {
    if (result.value("analysis", std::string{}) == "tran")
      lines
        << QString("%1 transient samples · publish to view in Waves").arg(result.at("samples").size());
    else if (result.value("analysis", std::string{}) == "dc" &&
             result.value("backend", std::string{}) != "native-bsimdc-subset")
      lines << QString("%1 DC samples").arg(result.at("samples").size());
  } else if (result.contains("subcircuits"))
    lines << QString("%1 subcircuits · review ordered pins").arg(result.at("subcircuits").size());
  else if (result.contains("voltageAtCutoff"))
    lines << QString("AC gain %1 dB · phase %2°")
               .arg(metric(result.at("voltageAtCutoff"), "db"),
                    metric(result.at("voltageAtCutoff"), "phase"));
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
    const auto heading = [this](const QString& title) {
      auto *text = new QLabel(title, this);
      QFont face = font();
      face.setBold(true);
      text->setFont(face);
      return text;
    };
    auto *toolLabel = heading("Tool");
    tool_ = new QComboBox(this);
    tool_->setObjectName("engineeringTool");
    for (const auto *name :
         {"pairroute",  "vias",      "delay",      "field",       "dense",     "bsim",     "copper",
          "maxwell",    "compact",   "pdk",        "hdi",         "escape",    "zones",    "stackup",
          "fdtd",       "fem",       "mos",        "process",     "fanout",    "planes",   "finish",
          "wholeboard", "partition", "powerboard", "filterboard", "cam",       "multigpu", "bga",
          "motion",     "boardem",   "gpufdtd",    "sparsefem",   "bsimdc",    "foundry",  "globalroute",
          "x2",         "dfm",       "ecadfit",    "meander",     "impedance", "reroute",  "subckt",
          "assembly"})
      tool_->addItem(toolTitle(QString::fromLatin1(name)), QString::fromLatin1(name));
    tool_->setMinimumWidth(190);
    liveProject_ = new QCheckBox("Use live project", this);
    liveProject_->setObjectName("useLiveProject");
    liveProject_->setToolTip("Inject the current project and revision for project-aware tools.");
    loadButton_ = new QPushButton("Load input…", this);
    loadButton_->setToolTip("Load JSON, SPICE, PDK library or STEP housing");
    loadButton_->setObjectName("loadEngineeringFile");
    top->addWidget(toolLabel);
    top->addWidget(tool_);
    top->addWidget(liveProject_);
    revB_ = new QPushButton("Use Rev B", this);
    revB_->setToolTip("Keep current board parameters and switch to the protected USB-C receptacle");
    revB_->setObjectName("powerRevisionB");
    top->addWidget(revB_);
    top->addStretch(1);
    top->addWidget(loadButton_);
    outer->addLayout(top);

    auto *body = new QHBoxLayout;
    body->setSpacing(10);
    auto *inputColumn = new QVBoxLayout;
    auto *inputLabel = heading("Input · JSON");
    inputLabel->setObjectName("engineeringInputLabel");
    input_ = new QPlainTextEdit(this);
    input_->setObjectName("engineeringInput");
    input_->setLineWrapMode(QPlainTextEdit::WidgetWidth);
    input_->setTabChangesFocus(true);
    inputLabel->setBuddy(input_);
    input_->setFont(QFont("Consolas", 10));
    input_->setMinimumWidth(300);
    inputColumn->addWidget(inputLabel);
    inputColumn->addWidget(input_, 1);
    auto *actionRow = new QHBoxLayout;
    runButton_ = new QPushButton("Run preview", this);
    runButton_->setObjectName("runEngineering");
    QPalette runColors = runButton_->palette();
    runColors.setColor(QPalette::Button, QColor(0, 107, 105));
    runColors.setColor(QPalette::ButtonText, Qt::white);
    runButton_->setPalette(runColors);
    QFont runFace = runButton_->font();
    runFace.setBold(true);
    runButton_->setFont(runFace);
    applyButton_ = new QPushButton("Apply reviewed", this);
    applyButton_->setObjectName("applyEngineering");
    applyButton_->setEnabled(false);
    actionRow->addWidget(runButton_, 1);
    actionRow->addWidget(applyButton_, 1);
    inputColumn->addLayout(actionRow);
    body->addLayout(inputColumn, 1);

    auto *resultColumn = new QVBoxLayout;
    resultColumn->addWidget(heading("Results"));
    summary_ = new QLabel("Choose a tool and review its example input.", this);
    summary_->setObjectName("engineeringSummary");
    summary_->setWordWrap(true);
    summary_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    summary_->setTextFormat(Qt::PlainText);
    summary_->setMinimumHeight(44);
    resultColumn->addWidget(summary_);
    views_ = new QTabWidget(this);
    plot_ = new EngineeringPlot(views_);
    views_->addTab(plot_, "Preview");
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
    status_->setMargin(2);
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
    connect(revB_, &QPushButton::clicked, this, [this] {
      if (running_ || tool() != "powerboard") return;
      try {
        auto request = Json::parse(input_->toPlainText().toStdString());
        if (!request.is_object()) throw std::invalid_argument("Expected powerboard object");
        request["revision"] = "B";
        if (!request.contains("assemblyToleranceMm")) request["assemblyToleranceMm"] = .35;
        if (!request.contains("ambientC")) request["ambientC"] = 25;
        input_->setPlainText(QString::fromStdString(request.dump(2)));
        status_->setText("Rev B · native USB-C. Run preview to verify the board.");
      } catch (const std::exception& e) {
        setError(QString::fromUtf8(e.what()));
      }
    });
    connect(loadButton_, &QPushButton::clicked, this, [this] { loadFile(); });
    connect(runButton_, &QPushButton::clicked, this, [this] { runTool(); });
    connect(applyButton_, &QPushButton::clicked, this, [this] { applyPreview(); });
    connect(publishButton_, &QPushButton::clicked, this, [this] { publishWaveform(); });
    connect(exportButton_, &QPushButton::clicked, this, [this] { exportArtifact(); });
  }

  QString tool() const { return tool_->currentData().toString(); }

  void loadExample()
  {
    if (running_) return;
    try {
      liveProject_->setEnabled(usesProject(tool()));
      if (!liveProject_->isEnabled()) liveProject_->setChecked(false);
      Json args = studio::engineeringExample(tool().toStdString());
      if (tool() == "powerboard") args["fabrication"] = true;
      const QSignalBlocker blocker(input_);
      input_->setPlainText(QString::fromStdString(args.dump(2)));
      status_->setText("Loaded " + toolTitle(tool()) + " example. Edit the input or run a preview.");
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
    const auto name = tool();
    const bool artifact = name == "powerboard" || name == "zones" || name == "planes" || name == "x2" ||
                          name == "stackup" || name == "finish" ||
                          (name == "ecadfit" || name == "motion") || name == "assembly" ||
                          name == "copper";
    const bool waveform = name == "compact" || name == "mos" || name == "bsimdc" || name == "subckt";
    liveProject_->setVisible(usesProject(name));
    revB_->setVisible(name == "powerboard");
    applyButton_->setVisible(usesProject(name) && !artifact);
    exportButton_->setText(name == "powerboard"                                    ? "Export board…"
                           : (name == "zones" || name == "planes" || name == "x2") ? "Export Gerber…"
                                                                                   : "Export STEP…");
    exportButton_->setVisible(artifact);
    publishButton_->setVisible(waveform);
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
      "Engineering inputs (*.json *.cir *.sp *.net *.lib *.mod *.sub *.spice *.step *.stp);;All files "
      "(*)");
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
        const QString extension = QFileInfo(QString::fromStdWString(path.wstring())).suffix().toLower();
        const bool pdkCard = extension == "lib" && (tool() == "pdk" || tool() == "process");
        const bool modelCard = (extension == "lib" || extension == "mod") && !pdkCard;
        const bool stepModel = extension == "step" || extension == "stp";
        const QString inputTool = pdkCard     ? QStringLiteral("pdk")
                                  : modelCard ? QStringLiteral("bsim")
                                  : stepModel ? QStringLiteral("finish")
                                              : QStringLiteral("subckt");
        const auto index = tool_->findData(inputTool);
        if (index >= 0) tool_->setCurrentIndex(index);
        Json payload;
        if (modelCard) payload = Json{{"action", "inspect"}, {"model", {{"card", std::move(contents)}}}};
        else if (pdkCard) {
          payload = studio::engineeringExample(tool() == "process" ? "process" : "pdk");
          payload["card"] = std::move(contents);
        } else if (stepModel) {
          payload = studio::engineeringExample("finish");
          payload["action"] = "step";
          payload["housingStep"] = std::move(contents);
        } else payload = Json{{"action", "inspect"}, {"text", std::move(contents)}};
        input_->setPlainText(QString::fromStdString(payload.dump(2)));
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
      const QString dispatchName = name == "vias" ? QStringLiteral("pairroute") : name;
      Json request{{"tool", dispatchName.toStdString()}, {"arguments", args}};
      bool fromLive = false;
      liveRevision_ = 0;
      if (name == "compact" || name == "mos" || name == "bsimdc" ||
          (name == "subckt" && args.value("action", "") == "simulate")) {
        const auto prior = live::scope(root_, {{"action", "read"}});
        scopeRevision_ = prior.is_null() ? 0 : prior.at("revision").get<std::size_t>();
      }
      if (liveProject_->isChecked() && usesProject(name)) {
        const Json liveState = live::execute(root_, {{"action", "read"}});
        if (!liveState.contains("project") || !liveState.contains("revision"))
          throw std::invalid_argument("No live project is available");
        args["project"] = liveState.at("project");
        if (name == "zones" || name == "planes" || name == "boardem" || name == "x2" || name == "dfm" ||
            (name == "ecadfit" || name == "motion"))
          args.erase("board");
        if (name == "boardem" || name == "zones" || name == "planes" || name == "stackup" ||
            name == "finish" || name == "hdi" || name == "x2" || name == "dfm" ||
            (name == "ecadfit" || name == "motion"))
          args.erase("path");
        if (name != "assembly" && name != "copper" && name != "stackup" && name != "zones" &&
            name != "planes" && name != "finish" && name != "boardem" && name != "x2" && name != "dfm" &&
            name != "ecadfit" && name != "motion")
          args["expectedRevision"] = liveState.at("revision");
        request["arguments"] = args;
        liveRevision_ = liveState.at("revision").get<std::size_t>();
        liveProjectId_ = liveState.at("project").at("id").get<std::string>();
        fromLive = name != "assembly" && name != "copper" && name != "stackup" && name != "zones" &&
                   name != "planes" && name != "finish" && name != "boardem" && name != "x2" &&
                   name != "dfm" && name != "ecadfit" && name != "motion";
      }
      clearResult();
      resultFromLive_ = fromLive;
      running_ = true;
      runButton_->setEnabled(false);
      tool_->setEnabled(false);
      liveProject_->setEnabled(false);
      loadButton_->setEnabled(false);
      revB_->setEnabled(false);
      input_->setEnabled(false);
      status_->setText("Running " + toolTitle(name) + "…");
      const auto root = root_;
      future_ = std::async(std::launch::async, [root, name, request = std::move(request)] {
        if (name == "bsim") {
          auto const simulator = ngspiceExecutable();
          if (request.at("arguments").value("action", "measure") != "inspect" && simulator.empty())
            throw std::runtime_error("BSIM measurement needs ngspice_con or ngspice. Set NGSPICE_BIN.");
          Session session(root, {}, simulator);
          return session.call("bsim", request.at("arguments"));
        }
        if (name == "compact" || name == "pdk" || name == "stackup" || name == "zones" ||
            name == "hdi" || name == "maxwell" || name == "escape" || name == "fdtd" || name == "fem" ||
            name == "mos" || name == "process" || name == "fanout" || name == "planes" ||
            name == "finish" || name == "boardem" || name == "wholeboard" || name == "powerboard" ||
            name == "filterboard" || name == "partition" || name == "bga" || name == "multigpu" ||
            name == "cam" || name == "gpufdtd" || name == "sparsefem" || name == "bsimdc" ||
            name == "foundry" || name == "globalroute" || name == "x2" || name == "dfm" ||
            (name == "ecadfit" || name == "motion")) {
          if (request.at("arguments").contains("output"))
            throw std::invalid_argument("Use the export button for file output");
          Session session(root, {}, {});
          return session.call(name.toStdString(), request.at("arguments"));
        }
        return studio::dispatch(request);
      });
      poll_->start();
    } catch (const std::exception& error) {
      running_ = false;
      runButton_->setEnabled(true);
      tool_->setEnabled(true);
      liveProject_->setEnabled(usesProject(tool()));
      loadButton_->setEnabled(true);
      revB_->setEnabled(true);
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
      liveProject_->setEnabled(usesProject(tool()));
      loadButton_->setEnabled(true);
      revB_->setEnabled(true);
      input_->setEnabled(true);
      if (!result_->is_object()) throw std::invalid_argument("Tool returned a non-object result");
      summary_->setText(summarize(*result_));
      views_->setTabText(0, (tool() == "pdk" || tool() == "process" || tool() == "foundry")
                              ? "Parameters"
                            : (tool() == "stackup" || tool() == "finish")         ? "Layers"
                            : (tool() == "powerboard" || tool() == "filterboard") ? "PCB"
                            : tool() == "partition"                               ? "Potential"
                            : tool() == "wholeboard"                              ? "Routes"
                            : tool() == "motion"                                  ? "Clearance"
                            : tool() == "cam"                                     ? "Artwork"
                            : tool() == "multigpu"                                ? "Devices"
                            : tool() == "bga"                                     ? "Breakout"
                            : (tool() == "ecadfit")                               ? "Mechanical"
                            : (tool() == "fdtd" || tool() == "fem" || tool() == "boardem" ||
                               tool() == "gpufdtd" || tool() == "sparsefem")
                              ? "Field"
                            : (tool() == "mos" || tool() == "bsimdc") ? "Sweep"
                            : tool() == "fanout"                      ? "Fanout"
                            : (tool() == "planes" || tool() == "x2")  ? "Copper"
                            : tool() == "dfm"                         ? "DFM"
                            : tool() == "globalroute"                 ? "Routes"
                            : result_->contains("samples")            ? "Plot"
                                                                      : "Layout");
      const bool plotted = plot_->showResult(*result_);
      views_->setTabVisible(0, plotted);
      views_->setCurrentIndex(plotted ? 0 : 1);
      Json display = *result_;
      if (tool() == "powerboard") {
        display.at("manufacturing").erase("files");
        display.at("caseFit").erase("step");
      }
      for (const auto *key : {"step", "text", "gerber"})
        if (display.contains(key) && display.at(key).is_string() &&
            (std::string_view(key) == "step" || result_->contains("valid")))
          display[key] = "[omitted from detail view; available through validated export]";
      output_->setPlainText(QString::fromStdString(display.dump(2)));
      const bool valid = result_->contains("valid") && result_->at("valid") == true;
      const bool hasChanges = result_->contains("changes") && result_->at("changes").is_array() &&
                              !result_->at("changes").empty();
      applyButton_->setEnabled(valid && hasChanges && resultFromLive_);
      publishButton_->setEnabled(result_->contains("samples") &&
                                 (result_->value("analysis", std::string{}) == "tran" ||
                                  result_->value("analysis", std::string{}) == "dc" ||
                                  result_->value("sweepUnit", std::string{}) == "V") &&
                                 result_->contains("samples") && result_->at("samples").is_array() &&
                                 result_->at("samples").size() >= 2);
      const bool hasStep = valid && ((result_->contains("step") && result_->at("step").is_string()) ||
                                     (result_->contains("text") && result_->at("text").is_string()));
      const bool hasGerber = valid && result_->contains("gerber") && result_->at("gerber").is_string();
      exportButton_->setText(
        tool() == "powerboard"
          ? (result_->at("caseFit").contains("step") && !result_->at("manufacturing").contains("files")
               ? "Export STEP…"
               : "Export board…")
        : (tool() == "zones" || tool() == "planes" || tool() == "x2") ? "Export Gerber…"
                                                                      : "Export STEP…");
      exportButton_->setEnabled(
        hasStep || hasGerber ||
        (valid && tool() == "powerboard" &&
         (result_->at("manufacturing").contains("files") || result_->at("caseFit").contains("step"))));
      const bool hasValidity = result_->contains("valid") && result_->at("valid").is_boolean();
      status_->setText(applyButton_->isEnabled()
                         ? "Valid preview · review the change summary before Apply."
                       : hasGerber   ? "Copper layer ready. Review the retained regions before export."
                       : hasStep     ? "STEP readback passed. Save the checked assembly to a new file."
                       : valid       ? "Preview ready. The project is unchanged."
                       : hasValidity ? "Review tool findings before exporting or publishing."
                                     : "Tool completed. Review the result details.");
    } catch (const std::exception& error) {
      running_ = false;
      runButton_->setEnabled(true);
      tool_->setEnabled(true);
      liveProject_->setEnabled(usesProject(tool()));
      loadButton_->setEnabled(true);
      revB_->setEnabled(true);
      input_->setEnabled(true);
      result_.reset();
      resultFromLive_ = false;
      setError(toolTitle(tool()) + " · " + QString::fromUtf8(error.what()));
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
      if (tool() == "mos" || tool() == "bsimdc") signal = "I(d)";
      else if (first.contains("voltages") && first.at("voltages").is_object() &&
               !first.at("voltages").empty()) {
        auto node = first.at("voltages").begin().key();
        if (first.at("voltages").contains("out")) node = "out";
        if (first.at("voltages").size() > 1 && node == "0")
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

  void exportArtifact()
  {
    if (!result_) return;
    if (!result_->contains("valid") || result_->at("valid") != true) return;
    const Json *step = nullptr;
    const bool gerber = result_->contains("gerber") && result_->at("gerber").is_string();
    const bool board = tool() == "powerboard" && result_->at("manufacturing").contains("files");
    Json bundle;
    if (board) {
      bundle = result_->dump();
      step = &bundle;
    } else if (tool() == "powerboard" && result_->at("caseFit").contains("step"))
      step = &result_->at("caseFit").at("step");
    else if (gerber) step = &result_->at("gerber");
    else if (result_->contains("step") && result_->at("step").is_string()) step = &result_->at("step");
    else if (result_->contains("text") && result_->at("text").is_string() &&
             result_->contains("valid") && result_->at("valid") == true)
      step = &result_->at("text");
    if (!step) return;
    QFileDialog dialog(this, board    ? "Export USB-C board bundle"
                             : gerber ? "Export Gerber copper layer"
                                      : "Export STEP model");
    dialog.setObjectName("workbenchStepDialog");
    dialog.setAcceptMode(QFileDialog::AcceptSave);
    dialog.setFileMode(QFileDialog::AnyFile);
    dialog.setNameFilter(board    ? "Power board (*.json)"
                         : gerber ? "Gerber copper layers (*.gbr *.ger)"
                                  : "STEP models (*.step *.stp)");
    dialog.setDefaultSuffix(board ? "json" : gerber ? "gbr" : "step");
    dialog.setOption(QFileDialog::DontUseNativeDialog);
    dialog.setOption(QFileDialog::DontConfirmOverwrite);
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
        throw std::runtime_error("Output export could not write the complete artifact.");
      }
      if (!file.flush()) {
        file.close();
        QFile::remove(file.fileName());
        throw std::runtime_error("Output export could not flush the complete artifact");
      }
      file.close();
      status_->setText(QString("Exported %1 · %2")
                         .arg(board    ? "Board"
                              : gerber ? "Gerber"
                                       : "STEP",
                              QString::fromStdWString(path.filename().wstring())));
    } catch (const std::exception& error) {
      setError(QString::fromUtf8(error.what()));
    }
  }

  std::filesystem::path root_;
  QComboBox *tool_ = nullptr;
  QCheckBox *liveProject_ = nullptr;
  QPushButton *revB_ = nullptr;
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
