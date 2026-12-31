#include <QtWidgets/qwidget.h>
#include <QtCore/qtestsupport_core.h>
#include <QtTest/qtestmouse.h>
#include <QtCore/qnamespace.h>
#include <QtTest/qtestkeyboard.h>
#include <QtCore/qcoreapplication.h>
#include <QtCore/qobject.h>
#include "../agent.h"
#include "../live/live.h"
#include "../qt/waves.h"

#include <QApplication>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QLabel>
#include <QPushButton>
#include <QSlider>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using scadagent::Json;

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

Json waveform(double shift = 0.0)
{
  return {{"analysis", "tran"},
          {"samples", Json::array({{{"time", 0.0},
                                    {"voltages", {{"0", 0.0}, {"out", shift}}},
                                    {"currents", {{"R1", 0.001 + shift}}}},
                                   {{"time", 1e-6},
                                    {"voltages", {{"0", 0.0}, {"out", 1.0 + shift}}},
                                    {"currents", {{"R1", 0.0005 + shift}}}},
                                   {{"time", 2e-6},
                                    {"voltages", {{"0", 0.0}, {"out", 2.0 + shift}}},
                                    {"currents", {{"R1", 0.0002 + shift}}}},
                                   {{"time", 3e-6},
                                    {"voltages", {{"0", 0.0}, {"out", 1.5 + shift}}},
                                    {"currents", {{"R1", 0.0001 + shift}}}}})}};
}

void writeJson(const std::filesystem::path& path, const Json& data)
{
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  output.exceptions(std::ios::failbit | std::ios::badbit);
  output << data.dump() << '\n';
}

}  // namespace

