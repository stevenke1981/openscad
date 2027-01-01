#include "agent.h"
#include <qhashfunctions.h>
#include <qtypes.h>
#include <qfiledevice.h>
#include <qcontainerfwd.h>
#include <qtestsupport_widgets.h>
#include <qpoint.h>
#include <qnamespace.h>
#include <qtestmouse.h>
#include <qcoreevent.h>
#include <qtestkeyboard.h>
#include <qtablewidget.h>
#include <qobject.h>
#include <qcoreapplication.h>
#include "component/component.h"
#include "qt/component_canvas.h"
#include "qt/component_editor.h"
#include "live/live.h"
#include "mechanical/mechanical.h"
#include "qt/component_model.h"
#include "qt/component_place.h"
#include "qt/panel.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDockWidget>
#include <QDoubleSpinBox>
#include <QGraphicsItem>
#include <QGraphicsPathItem>
#include <QGraphicsScene>
#include <QGraphicsView>
#include <QGroupBox>
#include <QPushButton>
#include <QDir>
#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMainWindow>
#include <QPlainTextEdit>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QToolButton>
#include <QWheelEvent>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <exception>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using namespace scadagent::qt;
using scadagent::Json;
namespace component = scadagent::component;

int failures = 0;

void expect(bool ok, const std::string& what)
{
  if (ok) return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}

bool near(const Json& value, double expected)
{
  return std::abs(value.get<double>() - expected) < 1e-9;
}

// Two symbols with entries the editor does not model. Keep_Me uses unusual spacing on purpose.
constexpr std::string_view keepMe = R"KI((symbol   "Keep_Me"
		(property "Reference" "U" (at 0 0 0) (effects (font (size 1.27 1.27))))
		(symbol "Keep_Me_1_1" (pin input line (at -5.08 0 0)   (length 2.54)
			(name "say \"hi\"" (effects (font (size 1.27 1.27)))) (number "7" (effects (font (size 1.27 1.27))))))
		(embedded_fonts no)
	))KI";
constexpr std::string_view dual = R"KI((symbol "Dual"
		(pin_names (offset 0.254))
		(exclude_from_sim no)
		(in_bom yes)
		(on_board yes)
		(property "Reference" "U" (at 0 6.35 0) (effects (font (size 1.27 1.27))))
		(property "Value" "Dual" (at 0 -6.35 0) (effects (font (size 1.27 1.27))))
		(property "Footprint" "Lib:SO_2" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
		(property "Datasheet" "" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
		(property "ki_fp_filters" "SO*" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
		(symbol "Dual_0_1"
			(rectangle (start -2.54 -2.54) (end 2.54 2.54) (stroke (width 0.254) (type default)) (fill (type background)))
			(bezier (pts (xy 0 0) (xy 1 1) (xy 2 1) (xy 3 0)) (stroke (width 0) (type default)) (fill (type none)))
		)
		(symbol "Dual_1_1"
			(pin input line (at -5.08 0 0) (length 2.54) (name "A" (effects (font (size 1.27 1.27)))) (number "1" (effects (font (size 1.27 1.27))))
				(alternate "ALT" output line))
		)
		(symbol "Dual_2_1"
			(pin output line (at 5.08 0 180) (length 2.54) (name "B" (effects (font (size 1.27 1.27)))) (number "2" (effects (font (size 1.27 1.27)))))
		)
	))KI";

QByteArray library()
{
  QByteArray text = "(kicad_symbol_lib\n\t(version 20251024)\n\t(generator \"other_tool\")\n\t";
  text.append(keepMe.data(), static_cast<qsizetype>(keepMe.size()));
  text += "\n\t";
  text.append(dual.data(), static_cast<qsizetype>(dual.size()));
  return text + "\n)\n";
}

QByteArray footprint(const QByteArray& name)
{
  return "(footprint \"" + name +
         "\"\n\t(version 20260206)\n\t(generator \"pcbnew\")\n\t(layer \"F.Cu\")\n"
         "\t(attr smd)\n"
         "\t(pad \"1\" smd rect (at -1 0) (size 1 1.4) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") "
         "(solder_mask_margin 0.07) (uuid \"c1\"))\n"
         "\t(pad \"2\" smd rect (at 1 0) (size 1 1.4) (layers \"F.Cu\" \"F.Mask\" \"F.Paste\") (uuid "
         "\"c2\"))\n"
         "\t(model \"a.step\" (offset (xyz 0 0 0)) (scale (xyz 1 1 1)) (rotate (xyz 0 0 0)))\n)\n";
}

void write(const QString& path, const QByteArray& text)
{
  QFile file(path);
  if (!file.open(QIODevice::WriteOnly) || file.write(text) != text.size())
    throw std::runtime_error("cannot write " + path.toStdString());
}

QByteArray read(const QString& path)
{
  QFile file(path);
  if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("cannot read " + path.toStdString());
  return file.readAll();
}

// A shown editor whose questions are answered and counted by the test.
struct Fixture {
  QTemporaryDir folder;
  ComponentEditor editor{std::filesystem::path(folder.path().toStdU16String())};
  int questions = 0;
  bool answer = false;
  QString lastQuestion;

