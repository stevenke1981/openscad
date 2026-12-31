#include <QtCore/qtenvironmentvariables.h>
#include <QtCore/qobject.h>
#include <QtCore/qtestsupport_core.h>
#include "../qt/host.h"
#include <QAction>
#include <QApplication>
#include <QDockWidget>
#include <QFileInfo>
#include <QMainWindow>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QPixmap>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <cassert>

int main(int argc, char **argv)
{
  QApplication const app(argc, argv);
  QTemporaryDir const root;
  assert(root.isValid());
  QMainWindow window;
  window.resize(1280, 800);
  auto *menu = window.menuBar()->addMenu("Window");
  auto *action = scadagent::qt::installStudio(&window, menu);
  window.show();
  qputenv("OPENSCAD_EDA_ROOT", (root.path() + "/missing").toLocal8Bit());
  bool warned = false;
  QTimer::singleShot(50, &window, [&warned] {
    auto *warning = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
    assert(warning);
    warned = warning->text().contains("does not exist");
    warning->accept();
  });
  action->trigger();
  assert(warned);
  qputenv("OPENSCAD_EDA_ROOT", root.path().toLocal8Bit());
  action->trigger();
  QTest::qWait(180);
  auto *dock = window.findChild<QDockWidget *>("edaStudioDock");
  assert(dock && dock->isVisible() && dock->isFloating());
  assert(QFileInfo::exists(root.path() + "/.openscad-live.json"));
  auto *tabs = dock->findChild<QTabWidget *>("designTabs");
  assert(tabs && tabs->count() >= 3);
  auto *header = dock->findChild<QWidget *>("studioHeader");
  assert(header && header->grab().toImage().pixelColor(5, 5).lightness() < 100);
  auto const *viewport = dock->findChild<QScrollArea *>("edaViewport");
  assert(viewport && viewport->widgetResizable());
  dock->resize(660, 460);
  QTest::qWait(80);
  assert(viewport->horizontalScrollBar()->maximum() > 0 && viewport->verticalScrollBar()->maximum() > 0);
  dock->resize(1080, 700);
  dock->setFloating(false);
  auto *toggle = dock->findChild<QPushButton *>("toggleInspector");
  auto const *inspector = dock->findChild<QWidget *>("componentInspector");
  assert(toggle && inspector && toggle->isVisible() && !inspector->isVisible());
  toggle->click();
  assert(inspector->isVisible());
  toggle->click();
  assert(!inspector->isVisible());
  action->trigger();
  assert(dock->isHidden());
  action->trigger();
  assert(dock->isVisible());
  assert(window.findChildren<QDockWidget *>("edaStudioDock").size() == 1);
  tabs->setCurrentIndex(1);
  QTest::qWait(180);
  if (app.arguments().size() == 2) assert(window.grab().save(app.arguments().at(1)));
}
