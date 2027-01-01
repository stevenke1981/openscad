#include <qtypes.h>
#include <qhashfunctions.h>
#include <qfiledevice.h>
#include "agent.h"
#include <qcontainerfwd.h>
#include <qwidget.h>
#include <qobject.h>
#include <qnamespace.h>
#include "component_editor.h"

#include "component/component.h"
#include "component_canvas.h"
#include "component_place.h"
#include "qt/component_model.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QSaveFile>
#include <QVBoxLayout>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <functional>
#include <stdexcept>
#include <string>
#include <utility>

// Opening, saving and the questions around them.
namespace scadagent::qt {
namespace {

constexpr qint64 largestFile = 16LL * 1024 * 1024;
constexpr auto symbolFilter = "KiCad symbol library (*.kicad_sym)";
constexpr auto footprintFilter = "KiCad footprint (*.kicad_mod)";

std::string readFile(const QString& path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly))
    throw std::runtime_error(QString("Cannot read %1: %2").arg(path, file.errorString()).toStdString());
  if (file.size() > largestFile)
    throw std::runtime_error("File is larger than 16 MiB: " + path.toStdString());
  const QByteArray bytes = file.readAll();
  if (file.error() != QFileDevice::NoError)
    throw std::runtime_error(QString("Cannot read %1: %2").arg(path, file.errorString()).toStdString());
  return bytes.toStdString();
}

void writeFile(const QString& path, const std::string& text)
{
  QSaveFile file(path);
  const auto size = static_cast<qint64>(text.size());
  if (!file.open(QIODevice::WriteOnly) || file.write(text.data(), size) != size || !file.commit())
    throw std::runtime_error(QString("Cannot write %1: %2").arg(path, file.errorString()).toStdString());
}

// A missing file is empty, an unreadable one is an error.
std::string readExisting(const QString& path)
{
  return QFileInfo::exists(path) ? readFile(path) : std::string();
}

bool samePath(const QString& a, const QString& b)
{
  return !a.isEmpty() && QFileInfo(a) == QFileInfo(b);
}

// The rule shown to the user as `keepRule`.
bool belongTogether(const Json& component)
{
  const auto assigned = textAt(component, "footprint");
  const auto wanted = assigned.isEmpty() ? textAt(component, "name") : assigned.section(':', -1);
  return wanted == textAt(component.at("land"), "name");
}

// Lists what blocks a save.
void requireValid(const Json& violations)
{
  if (violations.empty()) return;
  QStringList lines;
  for (const auto& violation : violations)
    lines << textAt(violation, "item") + ": " + textAt(violation, "message");
  const auto more = lines.size() > 3 ? QString(" and %1 more").arg(lines.size() - 3) : QString();
  throw std::runtime_error((lines.mid(0, 3).join("; ") + more).toStdString());
}

QString pickSymbolName(const QStringList& names, QWidget *parent)
{
  QDialog dialog(parent);
  dialog.setObjectName("symbolChooser");
  dialog.setWindowTitle("Choose a symbol");
  dialog.resize(360, 420);
  auto *layout = new QVBoxLayout(&dialog);
  auto *filter = new QLineEdit(&dialog);
  filter->setPlaceholderText(QString("Filter %1 symbols").arg(names.size()));
  filter->setClearButtonEnabled(true);
  auto *list = new QListWidget(&dialog);
  list->addItems(names);
  list->setCurrentRow(0);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Open | QDialogButtonBox::Cancel, &dialog);
  layout->addWidget(filter);
  layout->addWidget(list, 1);
  layout->addWidget(buttons);
  QObject::connect(filter, &QLineEdit::textChanged, list, [list, buttons](const QString& text) {
    int first = -1;
    for (int row = 0; row < list->count(); ++row) {
      const bool match = list->item(row)->text().contains(text, Qt::CaseInsensitive);
      list->setRowHidden(row, !match);
      if (match && first < 0) first = row;
    }
    list->setCurrentRow(first);
    buttons->button(QDialogButtonBox::Open)->setEnabled(first >= 0);
  });
  QObject::connect(list, &QListWidget::itemActivated, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
  QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
  return dialog.exec() == QDialog::Accepted && list->currentItem() ? list->currentItem()->text()
                                                                   : QString();
}

}  // namespace

void ComponentEditor::setQuestions()
{
  confirm = [this](const QString& question, const QString& action) {
    QMessageBox box(QMessageBox::Warning, "Component editor", question, QMessageBox::Cancel,
                    isVisible() ? this : watched_.data());
    const auto *accept = box.addButton(action, QMessageBox::DestructiveRole);
    box.setDefaultButton(QMessageBox::Cancel);
    box.exec();
    return box.clickedButton() == accept;
  };
  chooseSymbol = [this](const QStringList& names) { return pickSymbolName(names, this); };
}