  Fixture()
  {
    editor.confirm = [this](const QString& question, const QString&) {
      ++questions;
      lastQuestion = question;
      return answer;
    };
    editor.chooseSymbol = [](const QStringList&) -> QString {
      throw std::runtime_error("unexpected chooser");
    };
    editor.resize(1280, 800);
    editor.show();
    editor.activateWindow();
    if (!QTest::qWaitForWindowActive(&editor)) throw std::runtime_error("window is not active");
  }
  QString path(const char *name) const { return folder.filePath(name); }
  const Json& symbol() { return editor.model().doc().at("symbol"); }
  const Json& land() { return editor.model().doc().at("land"); }
  template <typename T>
  T *get(const char *name)
  {
    auto *found = editor.findChild<T *>(name);
    if (!found) throw std::runtime_error(std::string("missing control ") + name);
    return found;
  }
  void trigger(const char *name) { get<QAction>(name)->trigger(); }
  QString message() { return get<QLabel>("componentMessage")->text(); }
  QPoint at(Side side, double x, double y) { return editor.canvas(side)->toScreen({x, y}).toPoint(); }
  void click(Side side, double x, double y, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
  {
    // Past the double-click time of the previous click at the same place.
    QTest::mouseClick(editor.canvas(side), Qt::LeftButton, modifiers, at(side, x, y));
  }
  void drag(Side side, QPointF from, QPointF to, Qt::MouseButton button = Qt::LeftButton)
  {
    auto *canvas = editor.canvas(side);
    const QPoint a = at(side, from.x(), from.y()), b = at(side, to.x(), to.y());
    QTest::mousePress(canvas, button, Qt::NoModifier, a);
    for (int step = 1; step <= 4; ++step) {
      const QPointF p = QPointF(a) + QPointF(b - a) * step / 4;
      QMouseEvent move(QEvent::MouseMove, p, canvas->mapToGlobal(p), Qt::NoButton, button,
                       Qt::NoModifier);
      QApplication::sendEvent(canvas, &move);
    }
    QTest::mouseRelease(canvas, button, Qt::NoModifier, b);
  }
  void key(Side side, Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier)
  {
    QTest::keyClick(editor.canvas(side), key, modifiers);
  }
  void type(const char *field, const QString& text)
  {
    auto *edit = get<QLineEdit>(field);
    edit->setFocus();
    edit->selectAll();
    QTest::keyClicks(edit, text);
    QTest::keyClick(edit, Qt::Key_Return);
  }
};

void placePinAndHistory()
{
  Fixture f;
  f.editor.newComponent("resistor");
  const Json before = f.editor.model().doc();
  const auto count = f.symbol().at("pins").size();
  auto *canvas = f.editor.canvas(Side::Symbol);
  QTest::mouseMove(canvas, f.at(Side::Symbol, 0, 0));
  f.key(Side::Symbol, Qt::Key_P);
  expect(canvas->tool() == Tool::Pin && f.get<QAction>("symbolTool-pin")->isChecked(),
         "P selects the pin tool");
  f.click(Side::Symbol, 3.9, 1.1);  // not on the grid
  expect(f.symbol().at("pins").size() == count + 1, "a click places one pin");
  const Json pin = f.symbol().at("pins").back();
  expect(near(pin.at("x"), 3.81) && near(pin.at("y"), 1.27), "pin snaps to 1.27 mm with Y up");
  expect(pin.at("number") == "3" && pin.at("unit") == 1, "pin gets the next number and the shown unit");
  expect(f.get<QLabel>("componentTitle")->text().contains("unsaved"), "dirty indicator");

  f.key(Side::Symbol, Qt::Key_Escape);
  expect(canvas->tool() == Tool::Select, "Escape leaves the tool");
  f.drag(Side::Symbol, {3.81, 1.27}, {6.35, -1.27});
  expect(near(f.symbol().at("pins").back().at("x"), 6.35) &&
           near(f.symbol().at("pins").back().at("y"), -1.27),
         "dragging moves the pin");
  f.key(Side::Symbol, Qt::Key_R);
  expect(near(f.symbol().at("pins").back().at("rotation"), 90) &&
           near(f.symbol().at("pins").back().at("x"), 6.35),
         "R turns the pin about its connection point");
  f.key(Side::Symbol, Qt::Key_Up);
  expect(near(f.symbol().at("pins").back().at("y"), 0), "arrow key nudges one grid step up");
  const Json after = f.editor.model().doc();

  for (int i = 0; i < 4; ++i) f.key(Side::Symbol, Qt::Key_Z, Qt::ControlModifier);
  expect(f.editor.model().doc() == before, "four undos restore the document");
  expect(!f.get<QAction>("undoEdit")->isEnabled() && !f.editor.model().dirty(Side::Symbol),
         "undo back to the start is clean");
  for (int i = 0; i < 4; ++i) f.key(Side::Symbol, Qt::Key_Y, Qt::ControlModifier);
  expect(f.editor.model().doc() == after, "redo restores the edits");

  // Escape during a drag cancels the move.
  QTest::mousePress(canvas, Qt::LeftButton, Qt::NoModifier, f.at(Side::Symbol, 6.35, 0));
  const QPointF away = f.at(Side::Symbol, 8.89, 0);
  QMouseEvent move(QEvent::MouseMove, away, canvas->mapToGlobal(away), Qt::NoButton, Qt::LeftButton,
                   Qt::NoModifier);
  QApplication::sendEvent(canvas, &move);
  f.key(Side::Symbol, Qt::Key_Escape);
  QTest::mouseRelease(canvas, Qt::LeftButton, Qt::NoModifier, away.toPoint());
  expect(f.editor.model().doc() == after, "Escape cancels a drag");
  f.key(Side::Symbol, Qt::Key_Delete);
  expect(f.symbol().at("pins").size() == count, "Delete removes the selected pin");
}

void symbolShapes()
{
  Fixture f;
  f.editor.newComponent("blank");
  const auto& graphics = [&]() -> const Json& { return f.symbol().at("graphics"); };
  f.trigger("symbolTool-rectangle");
  f.drag(Side::Symbol, {-2.54, -2.54}, {2.54, 2.54});
  expect(graphics().size() == 1 && graphics()[0].at("kind") == "rectangle" &&
           near(graphics()[0].at("x2"), 2.54),
         "rectangle by dragging");
  f.trigger("symbolTool-circle");
  f.click(Side::Symbol, 0, 0);
  f.click(Side::Symbol, 1.27, 0);
  expect(graphics().size() == 2 && near(graphics()[1].at("radius"), 1.27), "circle by two clicks");
  f.trigger("symbolTool-arc");
  f.click(Side::Symbol, -1.27, 0);
  f.click(Side::Symbol, 1.27, 0);
  f.click(Side::Symbol, 2.54, 0);
  expect(graphics().size() == 2 && f.message().contains("do not form"),
         "straight arc is refused with a message");
  f.click(Side::Symbol, 0, 1.27);
  expect(
    graphics().size() == 3 && near(graphics()[2].at("ym"), 1.27) && near(graphics()[2].at("x2"), 1.27),
    "arc takes another middle point");
  f.trigger("symbolTool-polyline");
  f.click(Side::Symbol, -3.81, 0);
  f.click(Side::Symbol, 0, 3.81);
  f.click(Side::Symbol, 3.81, 0);
  expect(graphics().size() == 3, "polyline is open until Enter");
  f.key(Side::Symbol, Qt::Key_Return);
  expect(graphics().size() == 4 &&
           graphics()[3].at("points") == Json({{-3.81, 0.0}, {0.0, 3.81}, {3.81, 0.0}}),
         "Enter ends the polyline");
  f.trigger("symbolTool-text");
  f.click(Side::Symbol, 0, -3.81);
  auto *text = f.get<QLineEdit>("field-text");
  expect(text->hasFocus(), "placing a text moves the focus to its content");
  QTest::keyClicks(text, "hello");
  QTest::keyClick(text, Qt::Key_Return);
  expect(graphics().size() == 5 && graphics()[4].at("text") == "hello", "typed text");
  expect(component::check(f.editor.model().doc()).at("valid") == true, "drawn shapes pass the check");

  // Keyboard only: steer the crosshair and press Enter.
  f.editor.canvas(Side::Symbol)->setFocus();
  f.key(Side::Symbol, Qt::Key_P);
  QTest::mouseMove(f.editor.canvas(Side::Symbol), f.at(Side::Symbol, 5.08, 0));
  f.key(Side::Symbol, Qt::Key_Right);
  f.key(Side::Symbol, Qt::Key_Return);
  expect(f.symbol().at("pins").size() == 1 && near(f.symbol().at("pins")[0].at("x"), 6.35),
         "pin by keyboard");
}

void placePadAndSelection()
{
  Fixture f;
  f.editor.newComponent("resistor");
  f.get<QTabWidget>("componentPages")->setCurrentIndex(1);
  auto *canvas = f.editor.canvas(Side::Footprint);
  const auto count = f.land().at("pads").size();
  f.get<QComboBox>("gridSelector")->setCurrentIndex(2);
  expect(canvas->grid() == 0.5, "grid selector");
  f.trigger("footprintTool-pad");
  f.click(Side::Footprint, 1.05, 1.4);
  expect(f.land().at("pads").size() == count + 1, "a click places one pad");
  const Json pad = f.land().at("pads").back();
  expect(near(pad.at("x"), 1) && near(pad.at("y"), 1.5) &&
           f.at(Side::Footprint, 0, 1).y() > f.at(Side::Footprint, 0, 0).y(),
         "pad snaps to the grid with Y down");

  f.get<QComboBox>("layerSelector")->setCurrentText("B.SilkS");
  f.trigger("footprintTool-line");
  f.click(Side::Footprint, -1.5, 1);
  f.click(Side::Footprint, -0.5, 1.5);
  const Json line = f.land().at("graphics").back();
  expect(line.at("kind") == "line" && line.at("layer") == "B.SilkS" && near(line.at("y2"), 1.5),
         "line on the active layer");

  // Box selection, multi-select move and duplicate.
  f.trigger("footprintTool-select");
  f.key(Side::Footprint, Qt::Key_A, Qt::ControlModifier);
  const auto all = f.editor.model().selection(Side::Footprint).size();
  expect(all == f.editor.model().visible(Side::Footprint).size() && all > 4, "Ctrl+A selects all");
  f.key(Side::Footprint, Qt::Key_Escape);
  expect(f.editor.model().selection(Side::Footprint).empty(), "Escape clears the selection");
  const Json first = f.land().at("pads")[0], second = f.land().at("pads")[1];
  f.click(Side::Footprint, first.at("x"), first.at("y"));
  f.click(Side::Footprint, second.at("x"), second.at("y"), Qt::ShiftModifier);
  expect(f.editor.model().selection(Side::Footprint) ==
           Selection({{.list = List::Pads, .index = 0}, {.list = List::Pads, .index = 1}}),
         "Shift adds to the selection");
  f.key(Side::Footprint, Qt::Key_Down);
  expect(near(f.land().at("pads")[0].at("y"), 0.5) && near(f.land().at("pads")[1].at("y"), 0.5),
         "arrow moves all selected pads down");
  f.key(Side::Footprint, Qt::Key_D, Qt::ControlModifier);
  expect(f.land().at("pads").size() == count + 3 && f.land().at("pads").back().at("number") == "5" &&
           near(f.land().at("pads").back().at("y"), 1.0),
         "Ctrl+D duplicates with new numbers");

  // View control does not edit anything.
  const Json doc = f.editor.model().doc();
  const QPointF anchor = canvas->rect().center() + QPoint(60, 40);
  const QPointF under = canvas->toDocument(anchor);
  const double scale = canvas->pixelsPerMm();
  QWheelEvent wheel(anchor, canvas->mapToGlobal(anchor), {}, {0, 120}, Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false);
  QApplication::sendEvent(canvas, &wheel);
  const QPointF now = canvas->toDocument(anchor);
  expect(canvas->pixelsPerMm() > scale && std::hypot(now.x() - under.x(), now.y() - under.y()) < 1e-9,
         "wheel zooms about the cursor");
  const QPoint origin = f.at(Side::Footprint, 0, 0);
  f.drag(Side::Footprint, {0, 0}, {1, 1}, Qt::MiddleButton);
  expect((f.at(Side::Footprint, 0, 0) - origin).manhattanLength() > 20, "middle drag pans");
  expect(f.editor.model().doc() == doc, "zoom and pan leave the document alone");
}

void tablesAndForm()
{
  Fixture f;
  f.editor.newComponent("resistor");
  f.get<QTabWidget>("componentPanels")->setCurrentIndex(2);
  auto const *table = f.get<QTableWidget>("pinTable");
  expect(table->rowCount() == 2 && table->item(0, 0)->text() == "1", "pin table content");
  // Edit a cell as a user does.
  const auto cell = table->visualItemRect(table->item(0, 1)).center();
  QTest::mouseClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, cell);
  expect(f.editor.model().selection(Side::Symbol) == Selection({{.list = List::Pins, .index = 0}}),
         "table row selects the pin");
  QTest::mouseDClick(table->viewport(), Qt::LeftButton, Qt::NoModifier, cell);
  auto *edit = qobject_cast<QLineEdit *>(QApplication::focusWidget());
  if (!edit) throw std::runtime_error("no cell editor");
  edit->selectAll();
  QTest::keyClicks(edit, "ANODE");
  QTest::keyClick(edit, Qt::Key_Return);
  QCoreApplication::processEvents();  // the view takes the text over in a queued call
  expect(f.symbol().at("pins")[0].at("name") == "ANODE", "cell edit reaches the document");
  table->item(0, 6)->setText("1.27");
  expect(near(f.symbol().at("pins")[0].at("x"), 1.27), "position edit in the table");
  const Json before = f.editor.model().doc();
  table->item(0, 6)->setText("1,27 nonsense");
  expect(f.editor.model().doc() == before && table->item(0, 6)->text() == "1.27",
         "bad number is put back");
  auto *issues = f.get<QListWidget>("issueList");
  expect(issues->count() == 1 && issues->item(0)->text().contains("nonsense"),
         "bad number is reported in the list");

