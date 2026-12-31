#include <QtCore/qtestsupport_core.h>
#include <QtTest/qtestmouse.h>
#include <QtCore/qnamespace.h>
#include <QtCore/qpoint.h>
#include <QtWidgets/qwidget.h>
#include <QtTest/qtestkeyboard.h>
#include <QString>
#include <QDoubleSpinBox>
#include "../qt/panel.h"

#include "../live/live.h"
#include "agent.h"
#include "qt/route_controls.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QGraphicsView>
#include <QLabel>
#include <QMouseEvent>
#include <QPushButton>
#include <QTabWidget>
#include <QTest>
#include <QTemporaryDir>

#include <cstddef>
#include <exception>
#include <filesystem>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {
using scadagent::Json;

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

void waitUntil(const std::function<bool()>& predicate, const std::string& message)
{
  for (int attempt = 0; attempt < 150 && !predicate(); ++attempt) QTest::qWait(20);
  require(predicate(), message);
}

void clickPad(scadagent::qt::RouteControls const *controls, QGraphicsView const *view,
              const std::string& name)
{
  const auto point = controls->padScenePoint(name);
  if (!point) throw std::runtime_error("test pad missing from rendered board: " + name);
  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(point.value()));
  QTest::qWait(20);
}

void clickBend(QGraphicsView const *view, const QPointF& scene)
{
  QTest::mouseClick(view->viewport(), Qt::LeftButton, Qt::NoModifier, view->mapFromScene(scene));
  QTest::qWait(20);
}

void saveShot(const std::filesystem::path& directory, const char *name, QWidget& panel)
{
  if (directory.empty()) return;
  std::filesystem::create_directories(directory);
  require(panel.grab().save(QString::fromStdWString((directory / name).wstring())),
          std::string("could not save screenshot: ") + name);
}
}  // namespace

