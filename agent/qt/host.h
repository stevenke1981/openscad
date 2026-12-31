#pragma once
#include <QtPlugin>

class QMainWindow;
class QMenu;
class QWidget;
class QAction;
class QString;

namespace scadagent::qt {
// The host stays C++17. Keep ownership and data at the Qt ABI boundary.
struct StudioFactory {
  virtual ~StudioFactory() = default;
  virtual QWidget *create(const QString& root, QWidget *parent, QString& error) noexcept = 0;
};
QAction *installStudio(QMainWindow *window, QMenu *menu);
}  // namespace scadagent::qt

#define OPENSCAD_STUDIO_IID "org.openscad.EDA.StudioFactory/1.0"
Q_DECLARE_INTERFACE(scadagent::qt::StudioFactory, OPENSCAD_STUDIO_IID)
