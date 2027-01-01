#pragma once

#include "agent.h"

#include <QDialog>

#include <cstddef>
#include <filesystem>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTableWidget;

namespace scadagent::qt {

// Puts a component document into the live project as one undoable edit: library entry, part, wires,
// board placement and the traces of the new part.
class PlaceDialog final : public QDialog
{
public:
  PlaceDialog(std::filesystem::path root, Json component, QWidget *parent = nullptr);

  // Request for live "place" from the current input.
  Json request() const;
  bool preview();
  bool place();  // previews first if needed. False if the project refuses the part

private:
  void buildPart(const Json& design);
  void buildPins(const Json& state);
  void buildBoard(const Json& design);
  void outdated();
  void say(const QString& text, bool problem);

  std::filesystem::path root_;
  Json component_;
  Json changes_;
  std::size_t revision_ = 0;
  QLineEdit *name_ = nullptr;
  QLineEdit *library_ = nullptr;
  QLineEdit *value_ = nullptr;
  QComboBox *sheet_ = nullptr;
  QCheckBox *exclude_ = nullptr;
  QDoubleSpinBox *height_ = nullptr;
  QTableWidget *pins_ = nullptr;
  QGroupBox *board_ = nullptr;
  QDoubleSpinBox *x_ = nullptr;
  QDoubleSpinBox *y_ = nullptr;
  QComboBox *rotation_ = nullptr;
  QCheckBox *route_ = nullptr;
  QDoubleSpinBox *width_ = nullptr;
  QLabel *message_ = nullptr;
  QPushButton *place_ = nullptr;
};

}  // namespace scadagent::qt
