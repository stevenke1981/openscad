#pragma once

#include "agent.h"

#include <QDialog>

#include <cstddef>
#include <filesystem>
#include <vector>

#include <QStringList>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QPushButton;
class QTableWidget;

namespace scadagent::qt {

// Name and ports of the first .SUBCKT of a SPICE text. Both empty if there is none.
struct Subckt {
  QString name;
  QStringList ports;
};
Subckt firstSubckt(const QString& text);

// The core's component action "body" on a model file, which may have any name and sit anywhere:
// {"mesh", "warnings", ...}. The footprint of "component" says how its model is placed.
Json importBody(const std::filesystem::path& file, const Json& component);

// Puts a component document into the live project as one undoable edit: library entry, part, wires,
// board placement and the traces of the new part.
class PlaceDialog final : public QDialog
{
public:
  PlaceDialog(std::filesystem::path root, Json component, QWidget *parent = nullptr);

  // Request for live "place" from the current input. Fields at their default are left out.
  // Throws if the input cannot make a request.
  Json request() const;
  bool preview();
  bool place();  // previews first if needed. False if the project refuses the part
  bool setBody(const std::filesystem::path& file);  // false and a message if it cannot be read

private:
  void buildPart(const Json& design);
  void buildPins(const Json& state);
  void buildModel();
  void buildBoard(const Json& design);
  void fillModel();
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
  QGroupBox *model_ = nullptr;
  QPlainTextEdit *spice_ = nullptr;
  QLineEdit *spiceName_ = nullptr;
  // What fillModel wrote last. A field that still holds it follows the model text.
  QString filledName_;
  std::vector<QString> filledPorts_;
  Json mesh_;
  QLineEdit *body_ = nullptr;
  QLabel *bodyWarnings_ = nullptr;
  QWidget *content_ = nullptr;
  QGroupBox *board_ = nullptr;
  QDoubleSpinBox *x_ = nullptr;
  QDoubleSpinBox *y_ = nullptr;
  QDoubleSpinBox *rotation_ = nullptr;
  QComboBox *side_ = nullptr;
  QCheckBox *overhang_ = nullptr;
  QCheckBox *route_ = nullptr;
  QDoubleSpinBox *width_ = nullptr;
  QLabel *message_ = nullptr;
  QPushButton *place_ = nullptr;
};

}  // namespace scadagent::qt
