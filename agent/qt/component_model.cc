#include "component_model.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include "agent.h"
#include <string>
#include <vector>
#include <utility>
#include <functional>

namespace scadagent::qt {
namespace {

constexpr std::size_t undoLimit = 200;
constexpr std::array allLists = {List::Graphics, List::Pads, List::Pins, List::Properties};

std::size_t index(Side side)
{
  return side == Side::Symbol ? 0 : 1;
}

int integerAt(const Json& item, const char *key)
{
  return static_cast<int>(std::lround(numberAt(item, key)));
}

}  // namespace

const char *sideKey(Side side)
{
  return side == Side::Symbol ? "symbol" : "land";
}

const char *listKey(List list)
{
  switch (list) {
  case List::Graphics:   return "graphics";
  case List::Pads:       return "pads";
  case List::Pins:       return "pins";
  case List::Properties: return "properties";
  }
  return "";
}

std::string pointer(Side side, Ref ref)
{
  return std::string("/") + sideKey(side) + "/" + listKey(ref.list) + "/" + std::to_string(ref.index);
}

double tidy(double value)
{
  const double rounded = std::round(value * 1e6) / 1e6;
  return rounded == 0 ? 0 : rounded;  // no negative zero
}

const Json& ComponentModel::items(Side side, List list) const
{
  static const Json none = Json::array();
  const auto& doc = now_.doc;
  if (!doc.is_object() || !doc.contains(sideKey(side))) return none;
  const auto& part = doc.at(sideKey(side));
  return part.contains(listKey(list)) && part.at(listKey(list)).is_array() ? part.at(listKey(list))
                                                                           : none;
}

const Json *ComponentModel::find(Side side, Ref ref) const
{
  const auto& list = items(side, ref.list);
  return ref.index < list.size() ? &list[ref.index] : nullptr;
}

bool ComponentModel::isVisible(Side side, Ref ref) const
{
  const auto *item = find(side, ref);
  if (!item) return false;
  if (ref.list == List::Properties) return showHidden_ || !item->value("hidden", false);
  if (side == Side::Footprint) return true;
  const int unit = integerAt(*item, "unit"), style = integerAt(*item, "style");
  return (unit == 0 || unit == unit_) && (style == 0 || style == style_);
}

std::vector<Ref> ComponentModel::visible(Side side) const
{
  std::vector<Ref> result;
  for (const auto list : allLists)
    for (std::size_t i = 0; i < items(side, list).size(); ++i)
      if (isVisible(side, {.list = list, .index = i})) result.push_back({.list = list, .index = i});
  return result;
}

bool ComponentModel::edit(const Change& change)
{
  return commit(change, nullptr);
}

bool ComponentModel::editAndSelect(const Change& change, Side side, Selection selection)
{
  return commit(change, [&] { now_.selection[index(side)] = std::move(selection); });
}

bool ComponentModel::commit(const Change& change, const std::function<void()>& select)
{
  Json next = now_.doc;
  change(next);
  if (next == now_.doc) return false;
  undo_.push_back(now_);
  if (undo_.size() > undoLimit) undo_.erase(undo_.begin());
  redo_.clear();
  now_.doc = std::move(next);
  if (select) select();
  clampSelection();
  notify();
  return true;
}

void ComponentModel::undo()
{
  if (undo_.empty()) return;
  redo_.push_back(std::move(now_));
  now_ = std::move(undo_.back());
  undo_.pop_back();
  clampSelection();
  notify();
}

void ComponentModel::redo()
{
  if (redo_.empty()) return;
  undo_.push_back(std::move(now_));
  now_ = std::move(redo_.back());
  redo_.pop_back();
  clampSelection();
  notify();
}

const Selection& ComponentModel::selection(Side side) const
{
  return now_.selection[index(side)];
}

void ComponentModel::select(Side side, Selection selection)
{
  std::ranges::sort(selection);
  const auto repeated = std::ranges::unique(selection);
  selection.erase(repeated.begin(), repeated.end());
  if (selection == now_.selection[index(side)]) return;
  now_.selection[index(side)] = std::move(selection);
  clampSelection();
  notify();
}

void ComponentModel::load(Json doc, bool symbol, bool footprint)
{
  undo_.clear();
  redo_.clear();
  now_ = {.doc = std::move(doc), .selection = {}};
  if (symbol) saved_[index(Side::Symbol)] = now_.doc;
  if (footprint) saved_[index(Side::Footprint)] = now_.doc;
  unit_ = style_ = 1;
  notify();
}

void ComponentModel::markSaved(Side side)
{
  saved_[index(side)] = now_.doc;
  notify();
}

bool ComponentModel::dirty(Side side) const
{
  const auto& saved = saved_[index(side)];
  if (!saved.is_object() || !now_.doc.is_object()) return false;
  if (side == Side::Footprint) return saved.at("land") != now_.doc.at("land");
  for (const auto& [key, value] : now_.doc.items())
    if (key != "land" && (!saved.contains(key) || saved.at(key) != value)) return true;
  return false;
}

int ComponentModel::unitCount() const
{
  int count = 1;
  for (const auto list : {List::Pins, List::Graphics})
    for (const auto& item : items(Side::Symbol, list)) count = std::max(count, integerAt(item, "unit"));
  // Drawings the canvas cannot show are kept as "(symbol UNIT STYLE ...)" and may have a unit alone.
  static const QRegularExpression kept("^\\(symbol (\\d+) ");
  if (now_.doc.contains("symbol"))
    for (const auto& entry : now_.doc.at("symbol").value("extra", Json::array()))
      if (const auto match = kept.match(QString::fromStdString(entry.get<std::string>()));
          match.hasMatch())
        count = std::max(count, match.captured(1).toInt());
  return count;
}

int ComponentModel::styleCount() const
{
  int count = 1;
  for (const auto list : {List::Pins, List::Graphics})
    for (const auto& item : items(Side::Symbol, list)) count = std::max(count, integerAt(item, "style"));
  return count;
}

void ComponentModel::setView(int unit, int style)
{
  if (unit == unit_ && style == style_) return;
  unit_ = unit;
  style_ = style;
  clampSelection();
  notify();
}

void ComponentModel::setShowHidden(bool on)
{
  if (on == showHidden_) return;
  showHidden_ = on;
  clampSelection();
  notify();
}

void ComponentModel::clampSelection()
{
  unit_ = std::clamp(unit_, 1, unitCount() + 1);
  style_ = std::clamp(style_, 1, styleCount() + 1);
  for (const auto side : {Side::Symbol, Side::Footprint})
    std::erase_if(now_.selection[index(side)], [&](Ref ref) { return !isVisible(side, ref); });
}

void ComponentModel::notify()
{
  for (const auto& listener : listeners) listener();
}

}  // namespace scadagent::qt
