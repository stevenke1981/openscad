#include <qtenvironmentvariables.h>
#include <qcoreapplication.h>
#include <qtestsupport_core.h>
#include <qwidget.h>
#include <qtestkeyboard.h>
#include <qnamespace.h>
#include <qtestmouse.h>
#include <qobject.h>
#include "../agent.h"
#include "../live/live.h"
#include "../qt/workbench.h"

#include <QApplication>
#include <QComboBox>
#include <QCheckBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QGraphicsView>
#include <QGraphicsScene>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStandardPaths>
#include <QTimer>
#include <QTemporaryDir>
#include <QTest>

#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

void waitFor(const std::function<bool()>& ready, const std::string& message)
{
  for (int i = 0; i < 500 && !ready(); ++i) QTest::qWait(20);
  require(ready(), message);
}
}  // namespace

int main(int argc, char **argv)
{
  QApplication const app(argc, argv);
  try {
    QTemporaryDir const temporary;
    require(temporary.isValid(), "could not create isolated workbench root");
    const auto root = std::filesystem::path(temporary.path().toStdWString());
    QWidget *widget = scadagent::qt::makeWorkbench(root);
    widget->resize(1024, 680);
    widget->show();
    auto *tool = widget->findChild<QComboBox *>("engineeringTool");
    auto *input = widget->findChild<QPlainTextEdit *>("engineeringInput");
    auto *run = widget->findChild<QPushButton *>("runEngineering");
    auto *load = widget->findChild<QPushButton *>("loadEngineeringFile");
    auto *publish = widget->findChild<QPushButton *>("publishWaveform");
    auto const *summary = widget->findChild<QLabel *>("engineeringSummary");
    auto *status = widget->findChild<QLabel *>("engineeringStatus");
    require(tool && input && run && load && publish && summary && status,
            "workbench controls are missing");
    require(run->styleSheet().isEmpty(), "run action should use native palette styling");
    require(widget->minimumWidth() <= 640 && widget->minimumHeight() <= 420,
            "workbench minimum size should fit compact engineering tabs");

    auto const *plot = widget->findChild<QGraphicsView *>("engineeringPlot");
    auto *apply = widget->findChild<QPushButton *>("applyEngineering");
    auto *source = widget->findChild<QCheckBox *>("useLiveProject");
    require(plot && source && apply, "Missing preview or live controls");
    tool->setFocus();
    QTest::keyClick(tool, Qt::Key_End);
    require(tool->currentData() == "assembly", "tool list should be keyboard navigable");
    QTest::keyClick(tool, Qt::Key_Home);
    require(tool->currentData() == "pairroute", "Home should return to the first engineering tool");
    QTest::keyClick(tool, Qt::Key_End);
    require(tool->currentData() == "assembly", "End should reach the final engineering tool");
    auto const capture = [&](const QString& title) {
      QTest::qWait(40);
      if (argc == 2)
        require(widget->grab().save(QString::fromLocal8Bit(argv[1]) + "/" + title + ".png"),
                "Could not save screenshot");
    };
    auto const execute = [&] {
      run->setFocus();
      QTest::keyClick(run, Qt::Key_Space);
      waitFor([&] { return run->isEnabled(); }, "Workbench timeout");
      return !status->text().startsWith("Error");
    };
    for (const auto *name :
         {"impedance",  "meander",     "reroute",     "assembly",  "vias",    "delay",     "field",
          "dense",      "bsim",        "copper",      "maxwell",   "compact", "pdk",       "escape",
          "zones",      "stackup",     "hdi",         "fdtd",      "fem",     "mos",       "process",
          "fanout",     "planes",      "finish",      "boardem",   "gpufdtd", "sparsefem", "bsimdc",
          "powerboard", "filterboard", "wholeboard",  "partition", "bga",     "motion",    "multigpu",
          "cam",        "foundry",     "globalroute", "x2",        "dfm",     "ecadfit"}) {
      const int index = tool->findData(name);
      require(index >= 0, name);
      tool->setCurrentIndex(index);
      const bool success = execute();
      if (tool->currentData() == "bsim" && !success) {
        const bool configured =
          qEnvironmentVariableIsSet("NGSPICE_BIN") ||
          !QStandardPaths::findExecutable(QStringLiteral("ngspice_con.exe")).isEmpty() ||
          !QStandardPaths::findExecutable(QStringLiteral("ngspice.exe")).isEmpty() ||
          !QStandardPaths::findExecutable(QStringLiteral("ngspice")).isEmpty();
        require(!configured && status->text().contains("ngspice"),
                "Configured ngspice should complete the BSIM example");
        capture("workbench-bsim-unavailable");
        continue;
      }
      require(success, std::string(name) + " failed: " + status->text().toStdString());
      if (tool->currentData() == "powerboard")
        require(summary->text().contains("USB-C") && summary->text().contains("DRC passed") &&
                  summary->text().contains("OCCT"),
                "Missing power board result");
      if (tool->currentData() == "filterboard")
        require(summary->text().contains("AC gain") && summary->text().contains("-45") &&
                  !summary->text().contains("expanded components"),
                "RC gain and phase summary");
      if (tool->currentData() == "wholeboard")
        require(summary->text().contains("1 removed") && summary->text().contains("added") &&
                  summary->text().contains("Checks passed"),
                "Reroute summary must count actual changes");
      bool backendAvailable = true;
      if (tool->currentData() == "copper" || tool->currentData() == "stackup" ||
          tool->currentData() == "motion" || tool->currentData() == "finish" ||
          tool->currentData() == "ecadfit") {
        const auto current = scadagent::Json::parse(
          widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
        backendAvailable =
          current.value("backendAvailable", current.value("finishBackendAvailable", false));
        if (!backendAvailable)
          require(summary->text().contains("OCCT unavailable"),
                  "Missing OCCT backend should be visible");
      }
      if (tool->currentData() != "assembly" && backendAvailable)
        require(plot->isVisible() && !plot->scene()->items().empty(),
                std::string("Missing plot for ") + name);
      if (tool->currentData() == "mos")
        require(publish->isEnabled(), "MOS sweep should be publishable to the waveform panel");
      if (tool->currentData() == "bsimdc")
        require(publish->isEnabled(), "BSIM DC sweep should be publishable to the waveform panel");
      if (tool->currentData() == "planes") {
        const auto current = scadagent::Json::parse(
          widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
        require(current.value("valid", false) && current.contains("gerber") &&
                  current.at("gerber").is_string(),
                "plane result should include validated Gerber content");
      }
      if (tool->currentData() == "x2") {
        const auto current = scadagent::Json::parse(
          widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
        auto *artifact = widget->findChild<QPushButton *>("exportEngineeringStep");
        require(current.value("valid", false) && current.contains("gerber") &&
                  current.at("gerber").is_string() && current.contains("attributeCount") &&
                  current.contains("objectCount") && artifact && artifact->isEnabled() &&
                  artifact->text().contains("Gerber"),
                "X2 result should include validated attributed Gerber content");
        const auto x2Path = root / "workbench-x2.gbr";
        QTimer::singleShot(0, [x2Path] {
          for (QWidget *top : QApplication::topLevelWidgets()) {
            auto *dialog = qobject_cast<QFileDialog *>(top);
            if (!dialog || dialog->objectName() != "workbenchStepDialog") continue;
            dialog->selectFile(QString::fromStdWString(x2Path.wstring()));
            if (auto const *buttons = dialog->findChild<QDialogButtonBox *>())
              if (auto *save = buttons->button(QDialogButtonBox::Save)) save->click();
            return;
          }
        });
        QTest::mouseClick(artifact, Qt::LeftButton);
        require(std::filesystem::is_regular_file(x2Path) && std::filesystem::file_size(x2Path) > 100,
                "X2 artwork should export as Gerber");
      }
      if (tool->currentData() == "dfm") {
        const auto current = scadagent::Json::parse(
          widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
        require(current.contains("issues") && current.contains("checks") && current.contains("board"),
                "DFM result should expose checked board issues");
      }
      if (tool->currentData() == "ecadfit") {
        auto current = scadagent::Json::parse(
          widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
        require(current.contains("parts") && current.contains("interferences"),
                "ECAD fit result should expose fitted parts and interferences");
        auto stepArgs = scadagent::Json::parse(input->toPlainText().toStdString());
        stepArgs["action"] = "step";
        input->setPlainText(QString::fromStdString(stepArgs.dump(2)));
        require(execute(), "ECAD fit STEP check should complete");
        current = scadagent::Json::parse(
          widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
        if (current.value("backendAvailable", false) && current.value("valid", false))
          require(current.contains("step") &&
                    widget->findChild<QPushButton *>("exportEngineeringStep")->isEnabled(),
                  "valid ECAD fit should expose STEP export");
      }
      require(!apply->isEnabled(), "Example must never overwrite a live project");
      capture("workbench-" + QString::fromLatin1(name));
    }
    const auto modelPath = root / "synthetic.lib";
    {
      std::ofstream model(modelPath, std::ios::binary);
      model << ".model TEST NMOS LEVEL=49 VERSION=3.3.0 TOX=3.5n NCH=2.4e17 NSUB=5e16 VTH0=0.15\n"
               "+ U0=600 RDSW=100\n";
    }
    QTimer::singleShot(0, [modelPath] {
      for (QWidget *top : QApplication::topLevelWidgets()) {
        auto *dialog = qobject_cast<QFileDialog *>(top);
        if (!dialog || dialog->objectName() != "engineeringFileDialog") continue;
        dialog->selectFile(QString::fromStdWString(modelPath.wstring()));
        if (auto const *buttons = dialog->findChild<QDialogButtonBox *>())
          if (auto *openFile = buttons->button(QDialogButtonBox::Open)) openFile->click();
        return;
      }
    });
    QTest::mouseClick(load, Qt::LeftButton);
    require(tool->currentData() == "bsim" &&
              scadagent::Json::parse(input->toPlainText().toStdString()).at("action") == "inspect",
            ".lib input should load as an offline BSIM inspection");
    require(execute(), "offline BSIM model inspection should not need ngspice");
    require(summary->text().contains("ready"), "BSIM inspect result should show its model status");
    capture("workbench-bsim-inspect");
    const int finishIndex = tool->findData(QStringLiteral("finish"));
    require(finishIndex >= 0, "finish tool is missing");
    tool->setCurrentIndex(finishIndex);
    auto finishArgs = scadagent::Json::parse(input->toPlainText().toStdString());
    finishArgs["action"] = "step";
    input->setPlainText(QString::fromStdString(finishArgs.dump(2)));
    execute();
    const auto finishResult = scadagent::Json::parse(
      widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
    if (finishResult.value("backendAvailable", finishResult.value("finishBackendAvailable", false)) &&
        finishResult.value("valid", false) && finishResult.contains("step")) {
      auto *exportStep = widget->findChild<QPushButton *>("exportEngineeringStep");
      require(exportStep && exportStep->isEnabled(), "validated STEP should enable export");
      const auto stepPath = root / "workbench-export.step";
      auto const choosePath = [&](const std::filesystem::path& path) {
        QTimer::singleShot(0, [path] {
          for (QWidget *top : QApplication::topLevelWidgets()) {
            auto *dialog = qobject_cast<QFileDialog *>(top);
            if (!dialog || dialog->objectName() != "workbenchStepDialog") continue;
            dialog->selectFile(QString::fromStdWString(path.wstring()));
            if (auto const *buttons = dialog->findChild<QDialogButtonBox *>())
              if (auto *save = buttons->button(QDialogButtonBox::Save)) save->click();
            return;
          }
        });
        QTest::mouseClick(exportStep, Qt::LeftButton);
      };
      choosePath(stepPath);
      require(std::filesystem::is_regular_file(stepPath) && std::filesystem::file_size(stepPath) > 100,
              "validated STEP should export to a new file");
      const auto originalSize = std::filesystem::file_size(stepPath);
      choosePath(stepPath);
      require(status->text().startsWith("Error") && std::filesystem::file_size(stepPath) == originalSize,
              "existing STEP export target should be preserved and reported");
      if (originalSize <= 1024uz * 1024) {
        QTimer::singleShot(0, [stepPath] {
          for (QWidget *top : QApplication::topLevelWidgets()) {
            auto *dialog = qobject_cast<QFileDialog *>(top);
            if (!dialog || dialog->objectName() != "engineeringFileDialog") continue;
            dialog->selectFile(QString::fromStdWString(stepPath.wstring()));
            if (auto const *buttons = dialog->findChild<QDialogButtonBox *>())
              if (auto *openFile = buttons->button(QDialogButtonBox::Open)) openFile->click();
            return;
          }
        });
        QTest::mouseClick(load, Qt::LeftButton);
        const auto imported = scadagent::Json::parse(input->toPlainText().toStdString());
        require(tool->currentData() == "finish" && imported.value("action", std::string{}) == "step" &&
                  imported.contains("housingStep") && imported.at("housingStep").is_string() &&
                  !imported.at("housingStep").get<std::string>().empty(),
                "STEP load should route inline housing text to finish checks");
      }
    } else {
      require(
        !finishResult.value("backendAvailable", finishResult.value("finishBackendAvailable", false)) ||
          (!finishResult.value("valid", false) && !finishResult.contains("step")),
        "invalid copper geometry must not expose STEP export");
    }
    const int zonesIndex = tool->findData(QStringLiteral("zones"));
    require(zonesIndex >= 0, "zones tool is missing");
    tool->setCurrentIndex(zonesIndex);
    require(execute(), "zones example should generate Gerber: " + status->text().toStdString());
    const auto zonesResult = scadagent::Json::parse(
      widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
    auto *exportGerber = widget->findChild<QPushButton *>("exportEngineeringStep");
    require(zonesResult.value("valid", false) && zonesResult.contains("gerber") &&
              zonesResult.at("gerber").is_string() && exportGerber && exportGerber->isEnabled() &&
              exportGerber->text().contains("Gerber"),
            "valid zones should enable Gerber export");
    const auto gerberPath = root / "workbench-export.gbr";
    auto const saveTo = [&](const std::filesystem::path& gerberPath) {
      QTimer::singleShot(0, [gerberPath] {
        for (QWidget *top : QApplication::topLevelWidgets()) {
          auto *dialog = qobject_cast<QFileDialog *>(top);
          if (!dialog || dialog->objectName() != "workbenchStepDialog") continue;
          dialog->selectFile(QString::fromStdWString(gerberPath.wstring()));
          if (auto const *buttons = dialog->findChild<QDialogButtonBox *>())
            if (auto *save = buttons->button(QDialogButtonBox::Save)) save->click();
          return;
        }
      });
      QTest::mouseClick(exportGerber, Qt::LeftButton);
    };
    saveTo(gerberPath);
    require(std::filesystem::is_regular_file(gerberPath) && std::filesystem::file_size(gerberPath) > 16,
            "valid zones should export Gerber content to a new file");
    const auto gerberSize = std::filesystem::file_size(gerberPath);
    saveTo(gerberPath);
    require(status->text().startsWith("Error") && std::filesystem::file_size(gerberPath) == gerberSize,
            "existing Gerber export target should be preserved and reported");
    capture("workbench-zones-export");
    tool->setCurrentIndex(tool->findData("powerboard"));
    require(execute() && exportGerber->isEnabled(), "Missing power board bundle export");
    widget->resize(640, 420);
    capture("workbench-power-compact");
    widget->resize(1024, 680);
    const auto boardPath = root / "power.json";
    saveTo(boardPath);
    require(std::filesystem::file_size(boardPath) > 10000, "Empty board export");
    input->setPlainText(R"({"requireOcct":true,"lidHeightMm":6,"fabrication":true})");
    (void)execute();
    require(!exportGerber->isEnabled() && summary->text().contains("enclosure", Qt::CaseInsensitive),
            "Unchecked or conflicting case must block required export");
    capture("workbench-power-conflict");
    auto *revB = widget->findChild<QPushButton *>("powerRevisionB");
    require(revB && revB->isVisible(), "Missing Rev B switch");
    input->setPlainText(R"({"fabrication":true,"lidHeightMm":16})");
    revB->setFocus();
    QTest::keyClick(revB, Qt::Key_Space);
    require(execute() && summary->text().contains("CAM pass") && exportGerber->isEnabled(),
            "Rev B CAM check");
    capture("workbench-revb");
    widget->resize(640, 420);
    capture("workbench-revb-compact");
    widget->resize(1024, 680);
    input->setPlainText(
      R"({"revision":"B","assemblyToleranceMm":0.85,"requireOcct":true,"fabrication":true})");
    (void)execute();
    require(!exportGerber->isEnabled() && summary->text().contains("enclosure", Qt::CaseInsensitive),
            "Rev B tolerance must block export");
    capture("workbench-revb-conflict");
    input->setPlainText(R"({"revision":"B","step":true,"fabrication":false})");
    (void)execute();
    if (summary->text().contains("OCCT unavailable"))
      require(!exportGerber->isEnabled(), "STEP unavailable");
    else {
      require(exportGerber->isEnabled() && exportGerber->text().contains("STEP"), "Rev B STEP only");
      const auto path = root / "p4b.step";
      saveTo(path);
      require(std::filesystem::file_size(path) > 10000, "Empty Rev B STEP");
    }
    const int hdiIndex = tool->findData(QStringLiteral("hdi"));
    require(hdiIndex >= 0, "HDI tool is missing");
    tool->setCurrentIndex(hdiIndex);
    const auto request = scadagent::Json::parse(input->toPlainText().toStdString());
    scadagent::live::execute(root, {{"action", "init"}, {"project", request.at("project")}});
    source->setChecked(true);
    widget->resize(640, 420);
    execute();
    require(apply->isEnabled(), "Live preview should be applicable");
    require(tool->geometry().right() + 4 < source->geometry().left() &&
              source->geometry().right() + 4 < load->geometry().left(),
            "Narrow toolbar controls must not overlap");
    const auto *heading = widget->findChild<QLabel *>("engineeringInputLabel");
    require(heading && heading->geometry().left() >= 10 &&
              heading->width() >= heading->sizeHint().width() &&
              input->geometry().left() == heading->geometry().left(),
            "Input heading must be fully visible inside the margin");
    capture("workbench-small");
    auto const *output = widget->findChild<QPlainTextEdit *>("engineeringOutput");
    require(output, "Missing result");
    const auto changes = scadagent::Json::parse(output->toPlainText().toStdString()).at("changes");
    scadagent::live::execute(root, {{"action", "apply"}, {"expectedRevision", 0}, {"changes", changes}});
    QTest::mouseClick(apply, Qt::LeftButton);
    require(status->text().contains("changed after preview"), "Must reject stale edits");
    require(scadagent::live::execute(root, {{"action", "read"}}).at("revision") == 1,
            "Must not publish twice");
    capture("workbench-conflict");
    widget->resize(1024, 680);
    const int subcktIndex = tool->findData("subckt");
    require(subcktIndex >= 0, "subcircuit tool is missing");
    tool->setCurrentIndex(subcktIndex);
    QTest::mouseClick(run, Qt::LeftButton);
    waitFor([&] { return run->isEnabled() && publish->isEnabled(); },
            "subcircuit simulation should produce a publishable transient");
    require(summary->text().contains("transient samples"), "waveform sample count should be summarized");
    QTest::mouseClick(publish, Qt::LeftButton);
    const auto scope = scadagent::live::scope(root, {{"action", "read"}});
    require(scope.is_object() && scope.at("analysis") == "tran" && scope.at("revision") == 1,
            "publishing a simulation should create a revisioned live waveform");

    execute();
    scadagent::live::scope(
      root,
      {{"action", "select"}, {"expectedRevision", 1}, {"signal", scope.at("signal")}, {"index", 1}});
    QTest::mouseClick(publish, Qt::LeftButton);
    require(status->text().contains("Stale scope revision"),
            "Must not overwrite another scope publication");
    require(scadagent::live::scope(root, {{"action", "read"}}).at("index") == 1,
            "Published cursor lost");
    input->setPlainText("{");
    QTest::mouseClick(run, Qt::LeftButton);
    require(status->text().startsWith("Error"), "invalid JSON should show an actionable input error");
    require(!publish->isEnabled(), "editing input should clear stale waveform results");

    capture("workbench-error");
    tool->setCurrentIndex(tool->findData("compact"));
    require(execute() && publish->isEnabled(), "DC sweep publication should be enabled");
    QTest::mouseClick(publish, Qt::LeftButton);
    const auto dc = scadagent::live::scope(root, {{"action", "read"}});
    require(dc.at("analysis") == "dc" && dc.at("sweepUnit") == "V" && dc.at("cursor").contains("sweep"),
            "DC scope needs voltage axis");
    tool->setCurrentIndex(tool->findData("mos"));
    require(execute() && publish->isEnabled(), "Native MOS sweep should be enabled");
    QTest::mouseClick(publish, Qt::LeftButton);
    const auto native = scadagent::live::scope(root, {{"action", "read"}});
    require(native.at("signal") == "I(d)" && native.at("cursor").at("unit") == "A" &&
              native.at("revision") > dc.at("revision"),
            "MOS publication must carry drain current");
    tool->setCurrentIndex(tool->findData("bsimdc"));
    require(execute() && publish->isEnabled() && !summary->text().contains("measured"),
            "Native DC must be labelled as a simulated sweep");
    QTest::mouseClick(publish, Qt::LeftButton);
    const auto terminal = scadagent::live::scope(root, {{"action", "read"}});
    require(terminal.at("signal") == "I(d)" && terminal.at("revision") > native.at("revision") &&
              terminal.at("cursor").at("unit") == "A",
            "BSIM DC publication must carry drain current");
    widget->close();
    delete widget;
    std::cout << "Qt engineering workbench tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Qt engineering workbench test failed: " << error.what() << '\n';
    return 1;
  }
}
