#include "agent.h"
#include <QtCore/qnamespace.h>
#include <QtCore/qtypes.h>
#include <QtCore/qtestsupport_core.h>
#include <QtTest/qtestkeyboard.h>
#include "qt/panel.h"
#include <QApplication>
#include <QByteArray>
#include <QComboBox>
#include <QLineEdit>
#include <QProcess>
#include <QPushButton>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <cassert>
#include <string>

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
  server.closeWriteChannel();
  assert(server.waitForFinished(3000) && server.exitCode() == 0);
}
