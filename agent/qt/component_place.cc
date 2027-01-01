#include "component_place.h"

#include <qcontainerfwd.h>
#include <qnamespace.h>

#include <QChar>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QString>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QWidget>

#include <cstddef>
#include <exception>
#include <filesystem>
#include <set>
#include <string>
#include <utility>
#include "agent.h"
#include "electrical/library.h"
#include "live/live.h"

namespace scadagent::qt {
namespace {

constexpr auto openPin = "(no connect)";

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

PlaceDialog::PlaceDialog(std::filesystem::path root, Json component, QWidget *parent)
  : QDialog(parent), root_(std::move(root)), component_(std::move(component))
{
  setObjectName("placeDialog");
  setWindowTitle("Place in project");
  resize(520, 640);
  const auto state = live::execute(root_, {{"action", "read"}});
  revision_ = state.at("revision").get<std::size_t>();
  const auto& design = state.at("design");
  auto *layout = new QVBoxLayout(this);
  buildPart(design);
  buildPins(state);
  buildBoard(design);
  message_ = new QLabel(this);
  message_->setObjectName("placeMessage");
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
  static_cast<QVBoxLayout *>(layout())->addLayout(form);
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
  pins_ = new QTableWidget(static_cast<int>(pins.size()), 4, this);
  pins_->setObjectName("placePins");
  pins_->setHorizontalHeaderLabels({"Pin", "Name", "Type", "Net"});
  pins_->verticalHeader()->hide();
  pins_->horizontalHeader()->setSectionResizeMode(3, QHeaderView::Stretch);
  for (int row = 0; row < pins_->rowCount(); ++row) {
    const auto& pin = pins.at(static_cast<std::size_t>(row));
    int column = 0;
    for (const auto& text : {pin.number, pin.name, pin.type}) {
      auto *cell = new QTableWidgetItem(QString::fromStdString(text));
      cell->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
      pins_->setItem(row, column++, cell);
    }
    auto *net = new QComboBox(pins_);
    net->setObjectName("placeNet" + QString::number(row));
    net->setAccessibleName("Net of pin " + QString::fromStdString(pin.number));
    net->setEditable(true);
    net->addItems(nets);
    net->setCurrentText(pin.type == "no_connect" ? QString(openPin) : QString());
    pins_->setCellWidget(row, 3, net);
    connect(net, &QComboBox::currentTextChanged, this, [this] { outdated(); });
  }
  layout()->addWidget(pins_);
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
  x_ = spin("placeX", 0, width, width / 2, board_);
  y_ = spin("placeY", 0, height, height / 2, board_);
  form->addRow("X", x_);
  form->addRow("Y", y_);
  rotation_ = new QComboBox(board_);
  rotation_->setObjectName("placeRotation");
  for (const int angle : {0, 90, 180, 270}) rotation_->addItem(QString("%1°").arg(angle), angle);
  form->addRow("Rotation", rotation_);
  route_ = new QCheckBox("Route the connected pads", board_);
  route_->setObjectName("placeRoute");
  route_->setChecked(true);
  form->addRow(route_);
  width_ = spin("placeWidth", 0.05, 20, 0.4, board_);
  form->addRow("Trace width", width_);
  layout()->addWidget(board_);
  for (const auto *box : {x_, y_, width_})
    connect(box, &QDoubleSpinBox::valueChanged, this, [this] { outdated(); });
  connect(rotation_, &QComboBox::currentIndexChanged, this, [this] { outdated(); });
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
  Json part{{"id", identifier(name).toStdString()},
            {"sheet", sheet_->currentText().toStdString()},
            {"name", name.toStdString()},
            {"value", value_->text().toStdString()},
            {"excludeFromSim", exclude_->isChecked()}};
  Json connect = Json::object(), open = Json::array();
  for (int row = 0; row < pins_->rowCount(); ++row) {
    const auto number = pins_->item(row, 0)->text().toStdString();
    const auto net = static_cast<QComboBox *>(pins_->cellWidget(row, 3))->currentText().trimmed();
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
  if (board_->isEnabled() && board_->isChecked()) {
    result["placement"] = {
      {"x", x_->value()}, {"y", y_->value()}, {"rotation", rotation_->currentData().toInt()}};
    if (route_->isChecked()) result["route"] = {{"width", width_->value()}, {"grid", 0.5}};
  }
  return result;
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
    say(QString::fromUtf8(error.what()), true);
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