  f.click(Side::Symbol, 0, -3.3);  // on the line of pin 2
  expect(table->selectionModel()->selectedRows().size() == 1 &&
           table->selectionModel()->selectedRows()[0].row() == 1,
         "canvas selection shows in the table");
  f.type("field-length", "2.54");
  expect(near(f.symbol().at("pins")[1].at("length"), 2.54) && table->item(1, 9)->text() == "2.54",
         "form edit reaches document and table");
  f.type("field-reference", "RX");
  expect(f.editor.model().doc().at("reference") == "RX", "component field edit");
  f.get<QTabWidget>("componentPanels")->setCurrentIndex(1);
  const bool hidden = f.symbol().at("hidePinNumbers");
  auto *numbers = f.get<QCheckBox>("field-symbol-hidePinNumbers");
  QTest::mouseClick(numbers, Qt::LeftButton, Qt::NoModifier, QPoint(8, numbers->height() / 2));
  expect(f.symbol().at("hidePinNumbers") != hidden, "pin number visibility");

  // Text typed but not confirmed is part of the next command.
  auto *value = f.get<QLineEdit>("field-value");
  value->setFocus();
  value->selectAll();
  QTest::keyClicks(value, "4k7");
  expect(f.editor.model().doc().at("value") != "4k7", "typing alone does not edit");
  expect(f.editor.saveSymbol(f.path("typed.kicad_sym")) &&
           read(f.path("typed.kicad_sym")).contains("\"4k7\""),
         "save takes over typed text");

  // Pad type change keeps the pad valid.
  f.editor.showSide(Side::Footprint);
  f.get<QTabWidget>("componentPanels")->setCurrentIndex(2);
  auto const *pads = f.get<QTableWidget>("padTable");
  pads->item(0, 1)->setText("thru_hole");
  const auto& pad = f.land().at("pads")[0];
  expect(pad.at("drill").get<double>() > 0 && pad.at("layers") == Json({"*.Cu", "*.Mask"}),
         "through-hole pad gets a drill and all copper layers");
  // A violation leads to its item.
  pads->item(1, 6)->setText("0");
  int row = -1;
  for (int i = 0; i < issues->count(); ++i)
    if (issues->item(i)->text().contains("land.pads[1]")) row = i;
  if (row < 0) throw std::runtime_error("no violation for the pad without width");
  f.editor.showSide(Side::Symbol);
  f.get<QTabWidget>("componentPanels")->setCurrentWidget(issues);
  const auto place = issues->visualItemRect(issues->item(row)).center();
  QTest::mouseClick(issues->viewport(), Qt::LeftButton, Qt::NoModifier, place);
  QTest::mouseDClick(issues->viewport(), Qt::LeftButton, Qt::NoModifier, place);
  expect(f.editor.side() == Side::Footprint &&
           f.editor.model().selection(Side::Footprint) == Selection({{.list = List::Pads, .index = 1}}),
         "double-clicking a violation selects its pad");
}

