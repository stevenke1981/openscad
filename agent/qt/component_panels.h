#pragma once

#include "component_model.h"

#include <QTableWidget>
#include <QWidget>

#include <functional>
#include <string>
#include <vector>

class QFormLayout;

namespace scadagent::qt {

using Report = std::function<void(const QString&)>;  // receives rejected input

// Generic form over fields of one or more objects of the document. An edit goes to all of them.
class PropertyForm final : public QWidget
{
public:
  PropertyForm(ComponentModel& model, Report report, QWidget *parent = nullptr);

  // `targets` are JSON pointers of the edited objects, "" is the document itself.
  void bind(const std::vector<Field>& fields, std::vector<std::string> targets);
  void flush();  // takes over text that is typed but not confirmed
  void focusField(const QString& key);

private:
  struct Row {
    Field field;
    QWidget *editor = nullptr;
    QString shown;
  };
  void rebuild(const std::vector<Field>& fields);
  void fill(Row& row);
  void commit(std::size_t row);
  void apply(const Field& field, const Json& value);

  ComponentModel& model_;
  Report report_;
  QFormLayout *layout_;
  std::vector<Row> rows_;
  std::vector<std::string> targets_;
};

// Pins or pads, one per row, in document order. Follows and drives the selection.
class ItemTable final : public QTableWidget
{
public:
  ItemTable(ComponentModel& model, Side side, Report report, QWidget *parent = nullptr);
  void refresh();
  void flush();

protected:
  void keyPressEvent(QKeyEvent *event) override;

private:
  void commit(int row, int column);
  void selectFromTable();

  ComponentModel& model_;
  Side side_;
  List list_;
  Report report_;
  std::vector<Field> fields_;
  bool updating_ = false;
};

}  // namespace scadagent::qt
