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
    require(widget->minimumWidth() <= 640 && widget->minimumHeight() <= 420,
            "workbench minimum size should fit compact engineering tabs");

    auto const *plot = widget->findChild<QGraphicsView *>("engineeringPlot");
    auto *apply = widget->findChild<QPushButton *>("applyEngineering");
    auto *source = widget->findChild<QCheckBox *>("useLiveProject");
    require(plot && source && apply, "Missing preview or live controls");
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
    for (const auto *name : {"impedance", "meander", "reroute", "assembly", "vias", "delay", "field",
                             "dense", "bsim", "copper", "pairroute"}) {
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
      require(success, status->text().toStdString());
      bool backendAvailable = true;
      if (tool->currentData() == "copper") {
        const auto current = scadagent::Json::parse(
          widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
        backendAvailable = current.value("backendAvailable", false);
        if (!backendAvailable)
          require(summary->text().contains("OCCT unavailable"),
                  "Missing copper backend should be visible");
      }
      if (tool->currentData() != "assembly" && backendAvailable)
        require(plot->isVisible() && !plot->scene()->items().empty(),
                std::string("Missing plot for ") + name);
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
    const int copperIndex = tool->findData(QStringLiteral("copper"));
    require(copperIndex >= 0, "copper tool is missing");
    tool->setCurrentIndex(copperIndex);
    auto copperArgs = scadagent::Json::parse(input->toPlainText().toStdString());
    copperArgs["action"] = "step";
    input->setPlainText(QString::fromStdString(copperArgs.dump(2)));
    execute();
    const auto copperResult = scadagent::Json::parse(
      widget->findChild<QPlainTextEdit *>("engineeringOutput")->toPlainText().toStdString());
    if (copperResult.value("backendAvailable", false) && copperResult.value("valid", false) &&
        copperResult.contains("step")) {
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
    } else {
      require(!copperResult.value("backendAvailable", false) ||
                (!copperResult.value("valid", false) && !copperResult.contains("step")),
              "invalid copper geometry must not expose STEP export");
    }
    const int pairrouteIndex = tool->findData(QStringLiteral("pairroute"));
    require(pairrouteIndex >= 0, "pairroute tool is missing");
    tool->setCurrentIndex(pairrouteIndex);
    const auto request = scadagent::Json::parse(input->toPlainText().toStdString());
    scadagent::live::execute(root, {{"action", "init"}, {"project", request.at("project")}});
    source->setChecked(true);
    widget->resize(640, 420);
    execute();
    require(apply->isEnabled(), "Live preview should be applicable");
    capture("workbench-compact");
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
    widget->close();
    delete widget;
    std::cout << "Qt engineering workbench tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Qt engineering workbench test failed: " << error.what() << '\n';
    return 1;
  }
}