void unitsAndExtra()
{
  Fixture f;
  const auto path = f.path("lib.kicad_sym");
  write(path, library());
  QStringList offered;
  f.editor.chooseSymbol = [&](const QStringList& names) {
    offered = names;
    return QString("Dual");
  };
  expect(f.editor.openSymbol(path), "open from library");
  expect(offered == QStringList({"Keep_Me", "Dual"}), "chooser lists the symbols");
  auto& model = f.editor.model();
  const auto pins = [&] {
    std::string numbers;
    for (const auto ref : model.visible(Side::Symbol))
      if (ref.list == List::Pins)
        numbers += model.find(Side::Symbol, ref)->at("number").get<std::string>();
    return numbers;
  };
  const auto hasBody = [&] {
    const auto items = model.visible(Side::Symbol);
    return std::ranges::any_of(items, [](Ref ref) { return ref.list == List::Graphics; });
  };
  auto *unit = f.get<QComboBox>("unitSelector");
  expect(unit->count() == 3 && pins() == "1" && hasBody(), "unit 1 shows its pin and the shared body");
  unit->setFocus();
  QTest::keyClick(unit, Qt::Key_Down);
  expect(model.unit() == 2 && pins() == "2" && hasBody(), "unit 2 shows its pin and the shared body");
  f.click(Side::Symbol, -5.08, 0);
  expect(model.selection(Side::Symbol).empty(), "pins of other units cannot be picked");
  f.key(Side::Symbol, Qt::Key_P);
  f.click(Side::Symbol, 5.08, 2.54);
  expect(f.symbol().at("pins").back().at("unit") == 2, "new pins join the shown unit");
  f.key(Side::Symbol, Qt::Key_Escape);

  // Move the pin that carries an alternate function, save and look at the file.
  f.get<QTabWidget>("componentPanels")->setCurrentIndex(2);
  f.get<QTableWidget>("pinTable")->selectRow(0);
  expect(model.unit() == 1, "choosing a pin in the table shows its unit");
  f.key(Side::Symbol, Qt::Key_Left);
  expect(f.editor.saveSymbol(path), "save into the library: " + f.message().toStdString());
  expect(f.questions == 0, "no question for the symbol that was opened here");
  const QByteArray saved = read(path);
  expect(saved.contains(QByteArray(keepMe.data(), static_cast<qsizetype>(keepMe.size()))),
         "the other symbol keeps every byte");
  for (const auto *kept :
       {"(alternate \"ALT\" output line)", "(bezier", "ki_fp_filters", "(generator \"other_tool\")"})
    expect(saved.contains(kept), std::string("lost ") + kept);
  const auto text = saved.toStdString();
  const auto moved = component::parseSymbol(text, "Dual");
  expect(
    near(moved.at("symbol").at("pins")[0].at("x"), -6.35) && moved.at("symbol").at("pins").size() == 3,
    "edits are in the file");
  expect(!model.dirty(Side::Symbol) && !f.get<QLabel>("componentTitle")->text().contains("unsaved"),
         "saved is clean");

  Fixture again;
  expect(again.editor.openSymbol(path, "Dual"), "reopen");
  for (const auto *key : {"name", "reference", "value", "footprint", "symbol"})
    expect(again.editor.model().doc().at(key) == model.doc().at(key),
           std::string("reopened document differs in ") + key);
}

void savingRules()
{
  Fixture f;
  const auto path = f.path("lib.kicad_sym");
  write(path, library());
  f.editor.openSymbol(path, "Dual");
  // An invalid symbol is refused and the file stays.
  f.get<QTableWidget>("pinTable")->item(0, 0)->setText("");
  expect(!f.editor.saveSymbol(path) && read(path) == library(),
         "invalid symbol leaves the file unchanged");
  auto const *issues = f.get<QListWidget>("issueList");
  expect(issues->count() > 1 && issues->item(0)->text().contains("not saved"), "refusal is listed");
  expect(f.get<QTabWidget>("componentPanels")->currentWidget() == issues, "the list is shown");
  f.trigger("undoEdit");
  f.type("field-description", "mine");

  // Another program adds a symbol: merged without a question.
  QByteArray changed = library();
  QByteArray added(keepMe.data(), static_cast<qsizetype>(keepMe.size()));
  added.replace("Keep_Me", "Added_Later");
  changed.insert(changed.lastIndexOf(')'), "\t" + added + "\n");
  write(path, changed);
  expect(f.editor.saveSymbol(path) && f.questions == 0 && read(path).contains(added),
         "foreign addition survives");

  // Another program changes the same symbol: ask, and keep the file when the answer is no.
  changed = read(path);
  changed.replace("\"Lib:SO_2\"", "\"Lib:OTHER\"");
  write(path, changed);
  f.type("field-description", "mine again");
  expect(!f.editor.saveSymbol(path) && f.questions == 1 && read(path) == changed,
         "foreign change is not overwritten");
  expect(f.editor.model().dirty(Side::Symbol), "a declined save stays dirty");
  f.answer = true;
  expect(f.editor.saveSymbol(path) && f.questions == 2 && read(path).contains("mine again"),
         "replace after consent");

  // A name that belongs to another symbol of the library.
  f.answer = false;
  const auto now = read(path);
  f.type("field-name", "Keep_Me");
  expect(!f.editor.saveSymbol(path) && f.questions == 3 && read(path) == now,
         "no silent replacement of a namesake");

  // Unreadable and broken files are reported.
  expect(
    !f.editor.openSymbol(f.path("missing.kicad_sym")) && issues->item(0)->text().contains("missing"),
    "missing file");
  write(f.path("broken.kicad_sym"), "(kicad_symbol_lib (symbol \"A\"");
  const Json doc = f.editor.model().doc();
  expect(!f.editor.openSymbol(f.path("broken.kicad_sym"), "A") && f.editor.model().doc() == doc,
         "broken file changes nothing");
  expect(!f.editor.saveSymbol(f.path("broken.kicad_sym")) &&
           read(f.path("broken.kicad_sym")) == "(kicad_symbol_lib (symbol \"A\"",
         "a broken library is not overwritten");
}

void footprintFilesAndKeepRule()
{
  Fixture f;
  const auto lib = f.path("lib.kicad_sym"), matching = f.path("SO_2.kicad_mod"),
             other = f.path("QFN.kicad_mod");
  write(lib, library());
  write(matching, footprint("SO_2"));
  write(other, footprint("QFN"));
  f.editor.openSymbol(lib, "Dual");
  expect(f.editor.openFootprint(matching) && f.editor.model().doc().at("name") == "Dual",
         "a footprint the symbol names keeps the symbol");
  expect(f.message().contains("Kept the symbol"), "the kept side is announced");
  expect(f.get<QLabel>("keepRule")->text().contains("Footprint field"), "the rule is visible");
  expect(f.editor.openSymbol(lib, "Dual") && f.land().at("pads").size() == 2,
         "the same rule keeps the footprint");

  f.editor.showSide(Side::Footprint);
  f.get<QTableWidget>("padTable")->item(0, 3)->setText("-1.25");
  expect(f.editor.model().dirty(Side::Footprint) && !f.editor.model().dirty(Side::Symbol),
         "sides are dirty apart");
  // Opening a symbol that does not belong would drop the edited footprint.
  expect(!f.editor.openSymbol(lib, "Keep_Me") && f.questions == 1 &&
           f.editor.model().doc().at("name") == "Dual",
         "unsaved footprint is not dropped without consent");
  expect(f.lastQuestion.contains("footprint"), "the question names the unsaved side");

  expect(f.editor.saveFootprint(matching), "save footprint: " + f.message().toStdString());
  const auto saved = read(matching);
  for (const auto *kept : {"(solder_mask_margin 0.07)", "(uuid \"c1\")", "(model \"a.step\""})
    expect(saved.contains(kept), std::string("footprint lost ") + kept);
  expect(near(component::parseFootprint(saved.toStdString()).at("pads")[0].at("x"), -1.25),
         "moved pad is in the file");

  // A duplicate must not repeat the identity of its source.
  f.get<QTableWidget>("padTable")->selectRow(0);
  f.trigger("duplicateItems");
  const auto copy = f.land().at("pads").back().at("extra").dump();
  expect(copy.find("solder_mask_margin") != std::string::npos && copy.find("uuid") == std::string::npos,
         "a copy keeps its extra data but not the uuid");
  f.trigger("undoEdit");

  write(matching, footprint("SO_2"));
  f.get<QTableWidget>("padTable")->item(0, 3)->setText("-1.5");
  expect(!f.editor.saveFootprint(matching) && f.questions == 2 && read(matching) == footprint("SO_2"),
         "footprint changed by another program is not overwritten");
  f.get<QTableWidget>("padTable")->item(0, 6)->setText("0");
  f.answer = true;
  const int asked = f.questions;
  expect(
    !f.editor.saveFootprint(matching) && f.questions == asked && read(matching) == footprint("SO_2"),
    "invalid footprint leaves the file unchanged");
  expect(f.editor.openFootprint(other) && f.editor.model().doc().at("name") == "QFN" &&
           f.symbol().at("pins").empty(),
         "a foreign footprint starts a blank symbol");
  f.get<QTableWidget>("padTable")->item(0, 3)->setText("-2");
  expect(f.editor.saveFootprint(other),
         "a footprint without symbol pins can be saved: " + f.message().toStdString());
}

