#include "host.h"
#include <QtCore/qnamespace.h>
#include <QtCore/qtenvironmentvariables.h>
#include <QAction>
#include <QCoreApplication>
#include <QDir>
#include <QDockWidget>
#include <QFileDialog>
#include <QMainWindow>
#include <QMenu>
#include <QMessageBox>
#include <QObject>
#include <QPluginLoader>
#include <QString>
#include <QWidget>
#include <memory>

namespace scadagent::qt {
QAction *installStudio(QMainWindow *window, QMenu *menu)
{
  auto *action = menu->addAction(QObject::tr("EDA Studio"));
  action->setObjectName("windowActionToggleEDAStudio");
  auto *loader =
    new QPluginLoader(QCoreApplication::applicationDirPath() + "/openscad-eda-panel", window);
  QObject::connect(action, &QAction::triggered, window, [window, action, loader] {
    if (auto *dock = window->findChild<QDockWidget *>("edaStudioDock", Qt::FindDirectChildrenOnly)) {
      dock->setVisible(dock->isHidden());
      if (dock->isVisible()) dock->raise();
      return;
    }
    const auto title = action->text();
    auto *factory = qobject_cast<StudioFactory *>(loader->instance());
    if (!factory) {
      QMessageBox::warning(
        window, title,
        QObject::tr("Install the matching openscad-eda-panel Qt plugin beside OpenSCAD.\n%1")
          .arg(loader->errorString()));
      return;
    }
    QString root = qEnvironmentVariable("OPENSCAD_EDA_ROOT");
    if (root.isEmpty())
      root = QFileDialog::getExistingDirectory(window, QObject::tr("Choose EDA workspace"));
    if (root.isEmpty()) return;
    if (!QDir(root).exists()) {
      QMessageBox::warning(window, title, QObject::tr("EDA workspace does not exist: %1").arg(root));
      return;
    }
    auto dock = std::make_unique<QDockWidget>(title, window);
    dock->setObjectName("edaStudioDock");
    QString error;
    auto *panel = factory->create(QDir(root).absolutePath(), dock.get(), error);
    if (!panel) {
      QMessageBox::warning(window, title, error);
      return;
    }
    dock->setWidget(panel);
    auto *widget = dock.get();
    window->addDockWidget(Qt::RightDockWidgetArea, dock.release());
    // Start detached to preserve the editor and viewport on smaller screens.
    widget->setFloating(true);
    widget->resize(1080, 700);
    widget->show();
  });
  return action;
}
}  // namespace scadagent::qt