std::string ComponentEditor::symbolText(const std::string& existing)
{
  // The footprint is saved on its own, so an unfinished one must not stop the symbol.
  Json component = model_.doc();
  Json const blank = {{"action", "template"}, {"kind", "blank"}, {"name", component.at("name")}};
  component["land"] = component::execute(blank).at("component").at("land");
  Json request = {{"action", "export"}, {"component", component}};
  if (!existing.empty()) request["symbolLibrary"] = existing;
  const auto result = component::execute(request);
  requireValid(result.at("violations"));
  return result.at("symbolLibrary").get<std::string>();
}

std::string ComponentEditor::footprintText()
{
  Json component = model_.doc();
  component["name"] = component.at("land").at("name");  // the footprint may have a name of its own
  auto violations = component::check(component).at("violations");
  for (std::size_t i = violations.size(); i-- > 0;)
    if (!textAt(violations[i], "item").startsWith("land")) violations.erase(i);
  requireValid(violations);
  return component::writeFootprint(model_.doc());
}

bool ComponentEditor::mayDiscard(bool symbol, bool footprint)
{
  flush();
  symbol = symbol && model_.dirty(Side::Symbol);
  footprint = footprint && model_.dirty(Side::Footprint);
  if (!symbol && !footprint) return true;
  const QString what = symbol && footprint ? "symbol and footprint" : symbol ? "symbol" : "footprint";
  return confirm(QString("The %1 of %2 has unsaved changes.").arg(what, textAt(model_.doc(), "name")),
                 "Discard changes");
}

bool ComponentEditor::attempt(const QString& what, const std::function<bool()>& work)
{
  try {
    if (!work()) return false;
  } catch (const std::exception& error) {
    addError(what + ": " + QString::fromUtf8(error.what()));
    return false;
  }
  errors_.clear();
  refreshIssues();
  return true;
}

void ComponentEditor::askPlace()
{
  attempt("Place failed", [&] {
    const auto component = model_.doc();
    requireValid(component::check(component).at("violations"));
    PlaceDialog dialog(root_, component, this);
    if (dialog.exec() != QDialog::Accepted) return false;
    say("Placed in the project. Undo is in the project panel.");
    return true;
  });
}

bool ComponentEditor::newComponent(const std::string& kind)
{
  return attempt("New component failed", [&] {
    auto doc = component::execute({{"action", "template"}, {"kind", kind}}).at("component");
    if (!mayDiscard(true, true)) return false;
    sources_ = {};
    model_.load(std::move(doc), true, true);
    for (auto const& page : pages_) page.canvas->zoomToFit();
    say(QString("New component from the %1 template").arg(QString::fromStdString(kind)));
    return true;
  });
}

bool ComponentEditor::openSymbol(const QString& path, QString name)
{
  return attempt("Symbol not opened", [&] {
    flush();
    const auto text = readFile(path);
    QStringList names;
    for (const auto& each : component::symbolNames(text))
      names << QString::fromStdString(each.get<std::string>());
    if (names.isEmpty()) throw std::runtime_error("The library has no symbols");
    if (name.isEmpty()) name = names.size() == 1 ? names.front() : chooseSymbol(names);
    if (name.isEmpty()) return false;
    auto doc =
      component::execute({{"action", "import"}, {"symbolLibrary", text}, {"symbol", name.toStdString()}})
        .at("component");
    Json joined = doc;
    joined["land"] = model_.doc().at("land");
    const bool keep = belongTogether(joined);
    if (!mayDiscard(true, !keep)) return false;
    sources_[0] = {
      .path = path, .name = name, .content = component::parseSymbol(text, name.toStdString())};
    if (!keep) sources_[1] = {};
    model_.load(keep ? std::move(joined) : std::move(doc), true, !keep);
    showSide(Side::Symbol);
    for (auto const& page : pages_) page.canvas->zoomToFit();
    say(keep ? QString("Opened %1. Kept the footprint because it belongs to this symbol.").arg(name)
             : QString("Opened %1. The footprint side starts blank.").arg(name));
    return true;
  });
}

bool ComponentEditor::openFootprint(const QString& path)
{
  return attempt("Footprint not opened", [&] {
    flush();
    const auto text = readFile(path);
    auto doc = component::execute({{"action", "import"}, {"footprint", text}}).at("component");
    Json joined = model_.doc();
    joined["land"] = doc.at("land");
    const bool keep = belongTogether(joined);
    if (!mayDiscard(!keep, true)) return false;
    if (!keep) sources_[0] = {};
    sources_[1] = {.path = path, .name = textAt(doc.at("land"), "name"), .content = text};
    model_.load(keep ? std::move(joined) : std::move(doc), !keep, true);
    showSide(Side::Footprint);
    for (auto const& page : pages_) page.canvas->zoomToFit();
    say(keep ? QString("Opened %1. Kept the symbol because it belongs to this footprint.")
                 .arg(sources_[1].name)
             : QString("Opened %1. The symbol side starts blank.").arg(sources_[1].name));
    return true;
  });
}