void discardAndClose()
{
  Fixture f;
  f.editor.newComponent("resistor");
  f.type("field-value", "1k");
  const Json doc = f.editor.model().doc();
  expect(!f.editor.newComponent("header") && f.questions == 1 && f.editor.model().doc() == doc,
         "New asks before discarding");
  expect(!f.editor.close() && f.editor.isVisible() && f.questions == 2, "closing the window asks");
  f.answer = true;
  expect(f.editor.newComponent("header") && f.questions == 3, "New after consent");
  expect(f.editor.close() && f.questions == 3, "a clean editor closes without a question");
}

// OpenSCAD shows the workbench in a floating dock and deletes it with the main window.
void closeMainWindow()
{
  QMainWindow window;
  auto *dock = new QDockWidget(&window);
  auto *editor = new ComponentEditor(std::filesystem::path("."));
  int questions = 0;
  bool answer = false;
  editor->confirm = [&](const QString&, const QString&) {
    ++questions;
    return answer;
  };
  dock->setWidget(editor);
  window.addDockWidget(Qt::RightDockWidgetArea, dock);
  window.show();
  dock->setFloating(true);
  dock->show();
  editor->newComponent("resistor");
  editor->model().edit([](Json& doc) { doc["value"] = "1k"; });
  expect(dock->close() && questions == 0 && editor->model().doc().at("value") == "1k",
         "closing the dock only hides the editor");
  expect(!window.close() && window.isVisible() && questions == 1, "main window asks for a hidden dock");
  dock->show();
  expect(!window.close() && window.isVisible() && questions == 2,
         "main window asks for a floating dock");
  answer = true;
  expect(window.close() && questions == 3, "main window closes after consent");
}

// A broken file or a typing error must not freeze the grid.
void hugeCoordinate()
{
  Fixture f;
  f.editor.newComponent("resistor");
  for (const double x : {1e20, 1e300}) {
    f.editor.model().edit([&](Json& doc) { doc["symbol"]["pins"][0]["x"] = x; });
    f.editor.canvas(Side::Symbol)->zoomToFit();
    expect(!f.editor.canvas(Side::Symbol)->grab().isNull(), "huge coordinate is drawn");
  }
}

// KiCad uses a negative line width for "no outline" and text size 0 for "no text".
void invisibleParts()
{
  Fixture f;
  f.editor.newComponent("header");
  auto& model = f.editor.model();
  auto *canvas = f.editor.canvas(Side::Symbol);
  const auto picture = [&] { return canvas->grab().toImage(); };
  const auto add = [&](double stroke) {
    model.edit([&](Json& doc) {
      Json shape = doc.at("symbol").at("graphics")[0];
      shape.update({{"x1", 5.08}, {"x2", 7.62}, {"strokeWidth", stroke}, {"fill", "none"}});
      doc["symbol"]["graphics"].push_back(shape);
    });
  };
  const auto before = picture();
  add(-0.000001);
  expect(picture() == before, "a negative line width draws nothing");
  model.select(Side::Symbol, {{.list = List::Graphics, .index = 1}});
  expect(picture() != before, "a selected shape without a line can be seen");
  model.undo();
  add(0);
  expect(picture() != before, "line width 0 is the default line");
  model.undo();
  const auto numbers = [&](double size) {
    model.edit([&](Json& doc) {
      for (auto& pin : doc["symbol"]["pins"]) pin["numberSize"] = size;
    });
    return picture();
  };
  const auto none = numbers(0);
  expect(none != before, "pin number size 0 hides the number");
  model.edit([](Json& doc) { doc["symbol"]["hidePinNumbers"] = true; });
  expect(picture() == none, "size 0 looks like hidden pin numbers");
}

// Destroying the editor while a field has focus and unconfirmed, even unusable text must not crash.
void destroyWhileTyping()
{
  for (const auto *name : {"field-symbol-pinNameOffset", "field-value"}) {
    Fixture f;
    f.get<QTabWidget>("componentPanels")->setCurrentIndex(1);
    auto *edit = f.get<QLineEdit>(name);
    edit->setFocus();
    QTest::keyClicks(edit, "x");
    expect(edit->hasFocus() && edit->isModified(), "field is being edited");
  }
}

void smallWindow()
{
  Fixture f;
  f.editor.newComponent("resistor");
  f.editor.resize(640, 420);
  QCoreApplication::processEvents();
  expect(f.editor.size() == QSize(640, 420), "editor fits 640x420");
  auto const *canvas = f.editor.canvas(Side::Symbol);
  expect(canvas->width() >= 250 && canvas->height() >= 220, "the drawing stays usable when small");
  for (const auto *name : {"newMenu", "openMenu", "saveMenu"}) {
    auto const *button = f.get<QToolButton>(name);
    expect(button->isVisible() && button->focusPolicy() != Qt::NoFocus,
           std::string(name) + " is reachable");
  }
  for (const auto *widget : f.editor.findChildren<QWidget *>())
    if (!widget->styleSheet().isEmpty()) expect(false, "style sheets are not allowed");
}

