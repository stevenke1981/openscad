#include "component_place.h"

#include <qcontainerfwd.h>
#include <qnamespace.h>

#include <QAbstractSpinBox>
#include <QChar>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIODevice>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QString>
#include <QTableWidget>
#include <QtTypes>
#include <QVBoxLayout>
#include <QWidget>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include "agent.h"
#include "electrical/library.h"
#include "live/live.h"
#include "mechanical/model.h"

namespace scadagent::qt {
namespace {

constexpr auto openPin = "(no connect)";
// Columns of the pin table.
namespace column {
constexpr int number = 0, name = 1, type = 2, net = 3, port = 4;
}  // namespace column

QString plain(const Json& value)
{
  return QString::fromStdString(value.get<std::string>());
}

// Library and part ids allow letters, digits, _ and -.
QString identifier(const QString& text)
{
  QString result;
  for (const QChar c : text.left(48))
    result += (c.unicode() < 128 && c.isLetterOrNumber()) || c == '-' ? c : QChar('_');
  return result.isEmpty() ? QString("component") : result;
}

// The arrows turn by a quarter and go round.
class Angle final : public QDoubleSpinBox
{
public:
  using QDoubleSpinBox::QDoubleSpinBox;
  void stepBy(int steps) override { setValue(std::fmod(value() + (steps % 4 + 4) * 90.0, 360.0)); }

protected:
  StepEnabled stepEnabled() const override { return StepUpEnabled | StepDownEnabled; }
};

// Sort key of a pin number: 2 before 10 and A2 before A10.
std::tuple<std::string, unsigned long long, std::string> pinOrder(const std::string& number)
{
  const auto at = std::min(number.find_first_of("0123456789"), number.size());
  return {number.substr(0, at), std::strtoull(number.c_str() + at, nullptr, 10), number};
}

// The KiCad Sim.* fields of the symbol, else the ports of the subcircuit given to the pins by number.
struct ModelDefaults {
  QString name;
  std::map<std::string, QString> pins;
  bool fromSim = false;
};
ModelDefaults modelDefaults(const Json& component, const QString& text)
{
  const auto field = [&](const char *key) {
    for (const auto& property : component.at("symbol").value("properties", Json::array()))
      if (property.at("key") == key && property.contains("value") && property.at("value").is_string())
        return plain(property.at("value"));
    return QString();
  };
  const auto subckt = firstSubckt(text);
  ModelDefaults result;
  const auto pairs = field("Sim.Pins").split(QRegularExpression("\\s+"), Qt::SkipEmptyParts);
  for (const auto& pair : pairs) {
    const auto parts = pair.split('=');
    if (parts.size() == 2 && !parts[0].isEmpty() && !parts[1].isEmpty())
      result.pins[parts[0].toStdString()] = parts[1];
  }
  if (!result.pins.empty()) {
    result.name = field("Sim.Name").isEmpty() ? subckt.name : field("Sim.Name");
    result.fromSim = true;
    return result;
  }
  result.name = subckt.name;
  auto pins = electrical::componentPins(component);
  std::ranges::sort(pins, {}, [](const auto& pin) { return pinOrder(pin.number); });
  qsizetype index = 0;
  for (const auto& pin : pins)
    if (index < subckt.ports.size()) result.pins[pin.number] = subckt.ports[index++];
  return result;
}

QDoubleSpinBox *spin(const char *name, double low, double high, double value, QWidget *parent)
{
  auto *box = new QDoubleSpinBox(parent);
  box->setObjectName(name);
  box->setRange(low, high);
  box->setDecimals(3);
  box->setSuffix(" mm");
  box->setValue(value);
  return box;
}

// The first findings in one line each.
QString findings(const Json& report)
{
  QStringList lines;
  const auto add = [&](const Json& list) {
    for (const auto& item : list) {
      QStringList words{plain(item.at("type")).replace('_', ' ')};
      for (const auto *key : {"pin", "net", "ref", "a", "b", "item"})
        if (item.contains(key) && item.at(key).is_string()) words << plain(item.at(key));
      lines << words.join(" ");
    }
  };
  add(report.at("violations"));
  for (const auto *check : {"erc", "drc"})
    if (report.contains(check) && report.at(check).contains("violations"))
      add(report.at(check).at("violations"));
  lines.removeDuplicates();
  const auto more = lines.size() > 4 ? QString("\nand %1 more").arg(lines.size() - 4) : QString();
  return lines.mid(0, 4).join("\n") + more;
}
}  // namespace

Subckt firstSubckt(const QString& text)
{
  QStringList lines;
  for (const auto& raw : text.split('\n')) {
    if (raw.startsWith('+') && !lines.isEmpty()) lines.last() += ' ' + raw.mid(1);
    else lines << raw;
  }
  static const QRegularExpression space("\\s+"),
    stop("[=;$]|^params:?$", QRegularExpression::CaseInsensitiveOption);
  for (const auto& line : lines) {
    const auto words = line.split(space, Qt::SkipEmptyParts);
    if (words.size() < 2 || words[0].compare(".subckt", Qt::CaseInsensitive) != 0) continue;
    Subckt result{.name = words[1], .ports = {}};
    for (qsizetype i = 2; i < words.size(); ++i) {
      if (words[i].contains(stop) || (i + 1 < words.size() && words[i + 1].startsWith('='))) break;
      result.ports << words[i];
    }
    return result;
  }
  return {};
}

Json importBody(const std::filesystem::path& file, const Json& component)
{
  // Read here and not through a session, whose file names are flat ASCII names of its own folder.
  // Official KiCad STEP models of connectors are larger than a document.
  constexpr qint64 limit = qint64{8} * 1024 * 1024;
  QFile source(QString::fromStdU16String(file.u16string()));
  if (!source.open(QIODevice::ReadOnly))
    throw std::invalid_argument("Cannot read the model file: " + source.errorString().toStdString());
  const auto content = source.read(limit + 1);
  if (content.size() > limit) throw std::invalid_argument("The model file exceeds 8 MiB");
  const auto name = file.filename().u8string();
  return eda::modelMesh(
    {{"action", "body"}, {"modelPath", std::string(name.begin(), name.end())}, {"component", component}},
    std::string_view(content.constData(), static_cast<std::size_t>(content.size())));
}

PlaceDialog::PlaceDialog(std::filesystem::path root, Json component, QWidget *parent)
  : QDialog(parent), root_(std::move(root)), component_(std::move(component))
{
  setObjectName("placeDialog");
  setWindowTitle("Place in project");
  resize(600, 660);
  const auto state = live::execute(root_, {{"action", "read"}});
  revision_ = state.at("revision").get<std::size_t>();
  const auto& design = state.at("design");
  auto *layout = new QVBoxLayout(this);
  // Everything above the message scrolls, so the buttons stay in reach on small screens.
  auto *scroll = new QScrollArea(this);
  scroll->setObjectName("placeScroll");
  scroll->setWidgetResizable(true);
  scroll->setFrameShape(QFrame::NoFrame);
  content_ = new QWidget(scroll);
  new QVBoxLayout(content_);
  scroll->setWidget(content_);
  layout->addWidget(scroll, 1);
  buildPart(design);
  buildPins(state);
  buildModel();
  buildBoard(design);
  message_ = new QLabel(this);
  message_->setObjectName("placeMessage");
  // Messages quote names out of files. They are text, never markup.
  message_->setTextFormat(Qt::PlainText);
  message_->setWordWrap(true);
  message_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  layout->addWidget(message_);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
  auto *check = buttons->addButton("Preview", QDialogButtonBox::ActionRole);
  check->setObjectName("placePreview");
  place_ = buttons->addButton("Place", QDialogButtonBox::AcceptRole);
  place_->setObjectName("placeApply");
  place_->setDefault(true);
  layout->addWidget(buttons);
  connect(check, &QPushButton::clicked, this, [this] { preview(); });
  connect(buttons, &QDialogButtonBox::accepted, this, [this] {
    if (place()) accept();
  });
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  say("Every pin needs a net or no connect. Existing nets are reused.", false);
}

void PlaceDialog::buildPart(const Json& design)
{
  auto *form = new QFormLayout;
  static_cast<QVBoxLayout *>(content_->layout())->addLayout(form);
  const auto line = [&](const char *name, const QString& label, const QString& text) {
    auto *edit = new QLineEdit(text, this);
    edit->setObjectName(name);
    form->addRow(label, edit);
    connect(edit, &QLineEdit::textEdited, this, [this] { outdated(); });
    return edit;
  };
  std::set<std::string> names;
  for (const auto& part : design.at("parts")) names.insert(part.at("name").get<std::string>());
  auto prefix = component_.at("reference").get<std::string>();
  if (prefix.empty()) prefix = "U";
  int number = 1;
  while (names.contains(prefix + std::to_string(number))) ++number;
  name_ = line("placeName", "Reference", QString::fromStdString(prefix + std::to_string(number)));
  value_ = line("placeValue", "Value", plain(component_.at("value")));
  library_ = line("placeLibrary", "Library ID", identifier(plain(component_.at("name"))));
  library_->setToolTip("Name of the component inside the project. Use a new ID after changes");
  sheet_ = new QComboBox(this);
  sheet_->setObjectName("placeSheet");
  for (const auto& sheet : design.at("sheets")) sheet_->addItem(plain(sheet.at("id")));
  form->addRow("Sheet", sheet_);
  height_ = spin("placeHeight", 0, 1000, 0, this);
  height_->setSpecialValueText("unknown");
  height_->setToolTip("Mounted height above the board, for the 3D preview and the case check");
  form->addRow("Height", height_);
  auto *row = new QHBoxLayout;
  body_ = new QLineEdit(this);
  body_->setObjectName("placeBody");
  body_->setReadOnly(true);
  row->addWidget(body_, 1);
  auto *choose = new QPushButton("Choose…", this), *clear = new QPushButton("Clear", this);
  choose->setObjectName("placeBodyChoose");
  clear->setObjectName("placeBodyClear");
  for (auto *button : {choose, clear}) {
    button->setAutoDefault(false);
    row->addWidget(button);
  }
  body_->setPlaceholderText("none");
  form->addRow("3D body", row);
  bodyWarnings_ = new QLabel(this);
  bodyWarnings_->setObjectName("placeBodyWarnings");
  bodyWarnings_->setTextFormat(Qt::PlainText);
  bodyWarnings_->setWordWrap(true);
  bodyWarnings_->setTextInteractionFlags(Qt::TextSelectableByMouse);
  bodyWarnings_->hide();
  form->addRow(QString(), bodyWarnings_);
  connect(choose, &QPushButton::clicked, this, [this] {
    const auto file = QFileDialog::getOpenFileName(this, "3D body of the part");
    if (!file.isEmpty()) setBody(std::filesystem::path(file.toStdU16String()));
  });
  connect(clear, &QPushButton::clicked, this, [this] {
    mesh_ = Json();
    body_->clear();
    bodyWarnings_->clear();
    bodyWarnings_->hide();
    outdated();
  });
  exclude_ = new QCheckBox("Leave out of the simulation", this);
  exclude_->setObjectName("placeExclude");
  exclude_->setToolTip("The component has no electrical model. Without this, analysis stops");
  exclude_->setChecked(true);
  form->addRow(exclude_);
  connect(sheet_, &QComboBox::currentIndexChanged, this, [this] { outdated(); });
  connect(height_, &QDoubleSpinBox::valueChanged, this, [this] { outdated(); });
  connect(exclude_, &QCheckBox::toggled, this, [this] { outdated(); });
}

void PlaceDialog::buildPins(const Json& state)
{
  const auto pins = electrical::componentPins(component_);
  QStringList nets{openPin};
  for (const auto& net : state.at("report").at("nets")) {
    // Unnamed nets get a name from their first endpoint. That name is not stable.
    if (!plain(net.at("id")).startsWith("auto:")) nets << plain(net.at("name"));
  }
  pins_ = new QTableWidget(static_cast<int>(pins.size()), 5, this);
  pins_->setObjectName("placePins");
  pins_->setHorizontalHeaderLabels({"Pin", "Name", "Type", "Net", "Model port"});
  pins_->verticalHeader()->hide();
  for (const int narrow : {column::number, column::name, column::type})
    pins_->horizontalHeader()->setSectionResizeMode(narrow, QHeaderView::ResizeToContents);
  pins_->horizontalHeader()->setSectionResizeMode(column::net, QHeaderView::Stretch);
  pins_->setColumnHidden(column::port, true);
  for (int row = 0; row < pins_->rowCount(); ++row) {
    const auto& pin = pins.at(static_cast<std::size_t>(row));
    int at = column::number;
    for (const auto& text : {pin.number, pin.name, pin.type}) {
      auto *cell = new QTableWidgetItem(QString::fromStdString(text));
      cell->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      pins_->setItem(row, at++, cell);
    }
    auto *net = new QComboBox(pins_);
    net->setObjectName("placeNet" + QString::number(row));
    net->setAccessibleName("Net of pin " + QString::fromStdString(pin.number));
    net->setEditable(true);
    net->addItems(nets);
    net->setCurrentText(pin.type == "no_connect" ? QString(openPin) : QString());
    pins_->setCellWidget(row, column::net, net);
    connect(net, &QComboBox::currentTextChanged, this, [this] { outdated(); });
    auto *port = new QComboBox(pins_);
    port->setObjectName("placePort" + QString::number(row));
    port->setAccessibleName("Model port of pin " + QString::fromStdString(pin.number));
    port->setEditable(true);
    pins_->setCellWidget(row, column::port, port);
    connect(port, &QComboBox::currentTextChanged, this, [this] { outdated(); });
  }
  filledPorts_.resize(pins.size());
  // A few rows are always in sight. Long lists scroll inside the table.
  pins_->setMinimumHeight(34 + 30 * std::min<int>(pins_->rowCount(), 5));
  content_->layout()->addWidget(pins_);
}

void PlaceDialog::buildModel()
{
  model_ = new QGroupBox("Simulate with a SPICE model", content_);
  model_->setObjectName("placeModel");
  model_->setCheckable(true);
  model_->setChecked(false);
  auto *form = new QFormLayout(model_);
  spice_ = new QPlainTextEdit(model_);
  spice_->setObjectName("placeSpice");
  spice_->setPlaceholderText(".SUBCKT NAME port1 port2\n…\n.ENDS");
  spice_->setAccessibleName("SPICE model text");
  spice_->setFixedHeight(90);
  spice_->setTabChangesFocus(true);
  form->addRow(spice_);
  auto *load = new QPushButton("Load file…", model_);
  load->setObjectName("placeSpiceLoad");
  load->setAutoDefault(false);
  form->addRow(load);
  spiceName_ = new QLineEdit(model_);
  spiceName_->setObjectName("placeSpiceName");
  form->addRow("Subcircuit", spiceName_);
  content_->layout()->addWidget(model_);
  connect(load, &QPushButton::clicked, this, [this] {
    const auto name = QFileDialog::getOpenFileName(this, "SPICE model", {},
                                                   "SPICE (*.lib *.sub *.cir *.mod *.sp *.spice);;*");
    if (name.isEmpty()) return;
    QFile file(name);
    if (!file.open(QIODevice::ReadOnly) || file.size() > qint64{1024} * 1024)
      say("Cannot read " + name + ". A model file has at most 1 MiB", true);
    else spice_->setPlainText(QString::fromUtf8(file.readAll()));
  });
  connect(spice_, &QPlainTextEdit::textChanged, this, [this] {
    fillModel();
    outdated();
  });
  connect(spiceName_, &QLineEdit::textChanged, this, [this] { outdated(); });
  connect(model_, &QGroupBox::toggled, this, [this](bool on) {
    // A part with a model is simulated.
    exclude_->setEnabled(!on);
    exclude_->setChecked(!on);
    pins_->setColumnHidden(column::port, !on);
    outdated();
  });
}

void PlaceDialog::fillModel()
{
  const auto text = spice_->toPlainText();
  const auto defaults = modelDefaults(component_, text);
  const auto ports = firstSubckt(text).ports;
  if (spiceName_->text() == filledName_) {
    filledName_ = defaults.name;
    spiceName_->setText(filledName_);
  }
  for (int row = 0; row < pins_->rowCount(); ++row) {
    auto *box = static_cast<QComboBox *>(pins_->cellWidget(row, column::port));
    auto& filled = filledPorts_.at(static_cast<std::size_t>(row));
    const auto typed = box->currentText();
    const bool follows = typed == filled;
    box->clear();
    box->addItems(ports);
    const auto found = defaults.pins.find(pins_->item(row, column::number)->text().toStdString());
    if (follows) filled = found == defaults.pins.end() ? QString() : found->second;
    box->setCurrentText(follows ? filled : typed);
  }
}

void PlaceDialog::buildBoard(const Json& design)
{
  const bool available = design.contains("board");
  const double width = available ? design.at("board").at("width").get<double>() : 1,
               height = available ? design.at("board").at("height").get<double>() : 1;
  board_ = new QGroupBox("Place on the board", this);
  board_->setObjectName("placeBoard");
  board_->setCheckable(true);
  board_->setChecked(available && !component_.at("land").at("pads").empty());
  board_->setEnabled(available);
  auto *form = new QFormLayout(board_);
  // The origin of an edge connector may lie beside the board. The check has the last word.
  x_ = spin("placeX", -100, width + 100, width / 2, board_);
  y_ = spin("placeY", -100, height + 100, height / 2, board_);
  form->addRow("X", x_);
  form->addRow("Y", y_);
  rotation_ = new Angle(board_);
  rotation_->setObjectName("placeRotation");
  rotation_->setRange(0, 359.999);
  rotation_->setDecimals(3);
  rotation_->setSuffix("°");
  rotation_->setToolTip("Counterclockwise as seen from the top");
  form->addRow("Rotation", rotation_);
  side_ = new QComboBox(board_);
  side_->setObjectName("placeSide");
  side_->addItem("Top", "top");
  side_->addItem("Bottom", "bottom");
  form->addRow("Side", side_);
  overhang_ = new QCheckBox("Body may reach past the board edge", board_);
  overhang_->setObjectName("placeOverhang");
  overhang_->setToolTip("For edge connectors. Copper and holes still stay inside");
  form->addRow(overhang_);
  route_ = new QCheckBox("Route the connected pads", board_);
  route_->setObjectName("placeRoute");
  route_->setChecked(true);
  form->addRow(route_);
  width_ = spin("placeWidth", 0.05, 20, 0.4, board_);
  form->addRow("Trace width", width_);
  content_->layout()->addWidget(board_);
  for (const auto *box : {x_, y_, rotation_, width_})
    connect(box, &QDoubleSpinBox::valueChanged, this, [this] { outdated(); });
  connect(side_, &QComboBox::currentIndexChanged, this, [this] { outdated(); });
  connect(overhang_, &QCheckBox::toggled, this, [this] { outdated(); });
  connect(route_, &QCheckBox::toggled, this, [this] { outdated(); });
  connect(board_, &QGroupBox::toggled, this, [this] { outdated(); });
}

void PlaceDialog::outdated()
{
  changes_ = Json();
}

void PlaceDialog::say(const QString& text, bool problem)
{
  message_->setText((problem ? "Not placed: " : "") + text);
}

Json PlaceDialog::request() const
{
  const auto name = name_->text().trimmed();
  const bool modelled = model_->isChecked();
  Json part{{"id", identifier(name).toStdString()},
            {"sheet", sheet_->currentText().toStdString()},
            {"name", name.toStdString()},
            {"value", value_->text().toStdString()},
            {"excludeFromSim", !modelled && exclude_->isChecked()}};
  Json connect = Json::object(), open = Json::array();
  for (int row = 0; row < pins_->rowCount(); ++row) {
    const auto number = pins_->item(row, column::number)->text().toStdString();
    const auto net =
      static_cast<QComboBox *>(pins_->cellWidget(row, column::net))->currentText().trimmed();
    if (net == openPin) open.push_back(number);
    else if (!net.isEmpty()) connect[number] = net.toStdString();
  }
  if (!open.empty()) part["noConnect"] = open;
  Json result{{"action", "place"},
              {"expectedRevision", revision_},
              {"component", component_},
              {"id", library_->text().trimmed().toStdString()},
              {"part", part},
              {"connect", connect}};
  if (height_->value() > 0) result["height"] = height_->value();
  if (!mesh_.is_null()) result["mesh"] = mesh_;
  if (modelled) {
    const auto text = spice_->toPlainText();
    if (text.trimmed().isEmpty())
      throw std::invalid_argument("Paste or load a SPICE model, or turn the SPICE model off");
    Json model{{"spice", text.toStdString()}};
    Json ports = Json::object();
    std::map<std::string, QString> chosen;
    for (int row = 0; row < pins_->rowCount(); ++row) {
      const auto box = static_cast<const QComboBox *>(pins_->cellWidget(row, column::port));
      const auto value = box->currentText().trimmed();
      if (value.isEmpty()) continue;
      const auto number = pins_->item(row, column::number)->text().toStdString();
      chosen[number] = value;
      ports[number] = value.toStdString();
    }
    const auto defaults = modelDefaults(component_, text);
    const auto subcircuit = spiceName_->text().trimmed();
    // The core reads the Sim.* fields itself. Name and pins are sent when they say something else.
    if (!defaults.fromSim || subcircuit != defaults.name || chosen != defaults.pins) {
      if (!subcircuit.isEmpty()) model["name"] = subcircuit.toStdString();
      if (!ports.empty()) model["pins"] = std::move(ports);
    }
    result["model"] = std::move(model);
  }
  if (board_->isEnabled() && board_->isChecked()) {
    const double turn = rotation_->value();
    // Whole angles stay integers, as the project stored them before.
    result["placement"] = {
      {"x", x_->value()},
      {"y", y_->value()},
      {"rotation", turn == std::floor(turn) ? Json(static_cast<int>(turn)) : Json(turn)}};
    if (side_->currentData() == "bottom") result["placement"]["side"] = "bottom";
    if (overhang_->isChecked()) result["placement"]["overhang"] = true;
    if (route_->isChecked()) result["route"] = {{"width", width_->value()}, {"grid", 0.5}};
  }
  return result;
}

bool PlaceDialog::setBody(const std::filesystem::path& file)
{
  outdated();
  try {
    const auto result = importBody(file, component_);
    mesh_ = result.at("mesh");
    body_->setText(QString::fromStdU16String(file.filename().u16string()));
    QStringList warnings;
    for (const auto& warning : result.at("warnings")) warnings << plain(warning);
    bodyWarnings_->setText(warnings.join("\n"));
    bodyWarnings_->setVisible(!warnings.isEmpty());
    say(warnings.isEmpty() ? "3D body read" : "3D body read with warnings, see below its name", false);
    return true;
  } catch (const std::exception& error) {
    say(QString::fromUtf8(error.what()), true);
    return false;
  }
}

bool PlaceDialog::preview()
{
  outdated();
  try {
    // The project may have changed since the dialog opened.
    revision_ = live::execute(root_, {{"action", "read"}}).at("revision").get<std::size_t>();
    auto result = live::execute(root_, request());
    if (result.at("valid") != true) {
      say(findings(result.at("report")), true);
      return false;
    }
    changes_ = std::move(result.at("changes"));
    say(QString("Checks passed. %1 changes ready").arg(changes_.size()), false);
    return true;
  } catch (const std::exception& error) {
    auto message = QString::fromUtf8(error.what());
    // The core names only the field. Say what a name may hold.
    if (message.contains("invalid token in field"))
      message += ". Reference and net names may use only letters, digits, _ and -";
    say(message, true);
    return false;
  }
}

bool PlaceDialog::place()
{
  if (changes_.is_null() && !preview()) return false;
  try {
    live::execute(root_, {{"action", "apply"}, {"expectedRevision", revision_}, {"changes", changes_}});
    return true;
  } catch (const std::exception& error) {
    outdated();
    say(QString::fromUtf8(error.what()), true);
    return false;
  }
}

}  // namespace scadagent::qt
