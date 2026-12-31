#include <QtWidgets>
#include <iostream>
#include <thread>
#include "../firmware/policy.hpp"

using Obj = QJsonObject;
using Arr = QJsonArray;
using Val = QJsonValue;
using Str = QString;
static_assert(rescue::rail(1699) == 0 && rescue::rail(1700) == 18 && rescue::rail(1920) == 18 &&
              rescue::rail(1921) == 0);
static_assert(rescue::rail(3150) == 33 && rescue::rail(3450) == 33 && rescue::rail(3451) == 0);
static_assert(!rescue::safe(false, true, 18, 1800) && !rescue::safe(true, true, 18, 3300));
static_assert(rescue::match(1800, 239, 96, 23) && !rescue::match(3300, 239, 96, 23));
static_assert(rescue::match(3300, 239, 64, 23) && !rescue::match(1800, 239, 64, 23));

QByteArray json(const Obj& v)
{
  return QJsonDocument(v).toJson(QJsonDocument::Compact);
}
void send(const Obj& v)
{
  std::cout << json(v).constData() << std::endl;
}
Obj error(Str text)
{
  return {{"ok", false}, {"error", text}};
}
const QStringList keys = {"target", "port", "volts", "directory", "image", "id", "original", "sha256"};
const QStringList actions = {"help", "doctor", "status", "set",     "ports",  "sense",
                             "plan", "backup", "verify", "program", "history"};
const QStringList targets = {"demo", "esp32", "esp32s3", "esp32c3", "nor"};
const QStringList tips = {
  "8 KiB 記憶體模擬。此模式不會讀寫實機。", "J1 / JP1 • BOOT IO0 • RX IO3 • TX IO1 • 3.3 V",
  "J1 / JP1 • BOOT IO0 • RX IO44 • TX IO43 • 3.3 V", "J1 / JP1 • BOOT IO9 • RX IO20 • TX IO21 • 3.3 V",
  "X1 • M + JP5 • JP4 selects voltage • W only for write"};