// The demo project is the routed divider: vin, mid and 0.
void placeInProject()
{
  QTemporaryDir const folder;
  const std::filesystem::path root = folder.path().toStdU16String();
  const auto read = [&] { return scadagent::live::execute(root, {{"action", "read"}}); };
  const auto before = read();
  auto part =
    component::execute({{"action", "template"}, {"kind", "header"}, {"name", "Probe"}}).at("component");
  const auto pins = part.at("symbol").at("pins").size();
  expect(pins >= 2, "the header template has pins");
  PlaceDialog dialog(root, part);
  const auto net = [&](int row) {
    return dialog.findChild<QComboBox *>("placeNet" + QString::number(row));
  };
  const auto *message = dialog.findChild<QLabel *>("placeMessage");
  expect(net(0)->findText("vin") >= 0 && net(0)->findText("mid") >= 0, "existing nets are offered");

  // Open pins keep the project unchanged.
  expect(!dialog.place() && message->text().startsWith("Not placed"), "an unconnected pin is refused");
  expect(message->text().contains("unconnected pin"), "the finding names the problem");
  expect(read().at("revision") == before.at("revision"), "a refused part changes nothing");

  for (int row = 0; std::cmp_less(row, pins); ++row) net(row)->setCurrentText("(no connect)");
  net(0)->setCurrentText("mid");
  dialog.findChild<QLineEdit *>("placeName")->setText("J9");
  dialog.findChild<QDoubleSpinBox *>("placeHeight")->setValue(8.5);
  dialog.findChild<QDoubleSpinBox *>("placeX")->setValue(20);
  dialog.findChild<QDoubleSpinBox *>("placeY")->setValue(24);
  expect(dialog.preview(), "preview passes: " + message->text().toStdString());
  expect(read().at("revision") == before.at("revision"), "preview changes nothing");
  QTest::mouseClick(dialog.findChild<QPushButton *>("placeApply"), Qt::LeftButton);
  expect(dialog.result() == QDialog::Accepted, "Place closes the dialog");
  const auto after = read();
  expect(after.at("valid") == true && after.at("revision") == 1, "the part is one revision");
  expect(after.at("design").at("library")[0].at("component") == part, "the project holds the component");
  expect(after.at("design").at("library")[0].at("height") == 8.5, "the height is stored");
  expect(after.at("design").at("board").at("traces").size() >
           before.at("design").at("board").at("traces").size(),
         "the new pad is routed");

  // The project panel draws the part, edits its text value and undoes it as one step.
  Panel panel(root);
  const auto shows = [&](const char *text) {
    const auto views = panel.findChildren<QGraphicsView *>();
    return std::ranges::count_if(views, [&](const QGraphicsView *view) {
      return view->scene() &&
             std::ranges::any_of(view->scene()->items(), [&](const QGraphicsItem *item) {
               const auto *label = dynamic_cast<const QGraphicsSimpleTextItem *>(item);
               return label && label->text() == text;
             });
    });
  };
  expect(shows("J9") >= 2, "schematic and board show the part");
  auto *selector = panel.findChild<QComboBox *>("componentSelector");
  selector->setCurrentIndex(selector->findText("J9", Qt::MatchStartsWith));
  auto *value = panel.findChild<QLineEdit *>("componentValue");
  expect(value->text() == QString::fromStdString(part.at("value").get<std::string>()),
         "the value comes from the component");
  value->setText("Header A");
  panel.findChild<QPushButton *>("previewButton")->click();
  panel.findChild<QPushButton *>("applyButton")->click();
  expect(read().at("design").at("parts").back().value("value", "") == "Header A",
         "text values are editable");
  for (int i = 0; i < 2; ++i) panel.findChild<QPushButton *>("undoButton")->click();
  expect(read().at("design") == before.at("design"), "undo removes the part");
}

// Side, free angle, overhang and simulation model of the dialog. Only the request is checked here: the
// core side of these fields has its own tests.
void placeOptions()
{
  QTemporaryDir const folder;
  const std::filesystem::path root = folder.path().toStdU16String();
  auto part =
    component::execute({{"action", "template"}, {"kind", "header"}, {"name", "Probe"}}).at("component");
  PlaceDialog dialog(root, part);
  const auto combo = [&](const char *name) { return dialog.findChild<QComboBox *>(name); };
  const auto box = [&](const char *name) { return dialog.findChild<QCheckBox *>(name); };
  auto *rotation = dialog.findChild<QDoubleSpinBox *>("placeRotation");
  auto *model = dialog.findChild<QGroupBox *>("placeModel");
  auto *spice = dialog.findChild<QPlainTextEdit *>("placeSpice");
  const auto *subcircuit = dialog.findChild<QLineEdit *>("placeSpiceName");
  const auto *message = dialog.findChild<QLabel *>("placeMessage");
  for (int row = 0; row < 2; ++row)
    combo(("placeNet" + std::to_string(row)).c_str())->setCurrentText("(no connect)");

  auto request = dialog.request();
  expect(!request.contains("model") && !request.contains("mesh") && !request.contains("height"),
         "nothing is sent that was not chosen");
  expect(!request.at("placement").contains("side") && !request.at("placement").contains("overhang"),
         "a top placement inside the board needs no new field");
  expect(request.at("placement").at("rotation").is_number_integer(), "whole angles stay integers");

  rotation->setValue(270);
  rotation->stepUp();
  expect(rotation->value() == 0, "the arrows turn by quarters and go round");
  rotation->stepDown();
  expect(rotation->value() == 270, "also downwards");
  rotation->setValue(45.5);
  combo("placeSide")->setCurrentIndex(1);
  box("placeOverhang")->setChecked(true);
  request = dialog.request();
  expect(near(request.at("placement").at("rotation"), 45.5), "any angle");
  expect(
    request.at("placement").at("side") == "bottom" && request.at("placement").at("overhang") == true,
    "side and overhang are sent");

  combo("placeNet0")->setCurrentText("+5V");
  expect(!dialog.preview() && message->text().contains("letters, digits"),
         "a name the project cannot hold says what it may hold");
  combo("placeNet0")->setCurrentText("(no connect)");

  model->setChecked(true);
  expect(!box("placeExclude")->isEnabled() && !box("placeExclude")->isChecked(),
         "a part with a model is simulated");
  expect(!dialog.preview() && message->text().contains("SPICE model"), "an empty model is refused");
  const QString text = "* divider\n.SUBCKT DIV a\n+ b PARAMS: r=1\n.ENDS\n";
  spice->setPlainText(text);
  expect(subcircuit->text() == "DIV" && combo("placePort0")->currentText() == "a" &&
           combo("placePort1")->currentText() == "b",
         "name and ports are filled in from the subcircuit");
  request = dialog.request();
  expect(request.at("model") ==
           Json{{"spice", text.toStdString()}, {"name", "DIV"}, {"pins", {{"1", "a"}, {"2", "b"}}}},
         "the model is sent with the shown mapping");
  expect(request.at("part").at("excludeFromSim") == false, "and the part is not excluded");
  combo("placePort0")->setCurrentText("b");
  spice->setPlainText(".SUBCKT OTHER x y\n.ENDS\n");
  expect(combo("placePort0")->currentText() == "b" && combo("placePort1")->currentText() == "y" &&
           subcircuit->text() == "OTHER",
         "a typed port stays, the others follow the text");
  model->setChecked(false);
  request = dialog.request();
  expect(!request.contains("model") && request.at("part").at("excludeFromSim") == true,
         "without a model the part is left out again");

  auto reversed = part;
  std::ranges::reverse(reversed["symbol"]["pins"].get_ref<Json::array_t&>());
  const PlaceDialog ordered(root, reversed);
  ordered.findChild<QGroupBox *>("placeModel")->setChecked(true);
  ordered.findChild<QPlainTextEdit *>("placeSpice")->setPlainText(".SUBCKT DIV x y\n.ENDS\n");
  expect(ordered.findChild<QComboBox *>("placePort0")->currentText() == "y" &&
           ordered.request().at("model").at("pins") == Json{{"1", "x"}, {"2", "y"}},
         "ports go to the pins by number, whatever order the symbol lists them in");

  // KiCad's Sim.* fields are the core's business as long as the user leaves them alone.
  part["symbol"]["properties"].push_back({{"key", "Sim.Pins"},
                                          {"value", "1=y 2=x"},
                                          {"x", 0},
                                          {"y", 0},
                                          {"rotation", 0},
                                          {"size", 1.27},
                                          {"hidden", true},
                                          {"extra", Json::array()}});
  const PlaceDialog fields(root, part);
  fields.findChild<QGroupBox *>("placeModel")->setChecked(true);
  fields.findChild<QPlainTextEdit *>("placeSpice")->setPlainText(".SUBCKT DIV x y\n.ENDS\n");
  expect(fields.findChild<QComboBox *>("placePort0")->currentText() == "y", "Sim.Pins is shown");
  expect(fields.request().at("model").size() == 1, "and only the text is sent");
  fields.findChild<QComboBox *>("placePort0")->setCurrentText("x");
  expect(fields.request().at("model").at("pins").at("1") == "x", "a changed mapping is sent");

  // The 3D body needs the component action "body". Builds without it say so.
  auto const *body = dialog.findChild<QLineEdit *>("placeBody");
  expect(body->isEnabled(), "a 3D body can be chosen");
  expect(!dialog.setBody(root / "missing.stl") && !message->text().isEmpty(),
         "a body that cannot be read is reported");
  expect(!dialog.request().contains("mesh"), "and not sent");

  // Small screens scroll the fields, the buttons stay.
  expect(dialog.minimumSizeHint().height() <= 400 && dialog.height() <= 680,
         "the dialog fits 720 lines");
}

