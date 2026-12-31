#include "agent.h"
#include <utility>
#include <exception>
#include <QtCore/qnamespace.h>
#include <QtCore/qstringliteral.h>
#include <QtCore/qtestsupport_core.h>
#include <QtTest/qtestmouse.h>
#include "../qt/panel.h"
#include "../live/live.h"

#include <QApplication>
#include <QGraphicsView>
#include <QComboBox>
#include <QLineEdit>
#include <QPushButton>
#include <QTest>
#include <QTemporaryDir>

#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>

using scadagent::Json;
namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

Json change_value(const Json& state, const std::string& id, double value)
{
  for (const auto& part : state.at("design").at("parts")) {
    if (part.at("id").get<std::string>() != id) continue;
    Json after = part;
    after["value"] = value;
    return Json::array({Json{{"collection", "parts"}, {"id", id}, {"after", std::move(after)}}});
  }
  throw std::runtime_error("test component was not found: " + id);
}

}  // namespace

int main(int argc, char **argv)
{
  QApplication const app(argc, argv);
  try {
    QTemporaryDir const temporary;
    require(temporary.isValid(), "could not create an isolated live workspace");
    const std::filesystem::path root = temporary.path().toStdU16String();
    scadagent::qt::Panel panel(root);
    panel.resize(1180, 760);
    panel.show();
    QTest::qWait(120);
    require(panel.currentRevision() == 0, "fresh live workspace should begin at revision zero");
    require(panel.findChild<QGraphicsView *>("schematicView") != nullptr,
            "panel should contain a schematic graphics view");
    require(panel.findChild<QGraphicsView *>("boardView") != nullptr,
            "panel should contain a board graphics view");
    auto *selector = panel.findChild<QComboBox *>("componentSelector");
    auto *value = panel.findChild<QLineEdit *>("componentValue");
    auto *preview = panel.findChild<QPushButton *>("previewButton");
    auto *apply = panel.findChild<QPushButton *>("applyButton");
    require(selector && value && preview && apply, "editable controls should have stable object names");

    Json state = scadagent::live::execute(root, Json{{"action", "read"}});
    scadagent::live::execute(root, Json{{"action", "apply"},
                                        {"expectedRevision", 0},
                                        {"changes", change_value(state, "lower", 1200.0)}});
    QTest::qWait(1150);
    require(panel.currentRevision() == 1, "timer should observe an independent client's revision");
    require(!panel.hasConflict(), "unpreviewed state should advance cleanly after a remote update");

    const int selected = selector->findData(QStringLiteral("upper"));
    require(selected >= 0, "upper resistor should be selectable");
    selector->setCurrentIndex(selected);
    value->setText(QStringLiteral("1500"));
    QTest::mouseClick(preview, Qt::LeftButton);
    require(apply->isEnabled(), "valid preview should enable Apply");

    state = scadagent::live::execute(root, Json{{"action", "read"}});
    scadagent::live::execute(root, Json{{"action", "apply"},
                                        {"expectedRevision", 1},
                                        {"changes", change_value(state, "lower", 1250.0)}});
    QTest::qWait(1150);
    require(panel.hasConflict(), "timer should flag a remote edit after a local preview");
    require(!apply->isEnabled(), "stale preview must not be applied");

    panel.refreshNow();
    require(panel.currentRevision() == 2 && !panel.hasConflict(),
            "refresh should adopt the current live revision");
    value->setText(QStringLiteral("1500"));
    QTest::mouseClick(preview, Qt::LeftButton);
    require(apply->isEnabled(), "preview against the fresh revision should be applicable");
    QTest::mouseClick(apply, Qt::LeftButton);

    const Json result = scadagent::live::execute(root, Json{{"action", "read"}});
    require(result.at("revision") == 3, "local Apply should publish the third revision");
    bool foundUpper = false;
    bool foundLower = false;
    for (const auto& part : result.at("design").at("parts")) {
      if (part.at("id") == "upper") foundUpper = part.at("value") == 1500.0;
      if (part.at("id") == "lower") foundLower = part.at("value") == 1250.0;
    }
    require(foundUpper && foundLower, "local and independent edits should both be preserved");
    std::cout << "Qt live panel tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "Qt live panel test failed: " << error.what() << '\n';
    return 1;
  }
}