int main(int argc, char **argv)
{
  QApplication const app(argc, argv);
  try {
    QTemporaryDir const temporary;
    require(temporary.isValid(), "could not create a waveform workspace");
    const auto root = std::filesystem::path(temporary.path().toStdWString());
    const auto customPath = root / "saved-waveform.json";
    Json seed = waveform();
    const Json published = scadagent::live::scope(root, {{"action", "publish"},
                                                         {"expectedRevision", 0},
                                                         {"index", 0},
                                                         {"signal", "V(out)"},
                                                         {"result", seed}});
    require(published.at("revision") == 1, "initial live scope publication should advance revision");

    QWidget *waveView = scadagent::qt::makeWaves(root);
    waveView->resize(1000, 620);
    waveView->show();
    auto *select = waveView->findChild<QComboBox *>("waveSignal");
    auto *zoom = waveView->findChild<QSlider *>("waveZoom");
    auto *scroll = waveView->findChild<QSlider *>("waveScroll");
    auto *plot = waveView->findChild<QWidget *>("wavePlot");
    auto const *cursor = waveView->findChild<QLabel *>("waveCursor");
    auto const *status = waveView->findChild<QLabel *>("waveStatus");
    auto *open = waveView->findChild<QPushButton *>("openWaveform");
    require(select && zoom && scroll && plot && cursor && status && open,
            "waveform widget should expose stable controls");
    QTest::qWait(350);
    require(select->count() == 3, "voltage and current channels should be selectable");
    require(cursor->text().contains("V(out)") && cursor->text().contains("V"),
            "cursor label should show signal name and unit");
    zoom->setValue(16);
    scroll->setValue(900);
    require(zoom->value() == 16 && scroll->value() == 900,
            "zoom and time window controls should be usable");

    const int currentIndex = select->findData(QStringLiteral("I(R1)"));
    require(currentIndex >= 0, "current channel should be listed");
    select->setCurrentIndex(currentIndex);
    QTest::qWait(100);
    Json selected = scadagent::live::scope(root, {{"action", "read"}});
    require(selected.at("signal") == "I(R1)" && selected.at("revision") == 2,
            "signal changes should synchronize with the live scope");
    const auto plotPos = QPoint(plot->width() * 3 / 4, plot->height() / 2);
    QTest::mouseClick(plot, Qt::LeftButton, Qt::NoModifier, plotPos);
    QTest::qWait(100);
    selected = scadagent::live::scope(root, {{"action", "read"}});
    require(selected.at("index") > 0 && selected.at("signal") == "I(R1)",
            "mouse cursor changes should publish sample selection");
    require(cursor->text().contains("A"), "current cursor should show amperes");
    QTest::keyClick(plot, Qt::Key_Home);
    QTest::qWait(80);
    selected = scadagent::live::scope(root, {{"action", "read"}});
    require(selected.at("index") == 0, "keyboard Home should move and publish the time cursor");

    if (argc == 2) {
      require(waveView->grab().save(QString::fromLocal8Bit(argv[1])),
              "could not save waveform screenshot");
    }

    Json reloaded = waveform(0.25);
    const Json latest = scadagent::live::scope(root, {{"action", "publish"},
                                                      {"expectedRevision", selected.at("revision")},
                                                      {"index", 3},
                                                      {"signal", "V(out)"},
                                                      {"result", reloaded}});
    const QString reloadText = "revision " + QString::number(latest.at("revision").get<int>());
    bool scopeReloaded = false;
    for (int attempt = 0; attempt < 60 && !scopeReloaded; ++attempt) {
      QCoreApplication::processEvents();
      scopeReloaded = status->text().contains(reloadText);
      if (!scopeReloaded) QTest::qWait(25);
    }
    require(scopeReloaded, "scope file changes should auto-reload into the waveform panel");
    require(cursor->text().contains("V(out)"), "file changes should reload selected signal and cursor");

    reloaded["analysis"] = "dc";
    reloaded["sweepUnit"] = "V";
    for (auto& sample : reloaded["samples"]) {
      sample["sweep"] = 3.0 - 1e6 * sample.at("time").get<double>();
      sample.erase("time");
    }
    (void)scadagent::live::scope(root, {{"action", "publish"},
                                        {"expectedRevision", latest.at("revision")},
                                        {"index", 1},
                                        {"signal", "V(out)"},
                                        {"result", reloaded}});
    for (int i = 0; i < 60 && !cursor->text().contains("2 V"); ++i) QTest::qWait(25);
    require(cursor->text().contains("2 V"), "descending DC cursor must display volts");
    QTest::keyClick(plot, Qt::Key_Home);
    QTest::qWait(80);
    require(scadagent::live::scope(root, {{"action", "read"}}).at("cursor").at("sweep") == 3,
            "DC cursor update");
    if (argc == 2)
      require(waveView->grab().save(QString::fromLocal8Bit(argv[1]) + ".dc.png"), "DC capture");
    // Load a user-saved transient JSON through the file picker and leave live-follow mode.
    writeJson(customPath, waveform(0.75));
    QTimer::singleShot(0, [&] {
      for (QWidget *top : QApplication::topLevelWidgets()) {
        auto *dialog = qobject_cast<QFileDialog *>(top);
        if (!dialog || dialog->objectName() != "waveFileDialog") continue;
        dialog->selectFile(QString::fromStdWString(customPath.wstring()));
        if (auto const *buttons = dialog->findChild<QDialogButtonBox *>())
          if (auto *openButton = buttons->button(QDialogButtonBox::Open)) openButton->click();
        return;
      }
    });
    QTest::mouseClick(open, Qt::LeftButton);
    bool customLoaded = false;
    for (int attempt = 0; attempt < 40 && !customLoaded; ++attempt) {
      QCoreApplication::processEvents();
      customLoaded = status->text().contains("saved-waveform.json");
      if (!customLoaded) QTest::qWait(25);
    }
    require(customLoaded, "file picker should load user-saved transient JSON");
    require(select->count() == 3, "user saved waveform should load and populate channels");
    waveView->close();
    delete waveView;
    std::cout << "Qt waveform widget tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Qt waveform widget test failed: " << error.what() << '\n';
    return 1;
  }
}
