#include <QString>
#include <QtCore/qtypes.h>
#include <exception>
#include "panel.h"

#include <QApplication>
#include <QMainWindow>
#include <QMenuBar>
#include <QMessageBox>
#include <QPixmap>
#include <QProcess>
#include <QTimer>

#include <filesystem>
#include <iostream>
#include <optional>

namespace {

std::filesystem::path local_path(const QString& path)
{
#ifdef _WIN32
  return {path.toStdWString()};
#else
  return std::filesystem::path(path.toStdString());
#endif
}

}  // namespace

int main(int argc, char **argv)
{
  QApplication app(argc, argv);
  QApplication::setApplicationName("OpenSCAD EDA Studio");
  QApplication::setOrganizationName("OpenSCAD");
  const auto arguments = app.arguments();
  std::optional<std::filesystem::path> root;
  std::optional<std::filesystem::path> screenshot;
  for (qsizetype index = 1; index < arguments.size(); ++index) {
    if (arguments[index] == "--root" && index + 1 < arguments.size()) {
      root = local_path(arguments[++index]);
    } else if (arguments[index] == "--screenshot" && index + 1 < arguments.size()) {
      screenshot = local_path(arguments[++index]);
    } else {
      std::cerr << "usage: openscad-eda-qt --root EXISTING_DIR [--screenshot PATH]\n";
      return 2;
    }
  }
  if (!root || !std::filesystem::is_directory(*root)) {
    std::cerr << "--root must name an existing directory\n";
    return 2;
  }

  try {
    QMainWindow window;
    window.setObjectName("edaStudioWindow");
    window.setWindowTitle("OpenSCAD EDA Studio");
    window.setMinimumSize(900, 620);
    window.resize(1320, 820);
    window.setCentralWidget(new scadagent::qt::Panel(*root, &window));
    auto *rescue = window.menuBar()->addMenu(QObject::tr("Hardware"));
    auto addRescue = [&](const QString& title, const QStringList& options) {
      rescue->addAction(title, &window, [&, options] {
        QString program = app.applicationDirPath() + "/openscad-rescue";
#ifdef _WIN32
        program += ".exe";
#endif
        if (!QProcess::startDetached(program, options, QString::fromStdU16String(root->u16string()))) {
          QMessageBox::warning(&window, "Rescue C", QObject::tr("Cannot launch openscad-rescue."));
        }
      });
    };
    addRescue(QObject::tr("Rescue C – offline demo"), {"--gui"});
    addRescue(QObject::tr("Rescue C – connect probe"), {"--gui", "--hardware"});
    window.show();
    if (screenshot) {
      const auto& target = *screenshot;
      QTimer::singleShot(850, &window, [&app, &window, target] {
        const QPixmap image = window.grab();
        if (image.isNull() || !image.save(QString::fromStdWString(target.wstring()))) {
          std::cerr << "could not capture Qt Studio screenshot\n";
          app.exit(3);
          return;
        }
        app.quit();
      });
    }
    return app.exec();
  } catch (const std::exception& error) {
    std::cerr << "openscad-eda-qt: " << error.what() << '\n';
    return 1;
  }
}
