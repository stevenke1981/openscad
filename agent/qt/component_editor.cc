#include "component_editor.h"
#include <qtypes.h>
#include <qnamespace.h>
#include <qpolygon.h>
#include <qhashfunctions.h>
#include <qfont.h>
#include <qframe.h>
#include <qsizepolicy.h>
#include <qkeysequence.h>
#include <qlist.h>

#include "agent.h"
#include "component/component.h"
#include "component_canvas.h"
#include "component_panels.h"
#include "qt/component_model.h"

#include <QAction>
#include <QActionGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QIcon>
#include <QKeyEvent>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPixmap>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollArea>
#include <QSignalBlocker>
#include <QSplitter>
#include <QStyle>
#include <QTabWidget>
#include <QToolBar>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <array>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <functional>
#include <utility>
#include <vector>

namespace scadagent::qt {
namespace {

constexpr auto keepRule =
  "Opening one side keeps the other side only when both belong together: the symbol's Footprint field "
  "(or its name while that field is empty) must match the footprint name. Otherwise the other side "
  "starts blank.";

struct ToolInfo {
  Tool tool;
  const char *name;
  const char *label;
  const char *key;
};
constexpr std::array symbolTools = {
  ToolInfo{.tool = Tool::Select, .name = "select", .label = "Select and move", .key = "S"},
  ToolInfo{.tool = Tool::Pin, .name = "pin", .label = "Pin", .key = "P"},
  ToolInfo{.tool = Tool::Rectangle, .name = "rectangle", .label = "Rectangle", .key = "B"},
  ToolInfo{.tool = Tool::Circle, .name = "circle", .label = "Circle: centre, then edge", .key = "C"},
  ToolInfo{
    .tool = Tool::Arc, .name = "arc", .label = "Arc: start, end, then a point between", .key = "A"},
  ToolInfo{.tool = Tool::Poly,
           .name = "polyline",
           .label = "Polyline: double-click or Enter ends it",
           .key = "L"},
  ToolInfo{.tool = Tool::Text, .name = "text", .label = "Text", .key = "T"},
};
constexpr std::array footprintTools = {
  ToolInfo{.tool = Tool::Select, .name = "select", .label = "Select and move", .key = "S"},
  ToolInfo{.tool = Tool::Pad, .name = "pad", .label = "Pad", .key = "P"},
  ToolInfo{.tool = Tool::Line, .name = "line", .label = "Line", .key = "L"},
  ToolInfo{.tool = Tool::Rectangle, .name = "rectangle", .label = "Rectangle", .key = "B"},
  ToolInfo{.tool = Tool::Circle, .name = "circle", .label = "Circle: centre, then edge", .key = "C"},
  ToolInfo{
    .tool = Tool::Arc, .name = "arc", .label = "Arc: start, end, then a point between", .key = "A"},
  ToolInfo{.tool = Tool::Poly,
           .name = "polygon",
           .label = "Polygon: double-click, Enter or the first point ends it",
           .key = "G"},
  ToolInfo{.tool = Tool::Text, .name = "text", .label = "Text", .key = "T"},
};

QIcon toolIcon(Tool tool, const QColor& ink, qreal ratio)
{
  QPixmap pixmap(QSize(22, 22) * ratio);
  pixmap.setDevicePixelRatio(ratio);
  pixmap.fill(Qt::transparent);
  QPainter p(&pixmap);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(ink, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  switch (tool) {
  case Tool::Select:
    p.setBrush(ink);
    p.drawPolygon(QPolygonF({{6, 3}, {6, 17}, {9.6, 13.8}, {12, 19}, {14, 18}, {11.7, 13}, {16, 13}}));
    break;
  case Tool::Pin:
    p.drawEllipse(QPointF(5, 11), 2.4, 2.4);
    p.drawLine(QPointF(7.4, 11), QPointF(15, 11));
    p.drawLine(QPointF(15, 4), QPointF(15, 18));
    break;
  case Tool::Pad:
    p.setBrush(ink);
    p.drawRoundedRect(QRectF(3, 6, 6, 10), 1.5, 1.5);
    p.drawRoundedRect(QRectF(13, 6, 6, 10), 1.5, 1.5);
    break;
  case Tool::Line:      p.drawLine(QPointF(4, 18), QPointF(18, 4)); break;
  case Tool::Rectangle: p.drawRect(QRectF(3.5, 5.5, 15, 11)); break;
  case Tool::Circle:    p.drawEllipse(QPointF(11, 11), 7.5, 7.5); break;
  case Tool::Arc:       p.drawArc(QRectF(3, 5, 16, 20), 15 * 16, 150 * 16); break;
  case Tool::Poly:      p.drawPolyline(QPolygonF({{3.5, 17.5}, {7, 6}, {13, 13}, {18.5, 4.5}})); break;
  case Tool::Text:
    p.drawLine(QPointF(4.5, 5), QPointF(17.5, 5));
    p.drawLine(QPointF(11, 5), QPointF(11, 18));
    break;
  }
  return {pixmap};
}

std::size_t keptEntries(const Json& part)
{
  std::size_t count = part.value("extra", Json::array()).size();
  for (const auto *list : {"pins", "pads", "graphics", "properties"})
    for (const auto& item : part.value(list, Json::array()))
      count += item.value("extra", Json::array()).size();
  return count;
}

// Violations name the item as "symbol.pins[3]" or deeper, e.g. "symbol.pins[3].x".
QString issueTarget(const Json& violation)
{
  static const QRegularExpression expression(
    R"(^(symbol|land)\.(pins|pads|graphics|properties)\[(\d+)\])");
  const auto match = expression.match(textAt(violation, "item"));
  return match.hasMatch()
           ? QString("/%1/%2/%3").arg(match.captured(1), match.captured(2), match.captured(3))
           : QString();
}

QLabel *heading(const QString& text, QWidget *parent)
{
  auto *label = new QLabel(text, parent);
  QFont bold = label->font();
  bold.setBold(true);
  label->setFont(bold);
  label->setContentsMargins(6, 6, 0, 0);
  return label;
}

QScrollArea *scrolled(QWidget *content, QWidget *parent)
{
  auto *area = new QScrollArea(parent);
  area->setWidgetResizable(true);
  area->setFrameShape(QFrame::NoFrame);
  area->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
  area->setWidget(content);
  return area;
}

void focusable(QToolBar const *bar)
{
  // Qt gives tool bar buttons no focus. They must be reachable with Tab here.
  for (auto *button : bar->findChildren<QToolButton *>()) button->setFocusPolicy(Qt::TabFocus);
}

}  // namespace

ComponentEditor::ComponentEditor(const std::filesystem::path& root, QWidget *parent)
  : QWidget(parent), root_(root), folder_(QString::fromStdU16String(root.u16string()))
{
  setObjectName("componentEditor");
  const auto report = [this](const QString& text) { addError(text); };
  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(4, 4, 4, 4);
  outer->setSpacing(3);
  auto *bar = new QToolBar("Component commands", this);
  bar->setObjectName("componentToolbar");
  bar->setToolButtonStyle(Qt::ToolButtonTextOnly);
  buildToolbar(bar);
  outer->addWidget(bar);
  title_ = new QLabel(this);
  title_->setObjectName("componentTitle");
  title_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  title_->setTextFormat(Qt::PlainText);
  title_->setContentsMargins(4, 0, 4, 0);
  outer->addWidget(title_);

  auto *split = new QSplitter(Qt::Horizontal, this);
  split->setObjectName("componentSplitter");
  split->setChildrenCollapsible(false);
  outer->addWidget(split, 1);
  sides_ = new QTabWidget(split);
  sides_->setObjectName("componentPages");
  sides_->addTab(buildPage(Side::Symbol), "Symbol");
  sides_->addTab(buildPage(Side::Footprint), "Footprint");
  split->addWidget(sides_);

  panels_ = new QTabWidget(split);
  panels_->setObjectName("componentPanels");
  panels_->setMinimumWidth(210);
  auto *item = new QWidget(panels_);
  auto *itemLayout = new QVBoxLayout(item);
  itemLayout->setContentsMargins(0, 0, 0, 0);
  selectionLabel_ = new QLabel(item);
  selectionLabel_->setObjectName("selectionSummary");
  selectionLabel_->setWordWrap(true);
  selectionLabel_->setContentsMargins(6, 6, 6, 0);
  itemForm_ = new PropertyForm(model_, report, item);
  itemForm_->setObjectName("itemForm");
  itemLayout->addWidget(selectionLabel_);
  itemLayout->addWidget(itemForm_);
  itemLayout->addStretch(1);
  panels_->addTab(scrolled(item, panels_), "Item");

  auto *fields = new QWidget(panels_);
  auto *fieldLayout = new QVBoxLayout(fields);
  fieldLayout->setContentsMargins(0, 0, 0, 0);
  symbolForm_ = new PropertyForm(model_, report, fields);
  symbolForm_->setObjectName("symbolForm");
  landForm_ = new PropertyForm(model_, report, fields);
  landForm_->setObjectName("footprintForm");
  kept_ = new QLabel(fields);
  kept_->setObjectName("keptData");
  kept_->setWordWrap(true);
  kept_->setContentsMargins(6, 6, 6, 6);
  auto *rule = new QLabel(keepRule, fields);
  rule->setObjectName("keepRule");
  rule->setWordWrap(true);
  rule->setContentsMargins(6, 0, 6, 6);
  fieldLayout->addWidget(heading("Symbol", fields));
  fieldLayout->addWidget(symbolForm_);
  fieldLayout->addWidget(heading("Footprint", fields));
  fieldLayout->addWidget(landForm_);
  fieldLayout->addWidget(kept_);
  fieldLayout->addWidget(rule);
  fieldLayout->addStretch(1);
  panels_->addTab(scrolled(fields, panels_), "Fields");

  tables_ = new QWidget(panels_);
  auto *tableLayout = new QVBoxLayout(tables_);
  tableLayout->setContentsMargins(0, 0, 0, 0);
  for (const auto side : {Side::Symbol, Side::Footprint}) tableLayout->addWidget(buildTable(side));
  panels_->addTab(tables_, "Pins");
  issues_ = new QListWidget(panels_);
  issues_->setObjectName("issueList");
  issues_->setAccessibleName("Errors and check violations");
  issues_->setWordWrap(true);
  panels_->addTab(issues_, "Issues");
  split->addWidget(panels_);
  split->setStretchFactor(0, 1);
  split->setStretchFactor(1, 0);
  split->setSizes({900, 290});

  auto *status = new QHBoxLayout;
  message_ = new QLabel(this);
  message_->setObjectName("componentMessage");
  message_->setTextFormat(Qt::PlainText);
  message_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
  cursor_ = new QLabel("X 0  Y 0 mm", this);
  cursor_->setObjectName("cursorPosition");
  cursor_->setMinimumWidth(fontMetrics().horizontalAdvance("X -000.000  Y -000.000 mm"));
  cursor_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
  status->addWidget(message_, 1);
  status->addWidget(cursor_);
  outer->addLayout(status);

  setQuestions();

  connect(sides_, &QTabWidget::currentChanged, this, [this] {
    flush();
    refresh();
  });
  connect(issues_, &QListWidget::itemActivated, this,
          [this](QListWidgetItem *entry) { showIssue(issues_->row(entry)); });
  connect(issues_, &QListWidget::itemDoubleClicked, this,
          [this](QListWidgetItem *entry) { showIssue(issues_->row(entry)); });
  model_.listeners.emplace_back([this] { refresh(); });
  paintToolIcons();
  model_.load(component::execute({{"action", "template"}, {"kind", "blank"}}).at("component"), true,
              true);
  say("New component. Choose a template under New, or open a KiCad library.");
}

ComponentEditor::~ComponentEditor()
{
  // A focused field reports its text while it is destroyed. That must happen while the model exists
  // and must not reach the other controls.
  model_.listeners.clear();
  issues_ = nullptr;
  sides_->disconnect(this);
  delete sides_->parentWidget();
}

QAction *ComponentEditor::command(const char *name, const QString& text, const QKeySequence& key,
                                  const QString& tip, std::function<void()> run)
{
  auto *action = new QAction(text, this);
  action->setObjectName(name);
  action->setToolTip(
    key.isEmpty() ? tip : QString("%1 (%2)").arg(tip, key.toString(QKeySequence::NativeText)));
  connect(action, &QAction::triggered, this, [this, run = std::move(run)] {
    flush();
    run();
  });
  return action;
}

void ComponentEditor::buildToolbar(QToolBar *bar)
{
  const auto menu = [&](const char *name, const QString& text, const QList<QAction *>& actions) {
    auto *button = new QToolButton(bar);
    button->setObjectName(name);
    button->setText(text);
    button->setPopupMode(QToolButton::InstantPopup);
    auto *list = new QMenu(button);
    list->setToolTipsVisible(true);
    list->addActions(actions);
    button->setMenu(list);
    bar->addWidget(button);
  };
  const auto create = [this](const char *name, const QString& text, const char *kind) {
    return command(name, text, {}, "Start from the " + text.toLower() + " template",
                   [this, kind] { newComponent(kind); });
  };
  menu("newMenu", "New",
       {create("newResistor", "Resistor", "resistor"), create("newHeader", "Header", "header"),
        create("newBlank", "Blank", "blank")});
  menu("openMenu", "Open",
       {command("openSymbol", "Symbol library (.kicad_sym)...", {}, "Open one symbol of a library",
                [this] { askOpenSymbol(); }),
        command("openFootprint", "Footprint (.kicad_mod)...", {}, "Open a footprint",
                [this] { askOpenFootprint(); })});
  menu("saveMenu", "Save",
       {command("saveSymbol", "Save symbol", {}, "Merge the symbol into its library",
                [this] { askSave(Side::Symbol, false); }),
        command("saveSymbolAs", "Save symbol to...", {}, "Merge the symbol into another library",
                [this] { askSave(Side::Symbol, true); }),
        command("saveFootprint", "Save footprint", {}, "Write the footprint file",
                [this] { askSave(Side::Footprint, false); }),
        command("saveFootprintAs", "Save footprint as...", {}, "Write another footprint file",
                [this] { askSave(Side::Footprint, true); })});
  bar->addAction(command("placeComponent", "Place...", {},
                         "Put the component into the project and board", [this] { askPlace(); }));
  bar->addSeparator();
  undo_ =
    command("undoEdit", "Undo", QKeySequence::Undo, "Undo the last change", [this] { model_.undo(); });
  redo_ = command("redoEdit", "Redo", QKeySequence::Redo, "Redo the change", [this] { model_.redo(); });
  bar->addActions({undo_, redo_});
  bar->addSeparator();
  rotate_ = command("rotateItems", "Rotate", QKeySequence("R"), "Rotate by 90 degrees",
                    [this] { rotateSelection(model_, side(), canvas(side())->grid()); });
  duplicate_ = command("duplicateItems", "Duplicate", QKeySequence("Ctrl+D"), "Duplicate the selection",
                       [this] { duplicateSelection(model_, side(), canvas(side())->grid()); });
  delete_ = command("deleteItems", "Delete", QKeySequence::Delete, "Delete the selection", [this] {
    if (!removeSelection(model_, side()))
      say("The standard fields cannot be deleted. Hide them instead.");
  });
  bar->addActions({rotate_, duplicate_, delete_});
  bar->addSeparator();
  bar->addAction(command("zoomFit", "Fit", QKeySequence("Home"), "Fit the drawing in the view",
                         [this] { canvas(side())->zoomToFit(); }));
  focusable(bar);
}

QWidget *ComponentEditor::buildPage(Side side)
{
  const bool symbol = side == Side::Symbol;
  auto& page = this->page(side);
  page.widget = new QWidget(this);
  page.widget->setObjectName(symbol ? "symbolPage" : "footprintPage");
  auto *layout = new QVBoxLayout(page.widget);
  layout->setContentsMargins(3, 3, 3, 3);
  layout->setSpacing(3);
  page.canvas = new ComponentCanvas(model_, side, page.widget);

  auto *options = new QHBoxLayout;
  options->setSpacing(6);
  const auto combo = [&](const char *name, const QString& label) {
    auto *box = new QComboBox(page.widget);
    box->setObjectName(name);
    box->setAccessibleName(label);
    box->setToolTip(label);
    options->addWidget(box);
    return box;
  };
  if (symbol) {
    unit_ = combo("unitSelector", "Unit to edit. Items of unit 0 belong to all units.");
    style_ = combo("styleSelector", "Body style to edit. Items of style 0 belong to all styles.");
    const auto apply = [this] { model_.setView(unit_->currentIndex() + 1, style_->currentIndex() + 1); };
    connect(unit_, &QComboBox::activated, this, apply);
    connect(style_, &QComboBox::activated, this, apply);
    options->addWidget(new QLabel("Grid 1.27 mm", page.widget));
  } else {
    auto *layer = combo("layerSelector", "Active layer for new drawings");
    layer->addItems(footprintLayers());
    layer->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    layer->setMinimumContentsLength(7);
    connect(layer, &QComboBox::currentTextChanged, this,
            [canvas = page.canvas](const QString& name) { canvas->setLayer(name); });
    auto *grid = combo("gridSelector", "Grid");
    for (const double step : {0.1, 0.25, 0.5, 1.27}) grid->addItem(QString("%1 mm").arg(step), step);
    grid->setCurrentIndex(1);
    connect(grid, &QComboBox::currentIndexChanged, this,
            [canvas = page.canvas, grid] { canvas->setGrid(grid->currentData().toDouble()); });
  }
  auto *snap = new QCheckBox("Snap", page.widget);
  snap->setObjectName(symbol ? "symbolSnap" : "footprintSnap");
  snap->setChecked(true);
  connect(snap, &QCheckBox::toggled, this, [canvas = page.canvas](bool on) { canvas->setSnap(on); });
  options->addWidget(snap);
  auto *hidden = new QCheckBox("Hidden", page.widget);
  hidden->setObjectName(symbol ? "symbolShowHidden" : "footprintShowHidden");
  hidden->setToolTip("Show hidden text fields so they can be selected");
  connect(hidden, &QCheckBox::clicked, this, [this](bool on) { model_.setShowHidden(on); });
  options->addWidget(hidden);
  options->addStretch(1);
  layout->addLayout(options);

  auto *row = new QHBoxLayout;
  row->setSpacing(3);
  page.tools = new QToolBar(symbol ? "Symbol tools" : "Footprint tools", page.widget);
  page.tools->setObjectName(symbol ? "symbolTools" : "footprintTools");
  page.tools->setOrientation(Qt::Vertical);
  page.tools->setToolButtonStyle(Qt::ToolButtonIconOnly);
  page.tools->setIconSize({22, 22});
  auto *group = new QActionGroup(page.tools);
  const auto add = [&](const ToolInfo& info) {
    auto *action = new QAction(info.label, group);
    action->setObjectName(QString(symbol ? "symbolTool-" : "footprintTool-") + info.name);
    action->setToolTip(QString("%1 (%2)").arg(info.label, info.key));
    action->setCheckable(true);
    action->setChecked(info.tool == Tool::Select);
    action->setData(static_cast<int>(info.tool));
    connect(action, &QAction::triggered, this, [this, canvas = page.canvas, tool = info.tool] {
      flush();
      canvas->setTool(tool);
      canvas->setFocus();
    });
    page.tools->addAction(action);
  };
  if (symbol) std::ranges::for_each(symbolTools, add);
  else std::ranges::for_each(footprintTools, add);
  focusable(page.tools);
  // Before it is first shown, a vertical tool bar asks for the width of a horizontal one.
  if (const auto *button = page.tools->widgetForAction(page.tools->actions().constFirst()))
    page.tools->setMaximumWidth(button->sizeHint().width() + 10);
  row->addWidget(page.tools);
  row->addWidget(page.canvas, 1);
  layout->addLayout(row, 1);

  page.canvas->toolChanged = [group](Tool tool) {
    for (auto *action : group->actions())
      if (action->data().toInt() == static_cast<int>(tool)) action->setChecked(true);
  };
  page.canvas->cursorMoved = [this](QPointF at) {
    cursor_->setText(QString("X %1  Y %2 mm").arg(at.x(), 0, 'g', 7).arg(at.y(), 0, 'g', 7));
  };
  page.canvas->message = [this](const QString& text) { say(text); };
  page.canvas->textPlaced = [this] {
    panels_->setCurrentIndex(0);
    itemForm_->focusField("text");
  };
  return page.widget;
}

QWidget *ComponentEditor::buildTable(Side side)
{
  const bool symbol = side == Side::Symbol;
  auto& page = this->page(side);
  page.tablePane = new QWidget(tables_);
  auto *layout = new QVBoxLayout(page.tablePane);
  layout->setContentsMargins(3, 3, 3, 3);
  page.table =
    new ItemTable(model_, side, [this](const QString& text) { addError(text); }, page.tablePane);
  auto *buttons = new QHBoxLayout;
  auto *add = new QPushButton(symbol ? "Add pin" : "Add pad", page.tablePane);
  add->setObjectName(symbol ? "addPin" : "addPad");
  auto *remove = new QPushButton("Delete", page.tablePane);
  remove->setObjectName(symbol ? "deletePin" : "deletePad");
  buttons->addWidget(add);
  buttons->addWidget(remove);
  buttons->addStretch(1);
  layout->addWidget(page.table, 1);
  layout->addLayout(buttons);
  connect(add, &QPushButton::clicked, this, [this, side] {
    flush();
    const auto tool = side == Side::Symbol ? Tool::Pin : Tool::Pad;
    const auto list = listFor(tool);
    const auto& items = model_.items(side, list);
    // Continue below the last one.
    QPointF at;
    if (!items.empty())
      at =
        pointAt(items.back(), "x", "y") + (side == Side::Symbol ? QPointF(0, -2.54) : QPointF(0, 2.54));
    Json item = makeItem(model_, side, tool, {at}, 0, {});
    if (!items.empty())
      for (const auto *key : {"type", "shape", "rotation", "length", "width", "height", "drill",
                              "drillHeight", "roundness", "layers"})
        if (items.back().contains(key)) item[key] = items.back().at(key);
    const Ref ref{.list = list, .index = items.size()};
    model_.editAndSelect([&](Json& doc) { doc.at(sideKey(side)).at(listKey(list)).push_back(item); },
                         side, {ref});
  });
  connect(remove, &QPushButton::clicked, this, [this, side] {
    flush();
    removeSelection(model_, side);
  });
  return page.tablePane;
}

void ComponentEditor::paintToolIcons()
{
  const QColor ink = palette().color(QPalette::ButtonText);
  for (auto const& page : pages_)
    if (page.tools)
      for (auto *action : page.tools->actions())
        action->setIcon(toolIcon(static_cast<Tool>(action->data().toInt()), ink, devicePixelRatioF()));
}

Side ComponentEditor::side() const
{
  return sides_->currentIndex() == 0 ? Side::Symbol : Side::Footprint;
}

void ComponentEditor::showSide(Side side)
{
  sides_->setCurrentIndex(side == Side::Symbol ? 0 : 1);
}

void ComponentEditor::say(const QString& text)
{
  message_->setText(text);
  message_->setToolTip(text);
}

void ComponentEditor::addError(const QString& text)
{
  if (!issues_) return;  // being destroyed
  errors_.removeAll(text);
  errors_.prepend(text);
  while (errors_.size() > 20) errors_.removeLast();
  say(text);
  refreshIssues();
  panels_->setCurrentWidget(issues_);
}

void ComponentEditor::flush()
{
  for (auto *form : {itemForm_, symbolForm_, landForm_})
    if (form) form->flush();
  for (auto const& page : pages_)
    if (page.table) page.table->flush();
}

void ComponentEditor::refresh()
{
  if (!issues_) return;
  const auto side = this->side();
  const auto& doc = model_.doc();
  const auto& selection = model_.selection(side);

  // Item form: the fields all selected items share.
  std::vector<Field> fields;
  std::vector<std::string> targets;
  for (const auto ref : selection) {
    auto own = itemFields(side, ref, *model_.find(side, ref));
    if (targets.empty()) {
      fields = std::move(own);
    } else {
      std::erase_if(fields, [&](const Field& field) {
        return std::ranges::none_of(own, [&](const Field& other) {
          return other.key == field.key && other.choices == field.choices;
        });
      });
    }
    targets.push_back(pointer(side, ref));
  }
  // One position or number for several items would stack them.
  if (selection.size() > 1)
    std::erase_if(fields, [](const Field& field) {
      static const QStringList single = {"/number", "/x",  "/y",  "/x1", "/y1", "/x2",
                                         "/y2",     "/xm", "/ym", "/xe", "/ye", "/points"};
      return single.contains(QString::fromStdString(field.key));
    });
  if (selection.empty()) {
    selectionLabel_->setText("Nothing selected. Click an item, or drag a box around several.");
  } else if (selection.size() > 1) {
    selectionLabel_->setText(
      QString("%1 items selected. A change applies to all.").arg(selection.size()));
  } else {
    const auto& item = *model_.find(side, selection.front());
    const auto list = selection.front().list;
    QString what = list == List::Pins         ? "Pin " + textAt(item, "number")
                   : list == List::Pads       ? "Pad " + textAt(item, "number")
                   : list == List::Properties ? "Field " + textAt(item, "key")
                                              : textAt(item, "kind");
    what[0] = what[0].toUpper();
    const auto extra = item.value("extra", Json::array());
    QStringList lines;
    for (const auto& entry : extra) lines << QString::fromStdString(entry.get<std::string>());
    if (!extra.empty()) what += QString("  ·  %1 more entries kept as they are").arg(extra.size());
    selectionLabel_->setText(what);
    selectionLabel_->setToolTip(lines.join('\n').left(2000));
  }
  itemForm_->bind(fields, targets);
  symbolForm_->bind(documentFields(Side::Symbol), {""});
  landForm_->bind(documentFields(Side::Footprint), {""});
  kept_->setText(QString("Kept but not editable here: %1 symbol and %2 footprint entries.")
                   .arg(keptEntries(doc.at("symbol")))
                   .arg(keptEntries(doc.at("land"))));

  for (const auto each : {Side::Symbol, Side::Footprint}) {
    page(each).table->refresh();
    page(each).tablePane->setVisible(each == side);
    page(each).canvas->update();
  }
  panels_->setTabText(2, side == Side::Symbol ? "Pins" : "Pads");
  for (auto *box :
       {findChild<QCheckBox *>("symbolShowHidden"), findChild<QCheckBox *>("footprintShowHidden")})
    if (box) box->setChecked(model_.showHidden());
  refreshUnits();

  undo_->setEnabled(model_.canUndo());
  redo_->setEnabled(model_.canRedo());
  for (auto *action : {rotate_, duplicate_, delete_}) action->setEnabled(!selection.empty());

  const auto origin = [&](Side each, const QString& label) {
    const auto& path = sources_[each == Side::Symbol ? 0 : 1].path;
    return QString("%1%2: %3")
      .arg(label, model_.dirty(each) ? "*" : "",
           path.isEmpty() ? QString("no file") : QFileInfo(path).fileName());
  };
  const bool dirty = model_.dirty(Side::Symbol) || model_.dirty(Side::Footprint);
  title_->setText(QString("%1%2  ·  %3  ·  %4")
                    .arg(textAt(doc, "name"), dirty ? " (unsaved changes)" : "",
                         origin(Side::Symbol, "symbol"), origin(Side::Footprint, "footprint")));
  title_->setToolTip(
    QString("Symbol: %1\nFootprint: %2\n%3").arg(sources_[0].path, sources_[1].path, keepRule));

  if (checked_ != doc) {
    checked_ = doc;
    refreshIssues();
  }
}

void ComponentEditor::refreshUnits()
{
  const QSignalBlocker blockUnit(unit_), blockStyle(style_);
  const int units = std::max(model_.unitCount(), model_.unit());
  const int styles = std::max(model_.styleCount(), model_.style());
  const auto fill = [](QComboBox *box, const QString& word, int count, int current) {
    if (box->count() != count + 1 || box->itemText(0) != word + " 1") {
      box->clear();
      for (int i = 1; i <= count; ++i) box->addItem(QString("%1 %2").arg(word).arg(i));
      box->addItem(QString("%1 %2 (new)").arg(word).arg(count + 1));
    }
    box->setCurrentIndex(current - 1);
  };
  fill(unit_, "Unit", units, model_.unit());
  fill(style_, "Style", styles, model_.style());
  style_->setVisible(styles > 1);
}

void ComponentEditor::refreshIssues()
{
  violations_ = Json::array();
  QString failure;
  try {
    auto result = component::check(model_.doc());
    violations_ = std::move(result.at("violations"));
    for (auto& warning : result.at("warnings")) violations_.push_back(std::move(warning));
  } catch (const std::exception& error) {
    failure = QString("Check failed: %1").arg(QString::fromUtf8(error.what()));
  }
  issues_->clear();
  const auto add = [this](const QString& text, QStyle::StandardPixmap icon, const QString& target) {
    auto *entry = new QListWidgetItem(style()->standardIcon(icon), text, issues_);
    entry->setData(Qt::UserRole, target);
  };
  for (const auto& error : errors_) add(error, QStyle::SP_MessageBoxCritical, {});
  if (!failure.isEmpty()) add(failure, QStyle::SP_MessageBoxCritical, {});
  for (const auto& violation : violations_) {
    auto text = textAt(violation, "message");
    if (text.isEmpty()) text = textAt(violation, "type");
    const auto item = textAt(violation, "item");
    add(item.isEmpty() ? text : QString("%1: %2").arg(item, text), QStyle::SP_MessageBoxWarning,
        issueTarget(violation));
  }
  panels_->setTabText(3, issues_->count() ? QString("Issues (%1)").arg(issues_->count()) : "Issues");
}

void ComponentEditor::showIssue(int row)
{
  const auto *entry = issues_->item(row);
  const auto parts = entry ? entry->data(Qt::UserRole).toString().split('/') : QStringList();
  if (parts.size() < 4) return;
  const auto side = parts[1] == "symbol" ? Side::Symbol : Side::Footprint;
  const auto list = parts[2] == "pins"       ? List::Pins
                    : parts[2] == "pads"     ? List::Pads
                    : parts[2] == "graphics" ? List::Graphics
                                             : List::Properties;
  const Ref ref{.list = list, .index = static_cast<std::size_t>(parts[3].toULongLong())};
  const auto *item = model_.find(side, ref);
  if (!item) return;
  showSide(side);
  if (list == List::Properties && item->value("hidden", false)) model_.setShowHidden(true);
  if (side == Side::Symbol && list != List::Properties) {
    const int unit = static_cast<int>(numberAt(*item, "unit")),
              style = static_cast<int>(numberAt(*item, "style"));
    model_.setView(unit ? unit : model_.unit(), style ? style : model_.style());
  }
  model_.select(side, {ref});
  panels_->setCurrentIndex(0);
  canvas(side)->setFocus();
}

bool ComponentEditor::event(QEvent *event)
{
  if (event->type() == QEvent::ShortcutOverride) {
    // Claim these keys before a menu of the surrounding window takes them.
    auto const *key = static_cast<QKeyEvent *>(event);
    const auto keys = key->keyCombination();
    if (key->matches(QKeySequence::Undo) || key->matches(QKeySequence::Redo) ||
        key->matches(QKeySequence::Save) || key->matches(QKeySequence::SelectAll) ||
        keys == (Qt::CTRL | Qt::Key_D) || keys == (Qt::CTRL | Qt::Key_Y) ||
        (canvas(side())->hasFocus() && !(key->modifiers() & (Qt::ControlModifier | Qt::AltModifier)))) {
      event->accept();
      return true;
    }
  }
  return QWidget::event(event);
}

void ComponentEditor::keyPressEvent(QKeyEvent *event)
{
  const auto keys = event->keyCombination();
  if (event->matches(QKeySequence::Undo)) undo_->trigger();
  else if (event->matches(QKeySequence::Redo) || keys == (Qt::CTRL | Qt::Key_Y)) redo_->trigger();
  else if (event->matches(QKeySequence::Save)) askSave(side(), false);
  else if (event->matches(QKeySequence::SelectAll)) model_.select(side(), model_.visible(side()));
  else if (keys == (Qt::CTRL | Qt::Key_D)) duplicate_->trigger();
  else QWidget::keyPressEvent(event);
}

void ComponentEditor::showEvent(QShowEvent *event)
{
  QWidget::showEvent(event);
  // Closing the main window destroys the editor, also when it sits in a floating or hidden dock.
  // Closing only the dock hides it and loses nothing.
  auto *top = window();
  while (top->parentWidget()) top = top->parentWidget()->window();
  if (top != watched_) {
    if (watched_) watched_->removeEventFilter(this);
    watched_ = top;
    top->installEventFilter(this);
  }
}

bool ComponentEditor::eventFilter(QObject *object, QEvent *event)
{
  if (object == watched_ && event->type() == QEvent::Close && !mayDiscard(true, true)) {
    event->ignore();
    return true;
  }
  return QWidget::eventFilter(object, event);
}

void ComponentEditor::changeEvent(QEvent *event)
{
  QWidget::changeEvent(event);
  if (event->type() == QEvent::PaletteChange) paintToolIcons();
}

QWidget *makeComponentEditor(const std::filesystem::path& root, QWidget *parent)
{
  return new ComponentEditor(root, parent);
}

}  // namespace scadagent::qt
