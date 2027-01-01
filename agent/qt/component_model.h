#pragma once

#include "agent.h"

#include <QPainterPath>
#include <QPointF>
#include <QString>
#include <QStringList>

#include <cstdint>
#include <array>
#include <compare>
#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// Document state and item geometry of the component editor. No widgets.
namespace scadagent::qt {

enum class Side : std::uint8_t { Symbol, Footprint };
enum class List : std::uint8_t { Graphics, Pads, Pins, Properties };
enum class Tool : std::uint8_t { Select, Pin, Pad, Line, Rectangle, Circle, Arc, Poly, Text };

// One drawable item, named by its place in the document.
struct Ref {
  List list = List::Graphics;
  std::size_t index = 0;
  auto operator<=>(const Ref&) const = default;
};
using Selection = std::vector<Ref>;

constexpr double symbolGrid = 1.27;

const char *sideKey(Side side);
const char *listKey(List list);
std::string pointer(Side side, Ref ref);  // JSON pointer, e.g. /symbol/pins/3
double tidy(double value);                // rounds to the 6 decimals of the files

// The component document with undo history, selection and the unit and style being edited.
class ComponentModel
{
public:
  using Change = std::function<void(Json&)>;

  const Json& doc() const { return now_.doc; }
  const Json *find(Side side, Ref ref) const;
  const Json& items(Side side, List list) const;
  std::vector<Ref> visible(Side side) const;
  bool isVisible(Side side, Ref ref) const;

  // Applies one undoable change. Returns false when the document did not change. A change that throws
  // leaves the document as it was.
  bool edit(const Change& change);
  bool editAndSelect(const Change& change, Side side, Selection selection);
  void undo();
  void redo();
  bool canUndo() const { return !undo_.empty(); }
  bool canRedo() const { return !redo_.empty(); }

  const Selection& selection(Side side) const;
  void select(Side side, Selection selection);

  // Installs a new document and forgets the history. `symbol` and `footprint` tell which sides now
  // match their source. A side that is kept also keeps its unsaved state.
  void load(Json doc, bool symbol, bool footprint);
  void markSaved(Side side);
  bool dirty(Side side) const;

  int unit() const { return unit_; }
  int style() const { return style_; }
  int unitCount() const;
  int styleCount() const;
  void setView(int unit, int style);
  bool showHidden() const { return showHidden_; }
  void setShowHidden(bool on);

  // Called after every change of document, selection or view.
  std::vector<std::function<void()>> listeners;

private:
  struct State {
    Json doc;
    std::array<Selection, 2> selection;
  };
  bool commit(const Change& change, const std::function<void()>& select);
  void notify();
  void clampSelection();

  State now_;
  std::vector<State> undo_;
  std::vector<State> redo_;
  std::array<Json, 2> saved_;
  int unit_ = 1;
  int style_ = 1;
  bool showHidden_ = false;
};

// Item geometry in document coordinates (symbol Y up, footprint Y down).
double numberAt(const Json& item, const char *key, double fallback = 0);
QString textAt(const Json& item, const char *key);
QPointF pointAt(const Json& item, const char *x, const char *y);
QPointF pinEnd(const Json& pin);  // where the pin meets the body
QString propertyText(const Json& doc, Side side, const Json& property);
int horizontalJustify(const Json& item);  // -1 left, 0 centre, 1 right, read from "extra"
int verticalJustify(const Json& item);    // -1 top, 0 centre, 1 bottom
QPainterPath outline(const Json& doc, Side side, Ref ref, const Json& item);
bool isFilled(const Json& item);
QPointF anchorOf(const Json& doc, Side side, Ref ref, const Json& item);
void translate(Json& item, QPointF by);
void rotateQuarter(Json& item, Side side, QPointF pivot);  // 90 degrees counterclockwise on screen

// Distance-based pick. Empty when nothing is within `tolerance`.
std::optional<Ref> pick(const ComponentModel& model, Side side, QPointF at, double tolerance);

// Builds the item a tool draws from the clicked points, or null when they are degenerate.
Json makeItem(const ComponentModel& model, Side side, Tool tool, const std::vector<QPointF>& points,
              double rotation, const std::string& layer);
List listFor(Tool tool);
std::string nextNumber(const Json& items);

// Undoable operations on the selection.
bool removeSelection(ComponentModel& model, Side side);  // false if only required fields are selected
void rotateSelection(ComponentModel& model, Side side, double grid);
void duplicateSelection(ComponentModel& model, Side side, double grid);
void moveSelection(ComponentModel& model, Side side, QPointF by);

// Editable fields, shared by the property form and the tables.
struct Field {
  enum class Type : std::uint8_t { Number, Integer, Text, Check, Choice, Layers, Points };
  std::string key;  // JSON pointer below the edited object
  QString label;
  Type type = Type::Text;
  std::vector<std::pair<QString, Json>> choices;
};
QStringList footprintLayers();
std::vector<Field> itemFields(Side side, Ref ref, const Json& item);
std::vector<Field> documentFields(Side side);
std::vector<Field> tableFields(Side side);
QString display(const Field& field, const Json& value);
// Throws std::invalid_argument with a readable message for text the field cannot take.
Json parseField(const Field& field, const QString& text);
// Writes one field. Changing a pad type also fixes its drill and standard layers.
void setField(Json& object, const Field& field, const Json& value);

}  // namespace scadagent::qt