bool ComponentEditor::saveSymbol(const QString& path)
{
  flush();
  return attempt("Symbol not saved", [&] {
    const auto name = textAt(model_.doc(), "name");
    auto& source = sources_[0];
    std::string existing = readExisting(path), text;
    for (;;) {
      text = symbolText(existing);
      Json present;
      if (!existing.empty()) {
        const auto names = component::symbolNames(existing);
        if (std::ranges::find(names, Json(name.toStdString())) != names.end()) {
          try {
            present = component::parseSymbol(existing, name.toStdString());
          } catch (const std::exception&) {
            present = false;  // there, but of a form this editor does not read
          }
        }
      }
      const bool known = samePath(source.path, path) && source.name == name && source.content == present;
      if (!present.is_null() && !known) {
        const auto question = samePath(source.path, path) && source.name == name
                                ? QString("Another program changed %1 in %2 since it was opened.")
                                : QString("The library %2 already has a symbol %1.");
        if (!confirm(question.arg(name, QFileInfo(path).fileName()), "Replace it")) return false;
      }
      // The question may have been open for a while, so look again right before writing.
      auto latest = readExisting(path);
      if (latest == existing) break;
      existing = std::move(latest);
    }
    writeFile(path, text);
    const QString old = samePath(source.path, path) && source.name != name ? source.name : QString();
    source = {.path = path, .name = name, .content = component::parseSymbol(text, name.toStdString())};
    model_.markSaved(Side::Symbol);
    say(QString("Saved symbol %1 to %2").arg(name, QFileInfo(path).fileName()) +
        (old.isEmpty() ? QString() : QString(". The library still has %1 too.").arg(old)));
    return true;
  });
}

bool ComponentEditor::saveFootprint(const QString& path)
{
  flush();
  return attempt("Footprint not saved", [&] {
    const auto text = footprintText();
    auto& source = sources_[1];
    for (auto existing = readExisting(path);;) {
      const bool known = samePath(source.path, path) && source.content == existing;
      if (!existing.empty() && !known) {
        const auto question = samePath(source.path, path)
                                ? QString("Another program changed %1 since it was opened.")
                                : QString("The file %1 already exists.");
        if (!confirm(question.arg(QFileInfo(path).fileName()), "Replace it")) return false;
      }
      auto latest = readExisting(path);
      if (latest == existing) break;
      existing = std::move(latest);
    }
    writeFile(path, text);
    const auto name = textAt(model_.doc().at("land"), "name");
    source = {.path = path, .name = name, .content = text};
    model_.markSaved(Side::Footprint);
    say(QString("Saved footprint %1 to %2").arg(name, QFileInfo(path).fileName()) +
        (QFileInfo(path).completeBaseName() == name
           ? QString()
           : QString(". KiCad will list it under the file name.")));
    return true;
  });
}

void ComponentEditor::askOpenSymbol()
{
  const auto path = QFileDialog::getOpenFileName(this, "Open symbol library", folder_, symbolFilter);
  if (path.isEmpty()) return;
  folder_ = QFileInfo(path).path();
  openSymbol(path);
}

void ComponentEditor::askOpenFootprint()
{
  const auto path = QFileDialog::getOpenFileName(this, "Open footprint", folder_, footprintFilter);
  if (path.isEmpty()) return;
  folder_ = QFileInfo(path).path();
  openFootprint(path);
}

void ComponentEditor::askSave(Side side, bool choosePath)
{
  const bool symbol = side == Side::Symbol;
  QString path = sources_[symbol ? 0 : 1].path;
  if (choosePath || path.isEmpty()) {
    const auto name = textAt(symbol ? model_.doc() : model_.doc().at("land"), "name");
    const auto suggested =
      path.isEmpty() ? folder_ + "/" + name + (symbol ? ".kicad_sym" : ".kicad_mod") : path;
    // A library is merged, not overwritten, and the editor asks itself before it replaces anything.
    path = QFileDialog::getSaveFileName(this, symbol ? "Save symbol into library" : "Save footprint",
                                        suggested, symbol ? symbolFilter : footprintFilter, nullptr,
                                        QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty()) return;
    if (QFileInfo(path).suffix().isEmpty()) path += symbol ? ".kicad_sym" : ".kicad_mod";
    folder_ = QFileInfo(path).path();
  }
  symbol ? saveSymbol(path) : saveFootprint(path);
}

}  // namespace scadagent::qt
