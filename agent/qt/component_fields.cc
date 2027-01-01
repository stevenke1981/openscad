// Descriptions of the editable fields and the conversion between their text and the document.
#include <qhashfunctions.h>
#include "agent.h"
#include <qcontainerfwd.h>
#include <qnamespace.h>
#include "component_model.h"

#include "component/sexpr.h"

#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <stdexcept>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace scadagent::qt {
namespace {

std::vector<std::pair<QString, Json>> words(std::initializer_list<const char *> values)
{
  std::vector<std::pair<QString, Json>> result;
  for (const auto *value : values) result.emplace_back(QString::fromLatin1(value), value);
  return result;
}

std::vector<std::pair<QString, Json>> layerChoices()
{
  std::vector<std::pair<QString, Json>> result;
  for (const auto& layer : footprintLayers()) result.emplace_back(layer, layer.toStdString());
  return result;
}

using Type = Field::Type;

Field typeOfPin()
{
  return {
    .key = "/type",
    .label = "Type",
    .type = Type::Choice,
    .choices = words({"input", "output", "bidirectional", "tri_state", "passive", "free", "unspecified",
                      "power_in", "power_out", "open_collector", "open_emitter", "no_connect"})};
}
Field shapeOfPin()
{
  return {.key = "/shape",
          .label = "Shape",
          .type = Type::Choice,
          .choices = words({"line", "inverted", "clock", "inverted_clock", "input_low", "clock_low",
                            "output_low", "edge_clock_high", "non_logic"})};
}
Field typeOfPad()
{
  return {.key = "/type",
          .label = "Type",
          .type = Type::Choice,
          .choices = words({"smd", "thru_hole", "connect", "np_thru_hole"})};
}
Field shapeOfPad()
{
  return {.key = "/shape",
          .label = "Shape",
          .type = Type::Choice,
          .choices = words({"circle", "rect", "oval", "roundrect", "trapezoid"})};
}

}  // namespace

QStringList footprintLayers()
{
  return {"F.SilkS",   "F.Fab",  "F.CrtYd",   "F.Cu",      "F.Mask",    "F.Paste",  "F.Adhes",
          "B.SilkS",   "B.Fab",  "B.CrtYd",   "B.Cu",      "B.Mask",    "B.Paste",  "B.Adhes",
          "Edge.Cuts", "Margin", "Dwgs.User", "Cmts.User", "Eco1.User", "Eco2.User"};
}

std::vector<Field> itemFields(Side side, Ref ref, const Json& item)
{
  const bool symbol = side == Side::Symbol;
  std::vector<Field> fields;
  const auto number = [&](const char *key, const QString& label) {
    fields.push_back({.key = key, .label = label, .type = Type::Number, .choices = {}});
  };
  if (ref.list == List::Pins) {
    fields = {{.key = "/number", .label = "Number", .type = Type::Text, .choices = {}},
              {.key = "/name", .label = "Name", .type = Type::Text, .choices = {}},
              typeOfPin(),
              shapeOfPin()};
    number("/x", "X mm");
    number("/y", "Y mm");
    fields.push_back(
      {.key = "/rotation",
       .label = "Direction",
       .type = Type::Choice,
       .choices = {{"0 - right", 0}, {"90 - up", 90}, {"180 - left", 180}, {"270 - down", 270}}});
    number("/length", "Length mm");
    fields.push_back({.key = "/hidden", .label = "Hidden", .type = Type::Check, .choices = {}});
    number("/nameSize", "Name size mm");
    number("/numberSize", "Number size mm");
  } else if (ref.list == List::Pads) {
    fields = {{.key = "/number", .label = "Number", .type = Type::Text, .choices = {}},
              typeOfPad(),
              shapeOfPad()};
    for (const auto& [key, label] : {std::pair{"/x", "X mm"},
                                     {"/y", "Y mm"},
                                     {"/rotation", "Rotation deg"},
                                     {"/width", "Width mm"},
                                     {"/height", "Height mm"},
                                     {"/drill", "Drill mm"},
                                     {"/drillHeight", "Drill height mm"},
                                     {"/roundness", "Corner ratio"}})
      number(key, label);
    fields.push_back({.key = "/layers", .label = "Layers", .type = Type::Layers, .choices = {}});
  } else {
    if (ref.list == List::Properties && item.contains("value"))
      fields.push_back({.key = "/value", .label = "Text", .type = Type::Text, .choices = {}});
    if (item.contains("text"))
      fields.push_back({.key = "/text", .label = "Text", .type = Type::Text, .choices = {}});
    for (const auto& [key, label] : {std::pair{"/x", "X mm"},
                                     {"/y", "Y mm"},
                                     {"/radius", "Radius mm"},
                                     {"/xe", "Edge X mm"},
                                     {"/ye", "Edge Y mm"},
                                     {"/x1", "Start X mm"},
                                     {"/y1", "Start Y mm"},
                                     {"/xm", "Middle X mm"},
                                     {"/ym", "Middle Y mm"},
                                     {"/x2", "End X mm"},
                                     {"/y2", "End Y mm"}})
      if (item.contains(key + 1)) number(key, label);
    if (item.contains("points"))
      fields.push_back({.key = "/points", .label = "Points", .type = Type::Points, .choices = {}});
    for (const auto& [key, label] : {std::pair{"/rotation", "Rotation deg"},
                                     {"/size", "Text size mm"},
                                     {"/thickness", "Line width mm"}})
      if (item.contains(key + 1)) number(key, label);
    // Every drawing has the stroke and fill fields, but they mean nothing for a text.
    const bool drawn = textAt(item, "kind") != "text";
    if (drawn && item.contains("strokeWidth")) number("/strokeWidth", "Line width mm");
    if (drawn && item.contains("strokeType"))
      fields.push_back(
        {.key = "/strokeType",
         .label = "Line style",
         .type = Type::Choice,
         .choices = words({"default", "solid", "dash", "dot", "dash_dot", "dash_dot_dot"})});
    if (drawn && item.contains("fill")) {
      if (symbol)
        fields.push_back({.key = "/fill",
                          .label = "Fill",
                          .type = Type::Choice,
                          .choices = words({"none", "outline", "background"})});
      else fields.push_back({.key = "/fill", .label = "Filled", .type = Type::Check, .choices = {}});
    }
    if (item.contains("hidden"))
      fields.push_back({.key = "/hidden", .label = "Hidden", .type = Type::Check, .choices = {}});
    if (!symbol)
      fields.push_back(
        {.key = "/layer", .label = "Layer", .type = Type::Choice, .choices = layerChoices()});
  }
  if (symbol && ref.list != List::Properties) {
    fields.push_back({.key = "/unit", .label = "Unit (0 = all)", .type = Type::Integer, .choices = {}});
    fields.push_back(
      {.key = "/style", .label = "Style (0 = all)", .type = Type::Integer, .choices = {}});
  }
  return fields;
}