// The board view with copper and placements that no older footprint produces.
void boardPainting()
{
  const auto board = Json::parse(R"({"width":30,"height":20,
    "placements":[{"name":"J1","footprint":"X","x":10,"y":10,"rotation":30,"side":"bottom",
                   "land":{"body":{"x":2,"y":0,"width":4,"height":2}}}],
    "pads":[
      {"name":"J1.1","net":"a","x":5,"y":5,"diameter":5,
       "outline":{"shapes":[{"points":[[0,0],[2,0]],"radius":0.5}]}},
      {"name":"J1.2","net":"b","x":15,"y":5,"diameter":2,"drill":0.8,
       "oblong":{"length":1.6,"rotation":90}},
      {"name":"J1.3","net":"c","x":20,"y":5,"diameter":1,"layer":2}],
    "drills":[{"name":"J1.hole1","x":25,"y":15,"diameter":1,"oblong":{"length":3,"rotation":0}}]})");
  QGraphicsScene scene;
  paintBoard(scene, board);
  // Board millimetres to the scene, as the view maps them.
  const auto at = [](double x, double y) { return QPointF(30 + x * 12, 78 + (20 - y) * 12); };
  const auto find = [&](double z, double x, double y) -> const QGraphicsPathItem * {
    for (const auto *item : scene.items()) {
      const auto *path = dynamic_cast<const QGraphicsPathItem *>(item);
      if (path && path->zValue() == z && path->path().contains(at(x, y))) return path;
    }
    return nullptr;
  };
  expect(find(6, 7.4, 5) && find(6, 6, 5.4), "the copper of a shape reaches beyond the position");
  expect(!find(6, 4.4, 5) && !find(6, 4.6, 5.4), "with round ends");
  expect(find(7, 15, 5.7) && !find(7, 15.7, 5), "a slot in a pad is upright");
  expect(find(7, 26.4, 15) && !find(7, 25, 15.7), "an unplated slot lies flat");
  const auto *under = find(5.5, 20, 5);
  expect(under && under->pen().style() == Qt::DashLine && !find(6, 20, 5),
         "a bottom pad is drawn apart from the top ones");
  // Mirrored, then turned by 30 degrees: the centre moves left and down, the long side rises.
  expect(find(2, 8.268, 9) && !find(2, 11.73, 11), "the body is mirrored on the bottom");
  expect(find(2, 9.427, 10.593) && !find(2, 9.427, 7.407), "and turned counterclockwise");
  const auto labelled = [&](const QString& text) {
    return std::ranges::any_of(scene.items(), [&](const QGraphicsItem *item) {
      const auto *label = dynamic_cast<const QGraphicsSimpleTextItem *>(item);
      return label && label->text().contains(text);
    });
  };
  expect(labelled("J1 (bottom)") && labelled("bottom side"), "the bottom part is marked");
}

// The smallest closed body.
constexpr auto tetrahedron =
  "solid a\n"
  "facet normal 0 0 -1\nouter loop\nvertex 0 0 0\nvertex 0 1 0\nvertex 1 0 0\nendloop\nendfacet\n"
  "facet normal 0 -1 0\nouter loop\nvertex 0 0 0\nvertex 1 0 0\nvertex 0 0 1\nendloop\nendfacet\n"
  "facet normal 1 1 1\nouter loop\nvertex 1 0 0\nvertex 0 1 0\nvertex 0 0 1\nendloop\nendfacet\n"
  "facet normal -1 0 0\nouter loop\nvertex 0 0 0\nvertex 0 0 1\nvertex 0 1 0\nendloop\nendfacet\n"
  "endsolid a\n";

