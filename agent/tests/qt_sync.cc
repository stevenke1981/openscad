#include "agent.h"
#include <QtCore/qnamespace.h>
#include <QtCore/qtypes.h>
#include <QtCore/qtestsupport_core.h>
#include <QtTest/qtestkeyboard.h>
#include <QtCore/qfiledevice.h>
#include "qt/panel.h"
#include <QApplication>
#include <QByteArray>
#include <QComboBox>
#include <QFile>
#include <QLabel>
#include <QPalette>
#include <QColor>
#include <QPixmap>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <cassert>
#include <string>
#include <stdexcept>

int main(int argc, char **argv)
{
  using scadagent::Json;
  QApplication const app(argc, argv);
  QTemporaryDir const temp;
  assert(temp.isValid());
  scadagent::qt::Panel panel(temp.path().toStdU16String());
  panel.resize(1160, 740);
  panel.show();
  QTest::qWait(80);
  QProcess server;
  server.start(app.arguments().at(1), {"--root", temp.path(), "mcp"});
  assert(server.waitForStarted());
  const auto send = [&](int id, const std::string& method, const Json& params) {
    Json message{{"jsonrpc", "2.0"}, {"method", method}, {"params", params}};
    if (id) message["id"] = id;
    const auto bytes = message.dump() + "\n";
    assert(server.write(QByteArray::fromStdString(bytes)) == static_cast<qint64>(bytes.size()));
    assert(server.waitForBytesWritten());
  };
  const auto read = [&]() {
    while (!server.canReadLine()) assert(server.waitForReadyRead(4000));
    return Json::parse(server.readLine().toStdString());
  };
  const Json resource{{"uri", "openscad://live"}};
  send(1, "initialize", Json::object());
  assert(read().at("id") == 1);
  send(0, "notifications/initialized", Json::object());
  send(2, "resources/subscribe", resource);
  assert(read().at("id") == 2);
  auto *selector = panel.findChild<QComboBox *>("componentSelector");
  auto *field = panel.findChild<QLineEdit *>("componentValue");
  auto *preview = panel.findChild<QPushButton *>("previewButton");
  auto *apply = panel.findChild<QPushButton *>("applyButton");
  assert(selector && field && preview && apply);
  selector->setCurrentIndex(selector->findData("upper"));
  field->setFocus();
  field->selectAll();
  QTest::keyClicks(field, "1700");
  preview->setFocus();
  QTest::keyClick(preview, Qt::Key_Space);
  assert(apply->isEnabled());
  QTest::keyClick(preview, Qt::Key_Tab);
  assert(apply->hasFocus());
  QTest::keyClick(apply, Qt::Key_Space);
  assert(panel.currentRevision() == 1);
  const auto notice = read();
  assert(notice.at("method") == "notifications/resources/updated" && notice.at("params") == resource);
  send(3, "resources/read", resource);
  const auto file = Json::parse(read().at("result").at("contents").at(0).at("text").get<std::string>());
  assert(file.at("revision") == 1);
  send(4, "tools/call",
       {{"name", "live"}, {"arguments", {{"action", "undo"}, {"expectedRevision", 1}}}});
  auto reply = read();
  if (!reply.contains("id")) reply = read();
  assert(reply.at("result").at("structuredContent").at("revision") == 2);
  for (int i = 0; i < 40 && panel.currentRevision() != 2; ++i) QTest::qWait(100);
  assert(panel.currentRevision() == 2 && !panel.hasConflict());
  selector->setCurrentIndex(selector->findData("upper"));
  assert(field->text().toDouble() == 1000);
  if (app.arguments().size() == 3) {
    const auto dir = app.arguments().at(2);
    assert(panel.grab().save(dir + "/schematic.png"));
    panel.findChild<QTabWidget *>("designTabs")->setCurrentIndex(1);
    panel.resize(930, 650);
    QTest::qWait(150);
    assert(panel.grab().save(dir + "/board.png"));
  }
  // Keep both subscriptions alive while an external waveform replaces the view.
  auto *tabs = panel.findChild<QTabWidget *>("designTabs");
  assert(tabs);
  tabs->setCurrentIndex(2);
  const Json scope{{"uri", "openscad://scope"}};
  send(5, "resources/subscribe", scope);
  const auto until = [&](int id) {
    for (int i = 0; i < 10; ++i) {
      auto item = read();
      if (item.value("id", 0) == id) return item.at("result");
    }
    throw std::runtime_error("Missing MCP response");
  };
  (void)until(5);
  QFile example(DEVICE_EXAMPLE);
  assert(example.open(QIODevice::ReadOnly));
  send(9, "tools/call",
       {{"name", "device"}, {"arguments", Json::parse(example.readAll().toStdString())}});
  const auto simulation = until(9).at("structuredContent");
  assert(simulation.at("samples").size() == 80);
  const Json publish{{"action", "publish"},
                     {"expectedRevision", 0},
                     {"index", 32},
                     {"signal", "V(drain)"},
                     {"result", simulation}};
  send(6, "tools/call", {{"name", "scope"}, {"arguments", publish}});
  assert(until(6).at("structuredContent").at("revision") == 1);
  const auto waitScope = [&] {
    for (int i = 0; i < 5; ++i) {
      auto item = read();
      if (item.value("method", "") == "notifications/resources/updated" && item.at("params") == scope)
        return;
    }
    assert(false);
  };
  waitScope();
  auto *channels = panel.findChild<QComboBox *>("waveSignal");
  assert(channels);
  for (int i = 0; i < 40 && channels->currentData() != "V(drain)"; ++i) QTest::qWait(100);
  assert(channels->currentData() == "V(drain)" && channels->findData("I(rc)") >= 0);
  if (app.arguments().size() == 3) {
    const auto dir = app.arguments().at(2);
    QTest::qWait(100);
    assert(panel.grab().save(dir + "/scope.png"));
    panel.resize(1320, 820);
    auto palette = app.palette();
    for (auto const role : {QPalette::Window, QPalette::Button, QPalette::Base})
      palette.setColor(role, QColor("#202c37"));
    for (auto const role : {QPalette::WindowText, QPalette::ButtonText, QPalette::Text})
      palette.setColor(role, QColor("#f2f6fa"));
    QApplication::setPalette(palette);
    QTest::qWait(180);
    assert(panel.grab().save(dir + "/dark.png"));
    tabs->setCurrentIndex(1);
    QTest::qWait(150);
    auto const *status = panel.findChild<QLabel *>("routeStatus");
    assert(status && status->palette().color(QPalette::WindowText).lightness() > 160);
    assert(panel.grab().save(dir + "/dark-board.png"));
    tabs->setCurrentIndex(2);
  }
  channels->setCurrentIndex(channels->findData("I(rc)"));
  QTest::qWait(180);
  waitScope();
  send(7, "resources/read", scope);
  const auto wave = Json::parse(until(7).at("contents").at(0).at("text").get<std::string>());
  assert(wave.at("signal") == "I(rc)" && wave.at("revision") == 2);
  assert(panel.currentRevision() == 2);
  send(8, "resources/unsubscribe", scope);
  (void)until(8);
  server.closeWriteChannel();
  assert(server.waitForFinished(3000) && server.exitCode() == 0);
}
