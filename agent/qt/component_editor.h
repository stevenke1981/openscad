#pragma once

#include "component_model.h"

#include <QPointer>
#include <QWidget>

#include <array>
#include <filesystem>
#include <functional>
#include <string>

class QAction;
class QComboBox;
class QLabel;
class QListWidget;
class QTabWidget;
class QToolBar;

namespace scadagent::qt {

class ComponentCanvas;
class ItemTable;
class PropertyForm;

// Editor of one schematic symbol and its footprint, stored in KiCad library files.
class ComponentEditor final : public QWidget
{
public:
  explicit ComponentEditor(const std::filesystem::path& root, QWidget *parent = nullptr);
  ~ComponentEditor() override;

  ComponentModel& model() { return model_; }
  ComponentCanvas *canvas(Side side) const { return pages_[side == Side::Symbol ? 0 : 1].canvas; }
  Side side() const;
  void showSide(Side side);

  // File operations without file dialogs. They return false and add to the inline list on failure, and
  // ask through `confirm` before anything is lost.
  bool newComponent(const std::string& kind);
  bool openSymbol(const QString& path, QString name = {});
  bool openFootprint(const QString& path);
  bool saveSymbol(const QString& path);
  bool saveFootprint(const QString& path);
  void askPlace();  // opens the dialog that puts the component into the live project

  // Modal questions. Tests replace them.
  std::function<bool(const QString& question, const QString& action)> confirm;
  std::function<QString(const QStringList& names)> chooseSymbol;

  QSize minimumSizeHint() const override { return {480, 320}; }
  bool eventFilter(QObject *object, QEvent *event) override;

protected:
  bool event(QEvent *event) override;
  void keyPressEvent(QKeyEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void changeEvent(QEvent *event) override;

private:
  struct Page {
    QWidget *widget = nullptr;
    QToolBar *tools = nullptr;
    ComponentCanvas *canvas = nullptr;
    ItemTable *table = nullptr;
    QWidget *tablePane = nullptr;
  };
  // Where a side came from and what was there, to notice changes by other programs.
  struct Source {
    QString path;
    QString name;
    Json content;
  };

  void setQuestions();
  void buildToolbar(QToolBar *bar);
  QWidget *buildPage(Side side);
  QWidget *buildTable(Side side);
  QAction *command(const char *name, const QString& text, const QKeySequence& key, const QString& tip,
                   std::function<void()> run);
  Page& page(Side side) { return pages_[side == Side::Symbol ? 0 : 1]; }
  void paintToolIcons();
  void refresh();
  void refreshIssues();
  void refreshUnits();
  void flush();
  bool attempt(const QString& what, const std::function<bool()>& work);
  void say(const QString& text);
  void addError(const QString& text);
  bool mayDiscard(bool symbol, bool footprint);
  void showIssue(int row);
  std::string symbolText(const std::string& existing);  // throws while the symbol is invalid
  std::string footprintText();

  void askOpenSymbol();
  void askOpenFootprint();
  void askSave(Side side, bool choosePath);

  ComponentModel model_;
  std::filesystem::path root_;
  QString folder_;
  std::array<Page, 2> pages_;
  std::array<Source, 2> sources_;
  QTabWidget *sides_ = nullptr;
  QTabWidget *panels_ = nullptr;
  QWidget *tables_ = nullptr;
  QLabel *title_ = nullptr;
  QLabel *message_ = nullptr;
  QLabel *cursor_ = nullptr;
  QLabel *kept_ = nullptr;
  QLabel *selectionLabel_ = nullptr;
  QComboBox *unit_ = nullptr;
  QComboBox *style_ = nullptr;
  PropertyForm *itemForm_ = nullptr;
  PropertyForm *symbolForm_ = nullptr;
  PropertyForm *landForm_ = nullptr;
  QListWidget *issues_ = nullptr;
  QStringList errors_;
  Json checked_;
  Json violations_ = Json::array();
  QPointer<QWidget> watched_;
  QAction *undo_ = nullptr;
  QAction *redo_ = nullptr;
  QAction *rotate_ = nullptr;
  QAction *duplicate_ = nullptr;
  QAction *delete_ = nullptr;
};

QWidget *makeComponentEditor(const std::filesystem::path& root, QWidget *parent = nullptr);

}  // namespace scadagent::qt