// A STEP file with one tilted face, which closes no volume.
constexpr auto openShell = R"step(ISO-10303-21;
HEADER;
FILE_DESCRIPTION((''),'2;1');
FILE_NAME('open.step','',(''),(''),'','','');
FILE_SCHEMA(('AUTOMOTIVE_DESIGN { 1 0 10303 214 1 1 1 1 }'));
ENDSEC;
DATA;
#1=CARTESIAN_POINT('',(0.,0.,0.));
#2=CARTESIAN_POINT('',(4.,0.,0.));
#3=CARTESIAN_POINT('',(4.,2.,1.));
#4=CARTESIAN_POINT('',(0.,2.,1.));
#5=VERTEX_POINT('',#1);
#6=VERTEX_POINT('',#2);
#7=VERTEX_POINT('',#3);
#8=VERTEX_POINT('',#4);
#9=DIRECTION('',(1.,0.,0.));
#10=DIRECTION('',(0.,0.894427190999916,0.447213595499958));
#11=DIRECTION('',(-1.,0.,0.));
#12=DIRECTION('',(0.,-0.894427190999916,-0.447213595499958));
#13=VECTOR('',#9,1.);
#14=VECTOR('',#10,1.);
#15=VECTOR('',#11,1.);
#16=VECTOR('',#12,1.);
#17=LINE('',#1,#13);
#18=LINE('',#2,#14);
#19=LINE('',#3,#15);
#20=LINE('',#4,#16);
#21=EDGE_CURVE('',#5,#6,#17,.T.);
#22=EDGE_CURVE('',#6,#7,#18,.T.);
#23=EDGE_CURVE('',#7,#8,#19,.T.);
#24=EDGE_CURVE('',#8,#5,#20,.T.);
#25=ORIENTED_EDGE('',*,*,#21,.T.);
#26=ORIENTED_EDGE('',*,*,#22,.T.);
#27=ORIENTED_EDGE('',*,*,#23,.T.);
#28=ORIENTED_EDGE('',*,*,#24,.T.);
#29=EDGE_LOOP('',(#25,#26,#27,#28));
#30=FACE_OUTER_BOUND('',#29,.T.);
#31=DIRECTION('',(0.,-0.447213595499958,0.894427190999916));
#32=AXIS2_PLACEMENT_3D('',#1,#31,#9);
#33=PLANE('',#32);
#34=ADVANCED_FACE('',(#30),#33,.T.);
#35=OPEN_SHELL('',(#34));
#36=SHELL_BASED_SURFACE_MODEL('',(#35));
#37=(LENGTH_UNIT()NAMED_UNIT(*)SI_UNIT(.MILLI.,.METRE.));
#38=(NAMED_UNIT(*)PLANE_ANGLE_UNIT()SI_UNIT($,.RADIAN.));
#39=(NAMED_UNIT(*)SI_UNIT($,.STERADIAN.)SOLID_ANGLE_UNIT());
#40=UNCERTAINTY_MEASURE_WITH_UNIT(LENGTH_MEASURE(1.E-07),#37,'distance_accuracy_value','');
#41=(GEOMETRIC_REPRESENTATION_CONTEXT(3)GLOBAL_UNCERTAINTY_ASSIGNED_CONTEXT((#40))
GLOBAL_UNIT_ASSIGNED_CONTEXT((#37,#38,#39))REPRESENTATION_CONTEXT('',''));
#42=MANIFOLD_SURFACE_SHAPE_REPRESENTATION('',(#36),#41);
#43=APPLICATION_CONTEXT('automotive design');
#44=PRODUCT_CONTEXT('',#43,'mechanical');
#45=PRODUCT('face','face','',(#44));
#46=PRODUCT_DEFINITION_FORMATION('','',#45);
#47=PRODUCT_DEFINITION_CONTEXT('part definition',#43,'design');
#48=PRODUCT_DEFINITION('design','',#46,#47);
#49=PRODUCT_DEFINITION_SHAPE('','',#48);
#50=SHAPE_DEFINITION_REPRESENTATION(#49,#42);
ENDSEC;
END-ISO-10303-21;
)step";

// Side, angle, overhang, simulation model and body through the dialog into a saved project.
void placeNewFields()
{
  QTemporaryDir const folder;
  const std::filesystem::path root = folder.path().toStdU16String();
  const auto read = [&] { return scadagent::live::execute(root, {{"action", "read"}}); };
  const Json layers{{"collection", "board"}, {"id", "outline"}, {"after", {{"layers", 2}}}};
  scadagent::live::execute(
    root, {{"action", "apply"}, {"expectedRevision", read().at("revision")}, {"changes", {layers}}});
  auto part =
    component::execute({{"action", "template"}, {"kind", "header"}, {"name", "Probe"}}).at("component");
  // The footprint says how its model sits: a quarter turn and 5 mm up.
  part["land"]["extra"].push_back(
    "(model \"${KICAD9_3DMODEL_DIR}/a.3dshapes/body.step\" (offset (xyz 0 0 5)) (scale (xyz 1 1 1)) "
    "(rotate (xyz 0 0 90)))");
  const auto model = root / "body.stl";
  write(QString::fromStdU16String(model.u16string()), tetrahedron);
  PlaceDialog dialog(root, part);
  const auto combo = [&](const char *name) { return dialog.findChild<QComboBox *>(name); };
  const auto *message = dialog.findChild<QLabel *>("placeMessage");
  combo("placeNet0")->setCurrentText("mid");
  combo("placeNet1")->setCurrentText("0");
  dialog.findChild<QDoubleSpinBox *>("placeX")->setValue(26);
  dialog.findChild<QDoubleSpinBox *>("placeY")->setValue(22);
  dialog.findChild<QDoubleSpinBox *>("placeRotation")->setValue(30);
  combo("placeSide")->setCurrentIndex(1);
  dialog.findChild<QCheckBox *>("placeOverhang")->setChecked(true);
  dialog.findChild<QCheckBox *>("placeRoute")->setChecked(true);
  dialog.findChild<QGroupBox *>("placeModel")->setChecked(true);
  dialog.findChild<QPlainTextEdit *>("placeSpice")
    ->setPlainText(".SUBCKT LOAD p n\nR1 p n 1000\n.ENDS\n");
  // The message is read after the call, so the two stay in separate statements.
  const bool read3d = dialog.setBody(model);
  expect(read3d, "the body is read: " + message->text().toStdString());
  const bool placed = dialog.place();
  expect(placed, "the part is placed: " + message->text().toStdString());
  const auto after = read();
  const auto& placement = after.at("design").at("board").at("placements").back();
  expect(placement.value("side", "") == "bottom" && placement.value("rotation", 0.0) == 30 &&
           placement.value("overhang", false),
         "side, angle and overhang are stored");
  const auto& entry = after.at("design").at("library").back();
  expect(entry.contains("model") && entry.contains("mesh"), "model and body are stored");
  std::array<double, 3> low{1e9, 1e9, 1e9}, high{-1e9, -1e9, -1e9};
  for (const auto& point : entry.value("mesh", Json::object()).value("points", Json::array()))
    for (const std::size_t axis : {0uz, 1uz, 2uz}) {
      low.at(axis) = std::min(low.at(axis), point[axis].get<double>());
      high.at(axis) = std::max(high.at(axis), point[axis].get<double>());
    }
  // KiCad turns a model clockwise for a positive angle, so x points to -y.
  expect(near(low[0], 0) && near(high[0], 1) && near(low[1], -1) && near(high[1], 0) &&
           near(low[2], 5) && near(high[2], 6),
         "the stored body is placed as the footprint's model line says");
  const Panel panel(root);
  expect(std::ranges::any_of(
           panel.findChildren<QGraphicsView *>(),
           [](const QGraphicsView *view) {
             return std::ranges::any_of(view->scene()->items(), [](const QGraphicsItem *item) {
               const auto *label = dynamic_cast<const QGraphicsSimpleTextItem *>(item);
               return label && label->text().endsWith("(bottom)");
             });
           }),
         "the board view marks the bottom part");
}

// A body file chosen by the user may have any name and sit in any folder.
void bodyFiles()
{
  QTemporaryDir const folder;
  const std::filesystem::path root = folder.path().toStdU16String();
  const auto part =
    component::execute({{"action", "template"}, {"kind", "header"}, {"name", "Probe"}}).at("component");
  PlaceDialog dialog(root, part);
  const auto *message = dialog.findChild<QLabel *>("placeMessage");
  const auto *warnings = dialog.findChild<QLabel *>("placeBodyWarnings");
  const auto said = [&] { return message->text().toStdString(); };
  const auto sub = root / u"mod\u00e8le \u96f6\u4ef6 (2)";
  std::filesystem::create_directory(sub);
  const auto put = [&](const char16_t *name, const QByteArray& content) {
    const auto file = sub / name;
    write(QString::fromStdU16String(file.u16string()), content);
    return file;
  };

  bool read = dialog.setBody(put(u"my part (1).stl", tetrahedron));
  expect(read, "any file name is read: " + said());
  read = dialog.setBody(put(u"\u96f6\u4ef6 \u00e9.STL", tetrahedron));
  expect(read, "also one outside ASCII: " + said());
  expect(dialog.request().value("mesh", Json::object()).value("points", Json::array()).size() == 4,
         "the body is sent");
  expect(!warnings->isVisibleTo(&dialog), "a sound body has no warnings");

  read = dialog.setBody(put(u"large.stl", QByteArray(8 * 1024 * 1024 + 1, ' ')));
  expect(!read && message->text().contains("8 MiB"), "a model over the limit is refused: " + said());
  expect(dialog.request().contains("mesh"), "and the body chosen before stays");

  if (!scadagent::eda::mechanical({{"action", "status"}}).at("available").get<bool>()) {
    std::cout << "Importer warnings not checked: built without OpenCASCADE\n";
    return;
  }
  read = dialog.setBody(put(u"open shell.step", openShell));
  expect(read, "a STEP file with an open shell is read: " + said());
  expect(warnings->isVisibleTo(&dialog) && warnings->text().contains("bounding box"),
         "what the importer replaced is shown: " + warnings->text().toStdString());
  expect(!dialog.setBody(root / "missing.step") && warnings->isVisibleTo(&dialog),
         "a failed choice keeps the warnings of the body that stays");
  dialog.findChild<QPushButton *>("placeBodyClear")->click();
  expect(!warnings->isVisibleTo(&dialog) && !dialog.request().contains("mesh"),
         "Clear drops the body and its warnings");
}

void run(const char *name, const std::function<void()>& test)
{
  try {
    test();
  } catch (const std::exception& error) {
    expect(false, std::string(name) + " threw " + error.what());
  }
}
}  // namespace

int main(int argc, char **argv)
{
  QApplication const app(argc, argv);
  run("pin", placePinAndHistory);
  run("shapes", symbolShapes);
  run("pad", placePadAndSelection);
  run("tables", tablesAndForm);
  run("units", unitsAndExtra);
  run("saving", savingRules);
  run("footprint files", footprintFilesAndKeepRule);
  run("discard", discardAndClose);
  run("main window", closeMainWindow);
  run("huge", hugeCoordinate);
  run("invisible", invisibleParts);
  run("destroy", destroyWhileTyping);
  run("small", smallWindow);
  run("place", placeInProject);
  run("place options", placeOptions);
  run("new fields", placeNewFields);
  run("body files", bodyFiles);
  run("board painting", boardPainting);
  if (failures) std::cerr << failures << " expectation(s) failed\n";
  return failures ? 1 : 0;
}
