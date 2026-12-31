#include <QtCore/qtmetamacros.h>
#include "host.h"
#include "panel.h"
#include <QObject>
#include <QDockWidget>
#include <QFrame>
#include <QLayout>
#include <QPushButton>
#include <QScrollArea>
#include <QTabWidget>
#include <memory>
#include <QString>
#include <exception>
#include <filesystem>

namespace scadagent::qt {
namespace {
class StudioPlugin final : public QObject, public StudioFactory
{
  Q_OBJECT
  Q_PLUGIN_METADATA(IID OPENSCAD_STUDIO_IID)
  Q_INTERFACES(scadagent::qt::StudioFactory)
public:
  QWidget *create(const QString& root, QWidget *parent, QString& error) noexcept override
  {
    try {
      // A dock may be narrower than the PCB controls on a scaled display.
      auto viewport = std::make_unique<QScrollArea>(parent);
      viewport->setObjectName("edaViewport");
      viewport->setFrameShape(QFrame::NoFrame);
      viewport->setWidgetResizable(true);
      auto *panel = new Panel(std::filesystem::path(root.toStdU16String()), viewport.get());
      if (auto const *dock = qobject_cast<QDockWidget *>(parent)) {
        auto *tabs = panel->findChild<QTabWidget *>("designTabs");
        auto *inspector = panel->findChild<QWidget *>("componentInspector");
        auto *title = panel->findChild<QWidget *>("studioTitle");
        auto *toggle = new QPushButton(tr("Components"), tabs);
        toggle->setObjectName("toggleInspector");
        toggle->setCheckable(true);
        tabs->setCornerWidget(toggle);
        connect(toggle, &QPushButton::toggled, inspector, &QWidget::setVisible);
        auto const adapt = [=](bool floating) {
          // Keep the plot and route controls visible next to the 3D viewport.
          panel->setMinimumSize(0, 0);
          panel->layout()->setContentsMargins(floating ? 20 : 6, floating ? 16 : 6, floating ? 20 : 6,
                                              floating ? 16 : 6);
          panel->layout()->setSpacing(floating ? 14 : 6);
          title->setVisible(floating);
          toggle->setVisible(!floating);
          toggle->setChecked(floating);
          inspector->setVisible(floating);
        };
        connect(dock, &QDockWidget::topLevelChanged, panel, adapt);
        adapt(dock->isFloating());
      }
      viewport->setWidget(panel);
      return viewport.release();
    } catch (const std::exception& e) {
      error = QString::fromUtf8(e.what());
    } catch (...) {
      error = tr("Could not open the EDA workspace.");
    }
    return nullptr;
  }
};
}  // namespace
}  // namespace scadagent::qt
#include "plugin.moc"