int main(int argc, char **argv)
{
  QApplication const app(argc, argv);
  try {
    const std::filesystem::path shots =
      argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path{};
    QTemporaryDir const temporary;
    require(temporary.isValid(), "could not create isolated route workspace");
    const auto root = std::filesystem::path(temporary.path().toStdWString());
    scadagent::qt::Panel panel(root);
    panel.resize(1280, 780);
    panel.show();
    QTest::qWait(100);

    auto *tabs = panel.findChild<QTabWidget *>("designTabs");
    auto *view = panel.findChild<QGraphicsView *>("boardView");
    auto *routeWidget = panel.findChild<QWidget *>("routeControls");
    auto const *route = dynamic_cast<scadagent::qt::RouteControls *>(routeWidget);
    auto *start = panel.findChild<QPushButton *>("routeStart");
    auto *preview = panel.findChild<QPushButton *>("routePreview");
    auto *apply = panel.findChild<QPushButton *>("routeApply");
    auto const *status = panel.findChild<QLabel *>("routeStatus");
    require(tabs && view && route && start && preview && apply && status,
            "route controls are missing from the Qt board tab");
    tabs->setCurrentIndex(1);
    QTest::qWait(80);
    Json state;
    auto *width = panel.findChild<QDoubleSpinBox *>("routeWidth");
    require(width, "missing width");
    width->setValue(0.5);
    QTest::mouseClick(start, Qt::LeftButton);
    clickPad(route, view, "V1.1");
    clickBend(view, route->scenePointForPhysical(8, 11));
    QTest::keyClick(view, Qt::Key_Backspace);
    require(status->text().contains("removed"), "Backspace did not remove a bend");
    QTest::keyClick(view, Qt::Key_Escape);
    require(start->isEnabled() && !apply->isEnabled(), "Escape did not cancel a draft");

    // Exercise the full EDA DRC failure path.
    QTest::mouseClick(start, Qt::LeftButton);
    clickPad(route, view, "V1.1");
    clickBend(view, route->scenePointForPhysical(8, 0.1));
    clickPad(route, view, "R1.1");
    QTest::mouseClick(preview, Qt::LeftButton);
    require(!apply->isEnabled(), "a route crossing a foreign net passed DRC");
    require(status->text().contains("DRC:"), "DRC violation was not shown in route status");
    saveShot(shots, "route-error.png", panel);
    QTest::mouseClick(panel.findChild<QPushButton *>("routeCancel"), Qt::LeftButton);

    // Regression: a first edit started at revision zero must not be rebased on an external change.
    QTest::mouseClick(start, Qt::LeftButton);
    clickPad(route, view, "V1.1");
    const QPointF bend = route->scenePointForPhysical(8, 11);
    clickBend(view, bend);
    clickPad(route, view, "R1.1");
    QTest::mouseClick(preview, Qt::LeftButton);
    require(apply->isEnabled(), "revision-zero route preview failed before conflict regression");
    state = scadagent::live::execute(root, Json{{"action", "read"}});
    Json upper;
    for (const auto& part : state.at("design").at("parts"))
      if (part.at("id") == "upper") {
        upper = part;
        break;
      }
    require(!upper.is_null(), "demo component missing for revision-zero regression");
    upper["value"] = 1500;
    scadagent::live::execute(
      root,
      Json{{"action", "apply"},
           {"expectedRevision", 0},
           {"changes", Json::array({{{"collection", "parts"}, {"id", "upper"}, {"after", upper}}})}});
    waitUntil([&] { return !apply->isEnabled(); },
              "revision-zero route was not invalidated after remote edit");
    require(status->text().contains("changed") || status->text().contains("conflict"),
            "revision-zero conflict was not shown");
    saveShot(shots, "route-conflict.png", panel);
    QTest::mouseClick(panel.findChild<QPushButton *>("routeCancel"), Qt::LeftButton);
    auto *undo = panel.findChild<QPushButton *>("undoButton");
    require(undo && undo->isEnabled(), "external edit could not be undone after conflict");
    QTest::mouseClick(undo, Qt::LeftButton);
    waitUntil([&] { return panel.currentRevision() == 2; },
              "revision-zero conflict undo did not advance revision");

    QTest::mouseClick(start, Qt::LeftButton);
    clickPad(route, view, "V1.1");
    // The bend sits inside the board and leaves clearance around the actual pads.
    clickBend(view, bend);
    clickPad(route, view, "R1.1");
    require(preview->isEnabled(), "completed pad/bend/pad route did not enable preview");
    QTest::mouseClick(preview, Qt::LeftButton);
    require(apply->isEnabled(),
            "valid route preview did not enable apply: " + status->text().toStdString());
    width->setValue(0.45);
    require(!apply->isEnabled(), "width change left stale preview active");
    QTest::mouseClick(preview, Qt::LeftButton);
    require(apply->isEnabled(), "preview after width change");
    saveShot(shots, "route-preview.png", panel);
    QTest::mouseClick(apply, Qt::LeftButton);
    waitUntil([&] { return panel.currentRevision() == 3; }, "route apply revision did not appear");
    state = scadagent::live::execute(root, Json{{"action", "read"}});
    require(state.at("design").at("board").at("traces").size() == 4,
            "route apply did not publish a fourth trace");

    undo = panel.findChild<QPushButton *>("undoButton");
    require(undo && undo->isEnabled(), "undo did not become available after route apply");
    QTest::mouseClick(undo, Qt::LeftButton);
    waitUntil([&] { return panel.currentRevision() == 4; }, "route undo revision did not appear");
    state = scadagent::live::execute(root, Json{{"action", "read"}});
    require(state.at("design").at("board").at("traces").size() == 3,
            "undo did not remove the routed trace");

    // A wrong-net endpoint is rejected with a stable, visible explanation.
    QTest::mouseClick(start, Qt::LeftButton);
    clickPad(route, view, "V1.1");
    clickPad(route, view, "R1.2");
    require(status->text().contains("expected vin", Qt::CaseInsensitive) &&
              status->text().contains("mid", Qt::CaseInsensitive) && !apply->isEnabled(),
            "wrong-net pad click did not report the expected net");
    QTest::mouseClick(panel.findChild<QPushButton *>("routeCancel"), Qt::LeftButton);

    // Exercise an actual layer split and drilled via on an explicit 2-layer stackup.
    state = scadagent::live::execute(root, Json{{"action", "read"}});
    Json viaProject = state.at("project");
    viaProject["origin"]["board"]["layers"] = 2;
    const auto viaRoot = root / "via-workspace";
    std::filesystem::create_directory(viaRoot);
    scadagent::live::execute(viaRoot, Json{{"action", "init"}, {"project", viaProject}});
    scadagent::qt::Panel viaPanel(viaRoot);
    viaPanel.resize(1280, 780);
    viaPanel.show();
    QTest::qWait(100);
    auto *viaTabs = viaPanel.findChild<QTabWidget *>("designTabs");
    auto const *viaView = viaPanel.findChild<QGraphicsView *>("boardView");
    auto const *viaRoute =
      dynamic_cast<scadagent::qt::RouteControls *>(viaPanel.findChild<QWidget *>("routeControls"));
    auto *viaCheck = viaPanel.findChild<QCheckBox *>("routeVia");
    auto *toLayer = viaPanel.findChild<QComboBox *>("routeViaToLayer");
    auto *viaStart = viaPanel.findChild<QPushButton *>("routeStart");
    auto *viaPreview = viaPanel.findChild<QPushButton *>("routePreview");
    auto *viaApply = viaPanel.findChild<QPushButton *>("routeApply");
    require(viaTabs && viaView && viaRoute && viaCheck && toLayer && viaStart && viaPreview && viaApply,
            "through-via controls are unavailable on a 2-layer board");
    require(viaCheck->isEnabled(), "explicit stackup did not enable through-via controls");
    viaTabs->setCurrentIndex(1);
    QTest::qWait(80);
    toLayer->setCurrentIndex(toLayer->findData(2));
    viaCheck->setChecked(true);
    QTest::mouseClick(viaStart, Qt::LeftButton);
    clickPad(viaRoute, viaView, "V1.1");
    clickBend(viaView, viaRoute->scenePointForPhysical(8, 11));
    clickPad(viaRoute, viaView, "R1.1");
    QTest::mouseClick(viaPreview, Qt::LeftButton);
    require(viaApply->isEnabled(), "through-via preview failed: " +
                                     viaPanel.findChild<QLabel *>("routeStatus")->text().toStdString());
    saveShot(shots, "route-via-preview.png", viaPanel);
    QTest::mouseClick(viaApply, Qt::LeftButton);
    const Json viaState = scadagent::live::execute(viaRoot, Json{{"action", "read"}});
    require(viaState.at("design").at("board").at("vias").size() == 1,
            "through-via apply did not publish a via");
    require(viaState.at("design").at("board").at("traces").size() == 5,
            "through-via apply did not publish both layer segments");

    const auto blindRoot = root / "blind-workspace";
    std::filesystem::create_directory(blindRoot);
    auto four = viaProject;
    four["origin"]["board"]["layers"] = 4;
    scadagent::live::execute(blindRoot, {{"action", "init"}, {"project", four}});
    scadagent::qt::Panel blindPanel(blindRoot);
    blindPanel.resize(1100, 720);
    blindPanel.show();
    blindPanel.findChild<QTabWidget *>("designTabs")->setCurrentIndex(1);
    QTest::qWait(100);
    const auto *blindView = blindPanel.findChild<QGraphicsView *>("boardView");
    const auto *blindControls =
      dynamic_cast<scadagent::qt::RouteControls *>(blindPanel.findChild<QWidget *>("routeControls"));
    auto *kind = blindPanel.findChild<QComboBox *>("routeViaKind");
    auto *checkVia = blindPanel.findChild<QCheckBox *>("routeVia");
    auto *applyVia = blindPanel.findChild<QPushButton *>("routeApply");
    auto *previewVia = blindPanel.findChild<QPushButton *>("routePreview");
    require(blindControls && blindView && kind && checkVia && applyVia && previewVia,
            "Missing blind via controls");
    checkVia->setChecked(true);
    require(kind->isEnabled() && kind->count() == 3, "Four-layer via selector missing");
    kind->setCurrentIndex(kind->findData("buried"));
    QTest::mouseClick(blindPanel.findChild<QPushButton *>("routeStart"), Qt::LeftButton);
    clickPad(blindControls, blindView, "V1.1");
    clickBend(blindView, blindControls->scenePointForPhysical(8, 11));
    clickPad(blindControls, blindView, "R1.1");
    QTest::mouseClick(previewVia, Qt::LeftButton);
    require(!applyVia->isEnabled(), "Buried via cannot touch L1");
    kind->setCurrentIndex(kind->findData("blind"));
    QTest::mouseClick(previewVia, Qt::LeftButton);
    require(applyVia->isEnabled(), "L1 to L2 blind via rejected");
    saveShot(shots, "route-blind-preview.png", blindPanel);
    QTest::mouseClick(applyVia, Qt::LeftButton);
    const Json blindState = scadagent::live::execute(blindRoot, {{"action", "read"}});
    const auto& bore = blindState.at("design").at("board").at("vias").at(0);
    require(bore.at("kind") == "blind" && bore.at("fromLayer") == 1 && bore.at("toLayer") == 2,
            "Via span lost");
    blindPanel.close();

    // Live shove candidate follows the mouse, then the final preview and atomic apply preserve DRC.
    const auto shoveRoot = root / "shove-workspace";
    std::filesystem::create_directory(shoveRoot);
    scadagent::live::execute(shoveRoot, Json{{"action", "init"}, {"project", viaProject}});
    scadagent::qt::Panel shovePanel(shoveRoot);
    shovePanel.resize(1280, 780);
    shovePanel.show();
    QTest::qWait(100);
    auto *shoveTabs = shovePanel.findChild<QTabWidget *>("designTabs");
    auto const *shoveView = shovePanel.findChild<QGraphicsView *>("boardView");
    auto const *shoveRoute =
      dynamic_cast<scadagent::qt::RouteControls *>(shovePanel.findChild<QWidget *>("routeControls"));
    auto *shoveToggle = shovePanel.findChild<QCheckBox *>("routeShove");
    auto *shoveStart = shovePanel.findChild<QPushButton *>("routeStart");
    auto *shovePreview = shovePanel.findChild<QPushButton *>("routePreview");
    auto *shoveApply = shovePanel.findChild<QPushButton *>("routeApply");
    auto const *shoveStatus = shovePanel.findChild<QLabel *>("routeStatus");
    require(shoveTabs && shoveView && shoveRoute && shoveToggle && shoveStart && shovePreview &&
              shoveApply && shoveStatus,
            "interactive shove controls are missing");
    shoveTabs->setCurrentIndex(1);
    QTest::qWait(80);
    const Json shoveBefore = scadagent::live::execute(shoveRoot, Json{{"action", "read"}});
    shoveToggle->setChecked(true);
    QTest::mouseClick(shoveStart, Qt::LeftButton);
    clickPad(shoveRoute, shoveView, "V1.1");
    QTest::mouseMove(shoveView->viewport(),
                     shoveView->mapFromScene(shoveRoute->scenePointForPhysical(8, 19)));
    QTest::keyClick(const_cast<QGraphicsView *>(shoveView), Qt::Key_Escape);
    QTest::qWait(110);
    require(!shoveApply->isEnabled() && shoveStatus->text().contains("cancelled"),
            "Esc did not cancel a pending shove candidate");
    QTest::mouseClick(shoveStart, Qt::LeftButton);
    clickPad(shoveRoute, shoveView, "V1.1");
    clickBend(shoveView, shoveRoute->scenePointForPhysical(8, 19));
    const auto targetPoint = shoveRoute->padScenePoint("R1.1");
    if (!targetPoint) throw std::runtime_error("shove target pad missing");
    const QPoint targetViewport = shoveView->mapFromScene(targetPoint.value());
    QTest::mouseMove(shoveView->viewport(), targetViewport);
    QTest::mouseMove(const_cast<QGraphicsView *>(shoveView),
                     shoveView->viewport()->mapTo(shoveView, targetViewport));
    QMouseEvent moveEvent(QEvent::MouseMove, QPointF(targetViewport),
                          QPointF(shoveView->viewport()->mapToGlobal(targetViewport)), Qt::NoButton,
                          Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(shoveView->viewport(), &moveEvent);
    // t3 runs up to y=29. A shortcut below the pads would silently
    // exceed the default 5 mm displacement even with both ends preserved.
    waitUntil([&] { return shoveStatus->text().contains("Shove blocked"); },
              "Default push limit must reject the shortcut");
    require(!shoveApply->isEnabled(), "Blocked shove must not be applicable");
    saveShot(shots, "route-shove-limit.png", shovePanel);
    auto *limit = shovePanel.findChild<QDoubleSpinBox *>("routeMaxPush");
    require(limit && limit->isEnabled(), "Shove displacement control missing");
    limit->setValue(20);
    QApplication::sendEvent(shoveView->viewport(), &moveEvent);
    bool shoveDisplaced = false;
    for (int attempt = 0; attempt < 150 && !shoveDisplaced; ++attempt) {
      shoveDisplaced = shoveStatus->text().contains("track(s) displaced");
      if (!shoveDisplaced) QTest::qWait(20);
    }
    require(shoveDisplaced, "debounced cursor preview did not displace a conflicting trace: " +
                              shoveStatus->text().toStdString());
    saveShot(shots, "route-shove-preview.png", shovePanel);
    clickPad(shoveRoute, shoveView, "R1.1");
    QTest::mouseClick(shovePreview, Qt::LeftButton);
    require(shoveApply->isEnabled(),
            "atomic shove DRC preview did not pass: " + shoveStatus->text().toStdString());
    saveShot(shots, "route-shove-drc.png", shovePanel);
    QTest::mouseClick(shoveApply, Qt::LeftButton);
    waitUntil(
      [&] { return shovePanel.currentRevision() == shoveBefore.at("revision").get<std::size_t>() + 1; },
      "atomic shove apply did not publish one revision");
    const Json shoveAfter = scadagent::live::execute(shoveRoot, Json{{"action", "read"}});
    bool movedExisting = false;
    for (const auto& beforeTrace : shoveBefore.at("design").at("board").at("traces"))
      for (const auto& afterTrace : shoveAfter.at("design").at("board").at("traces"))
        if (beforeTrace.at("id") == afterTrace.at("id") &&
            beforeTrace.at("points") != afterTrace.at("points"))
          movedExisting = true;
    require(movedExisting, "shove apply did not publish displaced trace geometry");

    std::cout << "PASS Qt route, DRC, via, revision conflict, and interactive shove preview/apply\n";
  } catch (const std::exception& error) {
    std::cerr << "FAIL Qt route interaction: " << error.what() << '\n';
    return 1;
  }
}