std::vector<Field> documentFields(Side side)
{
  if (side == Side::Symbol)
    return {
      {.key = "/name", .label = "Name", .type = Type::Text, .choices = {}},
      {.key = "/reference", .label = "Reference", .type = Type::Text, .choices = {}},
      {.key = "/value", .label = "Value", .type = Type::Text, .choices = {}},
      {.key = "/footprint", .label = "Footprint", .type = Type::Text, .choices = {}},
      {.key = "/datasheet", .label = "Datasheet", .type = Type::Text, .choices = {}},
      {.key = "/description", .label = "Description", .type = Type::Text, .choices = {}},
      {.key = "/keywords", .label = "Keywords", .type = Type::Text, .choices = {}},
      {.key = "/symbol/hidePinNumbers", .label = "Hide pin numbers", .type = Type::Check, .choices = {}},
      {.key = "/symbol/hidePinNames", .label = "Hide pin names", .type = Type::Check, .choices = {}},
      {.key = "/symbol/pinNameOffset",
       .label = "Pin name offset mm",
       .type = Type::Number,
       .choices = {}},
      {.key = "/symbol/inBom", .label = "In bill of materials", .type = Type::Check, .choices = {}},
      {.key = "/symbol/onBoard", .label = "On board", .type = Type::Check, .choices = {}},
      {.key = "/symbol/excludeFromSim",
       .label = "Exclude from simulation",
       .type = Type::Check,
       .choices = {}}};
  return {{.key = "/land/name", .label = "Footprint name", .type = Type::Text, .choices = {}},
          {.key = "/land/description", .label = "Description", .type = Type::Text, .choices = {}},
          {.key = "/land/tags", .label = "Tags", .type = Type::Text, .choices = {}},
          {.key = "/land/attribute",
           .label = "Attribute",
           .type = Type::Choice,
           .choices = words({"smd", "through_hole", "none"})},
          {.key = "/land/layer",
           .label = "Placement layer",
           .type = Type::Choice,
           .choices = words({"F.Cu", "B.Cu"})}};
}