struct Station {
  Obj state{{"target", "demo"}, {"port", "COM7"}, {"volts", "3.30"}, {"directory", "backup-01"}};
  bool hardware = false, writing = false, busy = false, notify = false, ready = false;
  const QString root = QDir::currentPath();
  std::function<void(Obj)> update;
  Obj view()
  {
    return {{"ok", true},
            {"busy", busy},
            {"settings", state},
            {"hardware", hardware},
            {"writeAccess", writing},
            {"hint", tips.at(targets.indexOf(state["target"].toString()))},
            {"workspace", root}};
  }
  void changed(const Obj& data)
  {
    if (update) update(data);
    if (notify && ready)
      send({{"jsonrpc", "2.0"},
            {"method", "notifications/message"},
            {"params", Obj{{"level", "info"}, {"logger", "rescue-c"}, {"data", data}}}});
  }
  Obj run(const QStringList& args)
  {
    busy = true;
    changed(view());
    QProcess p;
    p.setWorkingDirectory(root);
    p.setProgram(qEnvironmentVariable("RESCUE_PYTHON", "python"));
    p.setArguments(QStringList{"-I", "-B", QCoreApplication::applicationDirPath() + "/rescue.py"} +
                   args);
    p.start();
    bool ok = p.waitForStarted(4000);
    if (ok) {
      while (p.state() != QProcess::NotRunning) {
        p.waitForFinished(40);
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
      }
    }
    busy = false;
    auto out = p.readAllStandardOutput().trimmed();
    auto doc = QJsonDocument::fromJson(out.mid(out.lastIndexOf('\n') + 1));
    if (!ok || p.exitCode() != 0 || p.exitStatus() != QProcess::NormalExit || doc.isNull()) {
      auto detail = QString::fromUtf8(p.readAllStandardError()).right(800);
      return error(detail.isEmpty() ? "Check RESCUE_PYTHON, esptool 5.7.0, pyserial 3.5 and rescue.py"
                                    : detail);
    }
    return {{"ok", true}, {"result", doc.isArray() ? Val(doc.array()) : Val(doc.object())}};
  }
  Obj call(Str action, Obj input = {})
  {
    if (action == "status") return view();
    if (action == "help")
      return {
        {"ok", true},
        {"usage", "openscad-rescue ACTION [JSON] [--hardware] [--allow-write] | --gui [--mcp] | --mcp"},
        {"actions", Arr::fromStringList(actions)},
        {"fields", Arr::fromStringList(keys)},
        {"targets", Arr::fromStringList(targets)},
        {"notes",
         "Use string fields. Demo is default. Run in a dedicated working directory. Unique output "
         "folder per action. Require id, original and sha256 for program. J2 SWD uses JTAG alternative "
         "SWD firmware."}};
    if (busy) return error("Busy. Check status before another operation.");
    if (!actions.contains(action)) return error("Unknown action. Use help.");
    Obj next = state;
    for (auto k : input.keys()) {
      if (!keys.contains(k) || !input[k].isString() || input[k].toString().size() > 200)
        return error("Unknown or invalid field: " + k);
      next[k] = input[k];
    }
    auto s = [&](Str k) { return next[k].toString(); };
    auto target = s("target");
    auto port = s("port");
    if (!targets.contains(target)) return error("Unsupported target");
    if (action == "set") {
      state = next;
      auto v = view();
      changed(v);
      return v;
    }
    if (action == "history") {
      Arr a;
      QDir dir(root);
      for (const auto& d :
           dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks, QDir::Time)) {
        QFile f(d.filePath() + "/receipt.json");
        if (!QFileInfo(f).isSymLink() && f.size() < 4096 && f.open(QIODevice::ReadOnly)) {
          auto r = QJsonDocument::fromJson(f.readAll()).object();
          if (r.contains("target") && r.contains("original"))
            a.append(Obj{{"directory", d.fileName()},
                         {"target", r["target"]},
                         {"action", r["action"]},
                         {"original", r["original"]},
                         {"verified", r["verified"]}});
        }
        if (a.size() == 100) break;
      }
      return {{"ok", true}, {"history", a}};
    }
    QStringList args;
    if (action == "doctor") args << action;
    else if (action == "ports" || action == "sense") {
      if (!hardware)
        return error("Hardware disabled. Start with --hardware after connecting the probe.");
      args << action;
      if (action == "sense") {
        if (target != "nor") return error("Sense requires X1 socket mode.");
        args << port;
      }
    } else {
      const auto volts = s("volts").toDouble();
      if (!((volts >= 3.15 && volts <= 3.45) || (target == "nor" && volts >= 1.70 && volts <= 1.92)))
        return error("Invalid voltage range for target.");
      if (!QRegularExpression("^[a-zA-Z0-9][a-zA-Z0-9_-]{0,63}$").match(s("directory")).hasMatch())
        return error("Choose a new simple folder name.");
      if (action == "plan")
        return {{"ok", true},
                {"settings", next},
                {"hint", tips.at(targets.indexOf(target))},
                {"hardware", hardware},
                {"writeAccess", writing}};
      if (target != "demo" && !hardware) return error("Hardware disabled.");
      if (QFileInfo::exists(root + "/" + s("directory")))
        return error("Output folder already exists. Keep the backup and use a fresh name.");
      args << target << action << port << s("directory") << "--volts" << s("volts");
      if (action != "backup") {
        auto img = s("image");
        if (!QRegularExpression("^(?:[A-Za-z0-9_-]+/)?[A-Za-z0-9_-]+[.]bin$",
                                QRegularExpression::CaseInsensitiveOption)
               .match(img)
               .hasMatch() ||
            !QFileInfo(root + "/" + img).isFile() ||
            !QFileInfo(root + "/" + img)
               .canonicalFilePath()
               .startsWith(QDir(root).canonicalPath() + "/"))
          return error("Pick a raw .bin inside this workspace.");
        args << "--image" << img;
      }
      if (action == "program") {
        if (!writing) return error("Writing disabled. Explicit --allow-write required.");
        if (s("id").isEmpty() || s("original").size() != 64 || s("sha256").size() != 64)
          return error("Review target and both hashes.");
        args << "--target-id" << s("id") << "--original-sha256" << s("original") << "--sha256"
             << s("sha256");
      }
    }
    state = next;
    Obj reply = run(args);
    if (action == "doctor" && reply["ok"].toBool() &&
        (reply["result"].toObject()["esptool"].toString() != "5.7.0" ||
         reply["result"].toObject()["pyserial"].toString() != "3.5"))
      reply = error("Expected esptool 5.7.0 and pyserial 3.5");
    reply["action"] = action;
    changed(reply);
    return reply;
  }
  void rpc(const QByteArray& line)
  {
    auto doc = QJsonDocument::fromJson(line);
    Obj in = doc.object();
    auto m = in["method"].toString();
    Obj out{{"jsonrpc", "2.0"}, {"id", in.value("id")}};
    auto bad = [&](int code, Str msg) {
      out["error"] = Obj{{"code", code}, {"message", msg}};
      send(out);
    };
    if (doc.isNull()) return bad(-32700, "Parse error");
    if (!in.contains("id") && m == "notifications/initialized") {
      ready = true;
      return;
    }
    if (!in.contains("id")) return;
    if (in["jsonrpc"] != "2.0" || m.isEmpty()) return bad(-32600, "Invalid request");
    Obj result;
    if (m == "initialize") {
      result = {{"protocolVersion", "2025-03-26"},
                {"serverInfo", Obj{{"name", "openscad-rescue"}, {"version", "1.0.0"}}},
                {"capabilities", Obj{{"tools", Obj{}}, {"logging", Obj{}}}}};
    } else if (m == "tools/list") {
      Obj props;
      for (auto k : keys) props[k] = Obj{{"type", "string"}};
      Arr tools;
      for (auto a : actions)
        tools.append(Obj{
          {"name", "rescue_" + a},
          {"description", "Rescue C " + a + " • local workspace, inspect rescue_help for constraints."},
          {"inputSchema",
           Obj{{"type", "object"}, {"properties", props}, {"additionalProperties", false}}}});
      result["tools"] = tools;
    } else if (m == "tools/call") {
      Obj p = in["params"].toObject();
      auto name = p["name"].toString();
      if (!name.startsWith("rescue_") || !actions.contains(name.mid(7)) ||
          (p.contains("arguments") && !p["arguments"].isObject()))
        return bad(-32602, "Invalid rescue tool or arguments");
      auto params = p["arguments"].toObject();
      if (name == "rescue_program")
        for (auto k : keys)
          if (!params.contains(k)) return bad(-32602, "Explicit settings required for program");
      auto value = call(name.mid(7), params);
      result = {{"isError", !value["ok"].toBool()},
                {"content", Arr{Obj{{"type", "text"}, {"text", Str::fromUtf8(json(value))}}}}};
    } else if (m != "ping" && m != "logging/setLevel") return bad(-32601, "Method not found");
    out["result"] = result;
    send(out);
  }
};
class Window : public QWidget
{
  Station& s;
  QComboBox target, port;
  QMap<Str, QLineEdit *> fields;
  QPlainTextEdit log;
  QLabel badge, hint;
  QPushButton *backup = nullptr;
  bool loading = false;
  void closeEvent(QCloseEvent *e) override
  {
    if (s.busy) e->ignore();
    else QWidget::closeEvent(e);
  }
  void publish()
  {
    if (loading || s.busy) return;
    Obj v{{"target", target.currentText()}, {"port", port.currentText()}};
    for (auto i = fields.begin(); i != fields.end(); ++i) v[i.key()] = i.value()->text();
    s.call("set", v);
  }
  void sync(Obj r)
  {
    loading = true;
    setEnabled(!s.busy);
    target.setCurrentText(s.state["target"].toString());
    port.setCurrentText(s.state["port"].toString());
    for (auto i = fields.begin(); i != fields.end(); ++i) {
      auto a = s.state[i.key()].toString();
      if (a != i.value()->text()) i.value()->setText(a);
    }
    hint.setText(tips[target.currentIndex()]);
    badge.setText(s.busy       ? "作業進行中，請保持供電"
                  : s.hardware ? "已允許硬體操作"
                               : "離線模式   /   僅開放模擬");
    if (!r.contains("settings")) log.setPlainText(QString::fromUtf8(QJsonDocument(r).toJson()));
    loading = false;
  }
  void go(Str a)
  {
    publish();
    if (s.busy) return;
    const Obj reviewed = s.state;
    if (a == "program") {
      // A modal dialog runs a nested Qt event loop, including inbound MCP requests.
      s.busy = true;
      QMessageBox prompt(QMessageBox::Warning, "確認還原", "將改寫目標，請核對裝置及雜湊。",
                         QMessageBox::Yes | QMessageBox::No, this);
      prompt.setDefaultButton(QMessageBox::No);
      prompt.setDetailedText(QString::fromUtf8(QJsonDocument(reviewed).toJson()));
      prompt.setInformativeText(reviewed["target"].toString() + " / " + reviewed["port"].toString() +
                                " / " + reviewed["image"].toString());
      const bool approved = prompt.exec() == QMessageBox::Yes;
      s.busy = false;
      if (!approved || s.state != reviewed) return;
    }
    auto r = s.call(a, reviewed);
    if (a == "ports" && r["ok"].toBool()) {
      loading = true;
      port.clear();
      for (auto d : r["result"].toArray()) port.addItem(d.toObject()["port"].toString());
      loading = false;
      publish();
    }
    log.setPlainText(QString::fromUtf8(QJsonDocument(r).toJson()));
  }

public:
  explicit Window(Station& st) : s(st)
  {
    setWindowTitle("OpenSCAD   /   Rescue C");
    resize(1020, 610);
    badge.setMinimumWidth(290);
    badge.setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 21, 24, 22);
    layout->setSpacing(14);
    auto *title = new QLabel("Rescue C    /    硬體救援控制台");
    auto font = title->font();
    font.setPointSize(17);
    font.setBold(true);
    title->setFont(font);
    auto *header = new QHBoxLayout;
    header->addWidget(title);
    header->addStretch();
    header->addWidget(&badge);
    layout->addLayout(header);
    auto *panel = new QHBoxLayout;
    panel->setSpacing(18);
    layout->addLayout(panel, 1);
    auto *box = new QGroupBox("01    目標與備份設定");
    panel->addWidget(box, 5);
    auto *form = new QFormLayout(box);
    form->setContentsMargins(16, 20, 16, 15);
    form->setVerticalSpacing(11);
    target.addItems(targets);
    port.setEditable(true);
    form->addRow("目標類型", &target);
    form->addRow("連接埠", &port);
    const QStringList labels = {"實測電壓 V", "新建資料夾",   "映像檔",
                                "目標識別碼", "原始 SHA-256", "映像 SHA-256"};
    const QStringList placeholders = {"3.30",
                                      "save-01",
                                      "save-01/original.bin",
                                      "receipt.json → target",
                                      "receipt.json → original",
                                      "完整映像檔的雜湊值"};
    for (int i = 0; i < labels.size(); ++i) {
      auto *e = new QLineEdit;
      e->setMaxLength(200);
      e->setPlaceholderText(placeholders[i]);
      fields[keys[i + 2]] = e;
      form->addRow(labels[i], e);
      connect(e, &QLineEdit::editingFinished, this, [this] { publish(); });
    }
    hint.setWordWrap(true);
    form->addRow(&hint);
    auto *group = new QGroupBox("02    操作與驗證紀錄");
    panel->addWidget(group, 6);
    auto *side = new QVBoxLayout(group);
    side->setContentsMargins(14, 20, 14, 15);
    auto *bar = new QGridLayout;
    side->addLayout(bar);
    QStringList names = {"環境診斷", "列出裝置", "量測燒錄座", "檢查設定", "備份紀錄", "操作說明"};
    QStringList ids = {"doctor", "ports", "sense", "plan", "history", "help"};
    for (int i = 0; i < 6; i++) {
      auto *p = new QPushButton(names[i]);
      bar->addWidget(p, i / 3, i % 3);
      connect(p, &QPushButton::clicked, this, [this, a = ids[i]] { go(a); });
    }
    log.setReadOnly(true);
    log.setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    log.setPlainText(
      "尚未連接裝置。\n\n01   確定目標類型及跳線位置。\n02   量測電壓並建立新的備份目錄。\n03   "
      "備份完成後核對 receipt.json。\n\nW 只控制 X1 的寫入。\nJ1、J2 只接 3.3 V。");
    side->addWidget(&log, 1);
    auto *bottom = new QHBoxLayout;
    bottom->addWidget(new QLabel("工作區   " + s.root));
    bottom->addStretch();
    for (auto a : QStringList{"backup", "verify", "program"}) {
      auto *p = new QPushButton(a == "backup" ? "雙讀備份" : a == "verify" ? "回讀驗證" : "還原映像");
      if (a == "backup") backup = p;
      if (a == "program") p->setEnabled(s.writing);
      p->setMinimumHeight(36);
      bottom->addWidget(p);
      connect(p, &QPushButton::clicked, this, [this, a] { go(a); });
    }
    layout->addLayout(bottom);
    s.update = [this](Obj r) { sync(r); };
    sync(s.view());
    connect(&target, &QComboBox::currentTextChanged, this, [this] { publish(); });
    connect(&port, &QComboBox::currentTextChanged, this, [this] { publish(); });
  }
  bool check()
  {
    if (s.hardware || s.state["target"] != "demo") return false;
    s.call("set", {{"directory", "ui-demo"}});
    if (fields["directory"]->text() != "ui-demo") return false;
    fields["directory"]->setFocus();
    fields["directory"]->setText("ui-backup");
    publish();
    backup->click();
    if (!QFileInfo::exists("ui-backup/receipt.json")) return false;
    if (!grab().save("result.png")) return false;
    bool guarded = false;
    QTimer::singleShot(0, this, [&] {
      guarded = !s.call("set", {{"port", "COM8"}})["ok"].toBool();
      if (auto dlg = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) dlg->reject();
    });
    go("program");
    if (!guarded || s.state["port"] != "COM7") return false;
    backup->click();
    return log.toPlainText().contains("already exists");
  }
};
int main(int argc, char **argv)
{
  QStringList args;
  for (int i = 1; i < argc; ++i) args << QString::fromUtf8(argv[i]);
  bool gui = args.removeAll("--gui"), mcp = args.removeAll("--mcp");
  std::unique_ptr<QCoreApplication> app;
  if (gui) app = std::make_unique<QApplication>(argc, argv);
  else app = std::make_unique<QCoreApplication>(argc, argv);
  Station s;
  s.hardware = args.removeAll("--hardware");
  s.writing = args.removeAll("--allow-write");
  if (!gui && !mcp) {
    auto action = args.value(0, "help");
    auto in = QJsonDocument::fromJson(args.value(1, "{}").toUtf8());
    auto r = in.isObject() && args.size() <= 2 ? s.call(action, in.object())
                                               : error("Expected one JSON object");
    send(r);
    return r["ok"].toBool() ? 0 : 2;
  }
  std::unique_ptr<Window> w;
  if (gui) {
#ifdef Q_OS_WIN
    QApplication::setFont(QFont("Microsoft JhengHei UI", 10));
#endif
    w = std::make_unique<Window>(s);
    w->show();
  }
  if (gui && args.contains("--test-ui") && !s.hardware && !mcp) {
    QTimer::singleShot(160, [&] {
      bool ok = w->grab().save("control.png") && w->check();
      app->exit(ok ? 0 : 1);
    });
  }
  if (mcp) {
    s.notify = true;
    if (!gui) {
      std::string raw;
      while (std::getline(std::cin, raw)) s.rpc(QByteArray::fromStdString(raw));
      return 0;
    }
    // The GUI lives for the duration of the MCP connection. Only the UI thread touches state.
    QApplication::setQuitOnLastWindowClosed(false);
    std::thread([&] {
      std::string raw;
      while (std::getline(std::cin, raw)) {
        QMetaObject::invokeMethod(
          app.get(), [&, data = QByteArray::fromStdString(raw)] { s.rpc(data); },
          Qt::BlockingQueuedConnection);
      }
      QMetaObject::invokeMethod(app.get(), &QCoreApplication::quit, Qt::QueuedConnection);
    }).detach();
  }
  return app->exec();
}
