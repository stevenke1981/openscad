#include "component_panels.h"
#include <qstyleoption.h>
#include <qtmetamacros.h>
#include <qabstractitemmodel.h>
#include <qnamespace.h>
#include <qtablewidget.h>
#include <qcontainerfwd.h>
#include <qabstractitemview.h>

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QKeyEvent>
#include <QLineEdit>
#include <QScopedValueRollback>
#include <QSignalBlocker>
#include <QStyledItemDelegate>

#include <algorithm>
#include <cstddef>
#include <exception>
#include <string>
#include <utility>
#include "qt/component_model.h"
#include <vector>

namespace scadagent::qt {
namespace {

constexpr int longestText = 16 * 1024 * 1024;  // matches the largest file the core reads

QLineEdit *lineEditor(QWidget *parent)
{
  auto *edit = new QLineEdit(parent);
  edit->setMaxLength(longestText);
  return edit;
}

// Lists the choices of a field, plus the present value when a file uses one we do not offer.
void fillChoices(QComboBox *box, const Field& field, const QString& current)
{
  box->clear();
  for (const auto& choice : field.choices) box->addItem(choice.first);
  if (!current.isEmpty() && box->findText(current) < 0) box->addItem(current);
  box->setCurrentIndex(current.isEmpty() ? -1 : box->findText(current));
}

class FieldDelegate final : public QStyledItemDelegate
{
public:
  FieldDelegate(const std::vector<Field>& fields, QObject *parent)
    : QStyledItemDelegate(parent), fields_(fields)
  {
  }
  QWidget *createEditor(QWidget *parent, const QStyleOptionViewItem&,
                        const QModelIndex& index) const override
  {
    const auto& field = fields_.at(static_cast<std::size_t>(index.column()));
    if (field.type != Field::Type::Choice) {
      auto *edit = lineEditor(parent);
      edit->setFrame(false);
      return edit;
    }
    auto *box = new QComboBox(parent);
    fillChoices(box, field, index.data().toString());
    auto *self = const_cast<FieldDelegate *>(this);
    connect(box, &QComboBox::activated, self, [self, box] {
      emit self->commitData(box);
      emit self->closeEditor(box);
    });
    return box;
  }
  void setEditorData(QWidget *editor, const QModelIndex& index) const override
  {
    if (auto *box = qobject_cast<QComboBox *>(editor))
      box->setCurrentIndex(box->findText(index.data().toString()));
    else QStyledItemDelegate::setEditorData(editor, index);
  }
  void setModelData(QWidget *editor, QAbstractItemModel *model, const QModelIndex& index) const override
  {
    if (const auto *box = qobject_cast<QComboBox *>(editor)) model->setData(index, box->currentText());
    else QStyledItemDelegate::setModelData(editor, model, index);
  }

private:
  const std::vector<Field>& fields_;
};

}  // namespace

PropertyForm::PropertyForm(ComponentModel& model, Report report, QWidget *parent)
  : QWidget(parent), model_(model), report_(std::move(report)), layout_(new QFormLayout(this))
{
  layout_->setContentsMargins(6, 6, 6, 6);
  layout_->setVerticalSpacing(4);
  layout_->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
}

void PropertyForm::bind(const std::vector<Field>& fields, std::vector<std::string> targets)
{
  targets_ = std::move(targets);
  const bool same = std::ranges::equal(rows_, fields, [](const Row& row, const Field& field) {
    return row.field.key == field.key && row.field.label == field.label &&
           row.field.type == field.type && row.field.choices == field.choices;
  });
  if (!same) rebuild(fields);
  for (auto& row : rows_) fill(row);
}

void PropertyForm::rebuild(const std::vector<Field>& fields)
{
  rows_.clear();
  while (layout_->rowCount()) {
    // Deleted later because the change may come from a signal of one of these editors.
    const auto row = layout_->takeRow(0);
    for (auto const *item : {row.labelItem, row.fieldItem}) {
      if (!item) continue;
      if (auto *widget = item->widget()) {
        widget->disconnect(this);
        widget->hide();
        widget->setObjectName({});
        widget->deleteLater();
      }
      delete item;
    }
  }
  for (const auto& field : fields) {
    const auto index = rows_.size();
    QWidget *editor = nullptr;
    if (field.type == Field::Type::Check) {
      auto *box = new QCheckBox(field.label, this);
      connect(box, &QCheckBox::clicked, this, [this, index, box](bool on) {
        box->setTristate(false);
        apply(rows_[index].field, on);
      });
      editor = box;
    } else if (field.type == Field::Type::Choice) {
      auto *box = new QComboBox(this);
      box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
      box->setMinimumContentsLength(6);
      connect(box, &QComboBox::activated, this, [this, index] { commit(index); });
      editor = box;
    } else {
      auto *edit = lineEditor(this);
      connect(edit, &QLineEdit::editingFinished, this, [this, index] { commit(index); });
      editor = edit;
    }
    editor->setObjectName("field" + QString::fromStdString(field.key).replace('/', '-'));
    editor->setAccessibleName(field.label);
    layout_->addRow(field.type == Field::Type::Check ? QString() : field.label, editor);
    rows_.push_back({.field = field, .editor = editor, .shown = {}});
  }
}

void PropertyForm::fill(Row& row)
{
  const auto value = [&](const std::string& target) {
    const Json::json_pointer at(target + row.field.key);
    return model_.doc().contains(at) ? model_.doc().at(at) : Json();
  };
  const Json first = targets_.empty() ? Json() : value(targets_.front());
  const bool mixed =
    std::ranges::any_of(targets_, [&](const auto& target) { return value(target) != first; });
  const QString text = mixed ? QString() : display(row.field, first);
  const QSignalBlocker blocker(row.editor);
  if (auto *check = qobject_cast<QCheckBox *>(row.editor)) {
    check->setTristate(mixed);
    check->setCheckState(mixed ? Qt::PartiallyChecked : first == true ? Qt::Checked : Qt::Unchecked);
  } else if (auto *box = qobject_cast<QComboBox *>(row.editor)) {
    fillChoices(box, row.field, text);
  } else if (auto *edit = qobject_cast<QLineEdit *>(row.editor)) {
    // Keep what the user is typing when something else changed the document.
    const bool typing = edit->hasFocus() && edit->isModified() && row.shown == text;
    if (!typing && edit->text() != text) {
      edit->setText(text);
      edit->setCursorPosition(0);
    }
    edit->setPlaceholderText(mixed ? "mixed" : QString());
  }
  row.shown = text;
}

void PropertyForm::commit(std::size_t index)
{
  if (index >= rows_.size()) return;
  auto const& row = rows_[index];
  const auto *box = qobject_cast<QComboBox *>(row.editor);
  auto *edit = qobject_cast<QLineEdit *>(row.editor);
  const QString text = box ? box->currentText() : edit ? edit->text() : QString();
  if ((!box && !edit) || text == row.shown) return;
  try {
    const Field field = row.field;
    apply(field, parseField(field, text));
  } catch (const std::exception& error) {
    report_(QString::fromUtf8(error.what()));
    if (edit) {
      const QSignalBlocker blocker(edit);
      edit->setText(row.shown);
    }
  }
}

void PropertyForm::apply(const Field& field, const Json& value)
{
  const auto targets = targets_;  // notifications may bind the form to something else
  model_.edit([&](Json& doc) {
    for (const auto& target : targets) setField(doc.at(Json::json_pointer(target)), field, value);
  });
}

void PropertyForm::flush()
{
  for (std::size_t i = 0; i < rows_.size(); ++i)
    if (rows_[i].field.type != Field::Type::Check && rows_[i].field.type != Field::Type::Choice)
      commit(i);
}

void PropertyForm::focusField(const QString& key)
{
  for (const auto& row : rows_)
    if (QString::fromStdString(row.field.key) == "/" + key) {
      row.editor->show();  // a new row is shown late, and only visible widgets take focus
      row.editor->setFocus(Qt::ShortcutFocusReason);
      if (auto *edit = qobject_cast<QLineEdit *>(row.editor)) edit->selectAll();
    }
}

ItemTable::ItemTable(ComponentModel& model, Side side, Report report, QWidget *parent)
  : QTableWidget(parent),
    model_(model),
    side_(side),
    list_(side == Side::Symbol ? List::Pins : List::Pads),
    report_(std::move(report)),
    fields_(tableFields(side))
{
  setObjectName(side == Side::Symbol ? "pinTable" : "padTable");
  setAccessibleName(side == Side::Symbol ? "Pins" : "Pads");
  setColumnCount(static_cast<int>(fields_.size()));
  QStringList labels;
  for (const auto& field : fields_) labels << field.label;
  setHorizontalHeaderLabels(labels);
  setSelectionBehavior(SelectRows);
  setSelectionMode(ExtendedSelection);
  setEditTriggers(DoubleClicked | EditKeyPressed | AnyKeyPressed);
  setAlternatingRowColors(true);
  setTabKeyNavigation(false);  // Tab leaves the table, arrows move in it
  verticalHeader()->hide();
  verticalHeader()->setDefaultSectionSize(fontMetrics().height() + 8);
  setItemDelegate(new FieldDelegate(fields_, this));
  for (int column = 0; column < columnCount(); ++column) {
    const auto type = fields_[static_cast<std::size_t>(column)].type;
    setColumnWidth(column, fontMetrics().averageCharWidth() * (type == Field::Type::Choice   ? 15
                                                               : type == Field::Type::Layers ? 26
                                                                                             : 10));
  }
  connect(this, &QTableWidget::cellChanged, this, [this](int row, int column) { commit(row, column); });
  connect(this, &QTableWidget::itemSelectionChanged, this, [this] { selectFromTable(); });
}

void ItemTable::refresh()
{
  const QScopedValueRollback guard(updating_, true);
  const auto& items = model_.items(side_, list_);
  setRowCount(static_cast<int>(items.size()));
  for (int row = 0; row < rowCount(); ++row)
    for (int column = 0; column < columnCount(); ++column) {
      const auto& field = fields_[static_cast<std::size_t>(column)];
      const Json::json_pointer key(field.key);
      const auto& object = items[static_cast<std::size_t>(row)];
      const auto text = object.contains(key) ? display(field, object.at(key)) : QString();
      if (auto *cell = item(row, column)) {
        if (cell->text() != text) cell->setText(text);
      } else {
        setItem(row, column, new QTableWidgetItem(text));
      }
    }
  QItemSelection wanted;
  int first = -1;
  for (const auto ref : model_.selection(side_)) {
    if (ref.list != list_) continue;
    const int row = static_cast<int>(ref.index);
    if (first < 0) first = row;
    wanted.select(model()->index(row, 0), model()->index(row, columnCount() - 1));
  }
  std::vector<int> now, next;
  for (const auto& index : selectionModel()->selectedRows()) now.push_back(index.row());
  for (const auto& index : wanted.indexes())
    if (index.column() == 0) next.push_back(index.row());
  std::ranges::sort(now);
  std::ranges::sort(next);
  if (now == next) return;
  selectionModel()->select(wanted, QItemSelectionModel::ClearAndSelect);
  if (first >= 0) {
    selectionModel()->setCurrentIndex(model()->index(first, std::max(0, currentColumn())),
                                      QItemSelectionModel::NoUpdate);
    scrollTo(model()->index(first, 0));
  }
}

void ItemTable::commit(int row, int column)
{
  if (updating_) return;
  const auto field = fields_[static_cast<std::size_t>(column)];
  const Ref ref{.list = list_, .index = static_cast<std::size_t>(row)};
  const auto *object = model_.find(side_, ref);
  const Json::json_pointer key(field.key);
  const QString text = item(row, column)->text();
  if (!object || (object->contains(key) && display(field, object->at(key)) == text)) return;
  try {
    const auto value = parseField(field, text);
    model_.edit(
      [&](Json& doc) { setField(doc.at(Json::json_pointer(pointer(side_, ref))), field, value); });
  } catch (const std::exception& error) {
    report_(QString::fromUtf8(error.what()));
  }
  refresh();  // shows the value in its normal form, or the old one after bad input
}

void ItemTable::selectFromTable()
{
  if (updating_) return;
  Selection selection;
  for (const auto& index : selectionModel()->selectedRows())
    selection.push_back({.list = list_, .index = static_cast<std::size_t>(index.row())});
  if (selection.empty()) {
    model_.select(side_, {});
    return;
  }
  if (side_ == Side::Symbol && currentRow() >= 0) {
    // Show the unit of the chosen pin.
    if (const auto *pin =
          model_.find(side_, {.list = list_, .index = static_cast<std::size_t>(currentRow())})) {
      const int unit = static_cast<int>(numberAt(*pin, "unit")),
                style = static_cast<int>(numberAt(*pin, "style"));
      model_.setView(unit ? unit : model_.unit(), style ? style : model_.style());
    }
  }
  model_.select(side_, selection);
  refresh();
}

void ItemTable::flush()
{
  // Losing focus makes the open cell editor hand over its text.
  if (auto const *focus = QApplication::focusWidget(); focus && focus != this && isAncestorOf(focus))
    setFocus();
}

void ItemTable::keyPressEvent(QKeyEvent *event)
{
  if (event->key() == Qt::Key_Delete) {
    removeSelection(model_, side_);
    return;
  }
  QTableWidget::keyPressEvent(event);
}

}  // namespace scadagent::qt