std::vector<Field> tableFields(Side side)
{
  const std::vector<std::pair<QString, Json>> yesNo = {{"no", false}, {"yes", true}};
  if (side == Side::Symbol)
    return {{.key = "/number", .label = "Number", .type = Type::Text, .choices = {}},
            {.key = "/name", .label = "Name", .type = Type::Text, .choices = {}},
            typeOfPin(),
            shapeOfPin(),
            {.key = "/unit", .label = "Unit", .type = Type::Integer, .choices = {}},
            {.key = "/style", .label = "Style", .type = Type::Integer, .choices = {}},
            {.key = "/x", .label = "X", .type = Type::Number, .choices = {}},
            {.key = "/y", .label = "Y", .type = Type::Number, .choices = {}},
            {.key = "/rotation",
             .label = "Angle",
             .type = Type::Choice,
             .choices = {{"0", 0}, {"90", 90}, {"180", 180}, {"270", 270}}},
            {.key = "/length", .label = "Length", .type = Type::Number, .choices = {}},
            {.key = "/hidden", .label = "Hidden", .type = Type::Choice, .choices = yesNo}};
  return {{.key = "/number", .label = "Number", .type = Type::Text, .choices = {}},
          typeOfPad(),
          shapeOfPad(),
          {.key = "/x", .label = "X", .type = Type::Number, .choices = {}},
          {.key = "/y", .label = "Y", .type = Type::Number, .choices = {}},
          {.key = "/rotation", .label = "Angle", .type = Type::Number, .choices = {}},
          {.key = "/width", .label = "Width", .type = Type::Number, .choices = {}},
          {.key = "/height", .label = "Height", .type = Type::Number, .choices = {}},
          {.key = "/drill", .label = "Drill", .type = Type::Number, .choices = {}},
          {.key = "/drillHeight", .label = "Drill H", .type = Type::Number, .choices = {}},
          {.key = "/roundness", .label = "Corner", .type = Type::Number, .choices = {}},
          {.key = "/layers", .label = "Layers", .type = Type::Layers, .choices = {}}};
}

QString display(const Field& field, const Json& value)
{
  const auto number = [](const Json& v) {
    return QString::fromStdString(component::number(v.get<double>()));
  };
  switch (field.type) {
  case Type::Choice:
    for (const auto& [label, choice] : field.choices)
      if (choice == value) return label;
    if (value.is_number()) return number(value);
    return value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString();
  case Type::Number:
  case Type::Integer: return value.is_number() ? number(value) : QString();
  case Type::Check:   return value.is_boolean() && value.get<bool>() ? "yes" : "no";
  case Type::Layers:  {
    QStringList names;
    if (value.is_array())
      for (const auto& name : value) names << QString::fromStdString(name.get<std::string>());
    return names.join(", ");
  }
  case Type::Points: {
    QStringList points;
    if (value.is_array())
      for (const auto& point : value) points << number(point.at(0)) + " " + number(point.at(1));
    return points.join("; ");
  }
  case Type::Text: break;
  }
  return value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString();
}

Json parseField(const Field& field, const QString& text)
{
  const auto fail = [&](const QString& expected) -> Json {
    throw std::invalid_argument(
      QString("%1: \"%2\" is not %3").arg(field.label, text.left(60), expected).toStdString());
  };
  const auto number = [&](const QString& word) {
    bool ok = false;
    const double value = QLocale::c().toDouble(word, &ok);
    if (!ok || !std::isfinite(value)) fail("a number (use a dot for decimals)");
    return tidy(value);
  };
  switch (field.type) {
  case Type::Number:  return number(text.trimmed());
  case Type::Integer: {
    bool ok = false;
    const int value = text.trimmed().toInt(&ok);
    if (!ok || value < 0 || value > 1000) return fail("a whole number from 0 to 1000");
    return value;
  }
  case Type::Choice:
    for (const auto& [label, choice] : field.choices)
      if (label == text || (choice.is_string() && choice == text.toStdString())) return choice;
    return fail("one of the choices");
  case Type::Check:  return text == "yes";
  case Type::Layers: {
    auto layers = Json::array();
    static const QRegularExpression separators("[,;\\s]+");
    for (const auto& name : text.split(separators, Qt::SkipEmptyParts))
      layers.push_back(name.toStdString());
    return layers;
  }
  case Type::Points: {
    auto points = Json::array();
    static const QRegularExpression separators("[,\\s]+");
    for (const auto& pair : text.split(';', Qt::SkipEmptyParts)) {
      const auto parts = pair.split(separators, Qt::SkipEmptyParts);
      if (parts.size() != 2) return fail("a point list such as \"0 0; 1.27 0\"");
      points.push_back(Json::array({number(parts[0]), number(parts[1])}));
    }
    if (points.size() < 2) return fail("a list of at least two points");
    return points;
  }
  case Type::Text: break;
  }
  return text.toStdString();
}

void setField(Json& object, const Field& field, const Json& value)
{
  object[Json::json_pointer(field.key)] = value;
  if (field.key != "/type" || !object.contains("drill")) return;
  // KiCad's layer defaults follow the pad type. Layers the user chose stay.
  const bool hole = value == "thru_hole" || value == "np_thru_hole";
  const Json surface = {"F.Cu", "F.Paste", "F.Mask"}, through = {"*.Cu", "*.Mask"};
  using Names = std::multiset<std::string>;
  const auto current = object.value("layers", Json::array()).get<Names>();
  const auto same = [&](const Json& expected) { return current == expected.get<Names>(); };
  if (hole) {
    if (numberAt(object, "drill") <= 0)
      object["drill"] = tidy(0.6 * std::min(numberAt(object, "width"), numberAt(object, "height")));
    if (same(surface)) object["layers"] = through;
  } else {
    object["drill"] = object["drillHeight"] = 0.0;
    if (same(through)) object["layers"] = surface;
  }
}

}  // namespace scadagent::qt
