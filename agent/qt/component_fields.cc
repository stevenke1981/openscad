// Descriptions of the editable fields and the conversion between their text and the document.
#include "component_model.h"

#include "component/sexpr.h"

#include <QLocale>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <stdexcept>
#include <utility>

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
  return {"/type", "Type", Type::Choice,
          words({"input", "output", "bidirectional", "tri_state", "passive", "free", "unspecified",
                 "power_in", "power_out", "open_collector", "open_emitter", "no_connect"})};
}
Field shapeOfPin()
{
  return {"/shape", "Shape", Type::Choice,
          words({"line", "inverted", "clock", "inverted_clock", "input_low", "clock_low", "output_low",
                 "edge_clock_high", "non_logic"})};
}
Field typeOfPad()
{
  return {"/type", "Type", Type::Choice, words({"smd", "thru_hole", "connect", "np_thru_hole"})};
}
Field shapeOfPad()
{
  return {"/shape", "Shape", Type::Choice, words({"circle", "rect", "oval", "roundrect", "trapezoid"})};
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
    fields.push_back({key, label, Type::Number, {}});
  };
  if (ref.list == List::Pins) {
    fields = {{"/number", "Number", Type::Text, {}},
              {"/name", "Name", Type::Text, {}},
              typeOfPin(),
              shapeOfPin()};
    number("/x", "X mm");
    number("/y", "Y mm");
    fields.push_back({"/rotation",
                      "Direction",
                      Type::Choice,
                      {{"0 - right", 0}, {"90 - up", 90}, {"180 - left", 180}, {"270 - down", 270}}});
    number("/length", "Length mm");
    fields.push_back({"/hidden", "Hidden", Type::Check, {}});
    number("/nameSize", "Name size mm");
    number("/numberSize", "Number size mm");
  } else if (ref.list == List::Pads) {
    fields = {{"/number", "Number", Type::Text, {}}, typeOfPad(), shapeOfPad()};
    for (const auto& [key, label] : {std::pair{"/x", "X mm"},
                                     {"/y", "Y mm"},
                                     {"/rotation", "Rotation deg"},
                                     {"/width", "Width mm"},
                                     {"/height", "Height mm"},
                                     {"/drill", "Drill mm"},
                                     {"/drillHeight", "Drill height mm"},
                                     {"/roundness", "Corner ratio"}})
      number(key, label);
    fields.push_back({"/layers", "Layers", Type::Layers, {}});
  } else {
    if (ref.list == List::Properties && item.contains("value"))
      fields.push_back({"/value", "Text", Type::Text, {}});
    if (item.contains("text")) fields.push_back({"/text", "Text", Type::Text, {}});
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
    if (item.contains("points")) fields.push_back({"/points", "Points", Type::Points, {}});
    for (const auto& [key, label] : {std::pair{"/rotation", "Rotation deg"},
                                     {"/size", "Text size mm"},
                                     {"/thickness", "Line width mm"}})
      if (item.contains(key + 1)) number(key, label);
    // Every drawing has the stroke and fill fields, but they mean nothing for a text.
    const bool drawn = textAt(item, "kind") != "text";
    if (drawn && item.contains("strokeWidth")) number("/strokeWidth", "Line width mm");
    if (drawn && item.contains("strokeType"))
      fields.push_back({"/strokeType", "Line style", Type::Choice,
                        words({"default", "solid", "dash", "dot", "dash_dot", "dash_dot_dot"})});
    if (drawn && item.contains("fill")) {
      if (symbol)
        fields.push_back({"/fill", "Fill", Type::Choice, words({"none", "outline", "background"})});
      else fields.push_back({"/fill", "Filled", Type::Check, {}});
    }
    if (item.contains("hidden")) fields.push_back({"/hidden", "Hidden", Type::Check, {}});
    if (!symbol) fields.push_back({"/layer", "Layer", Type::Choice, layerChoices()});
  }
  if (symbol && ref.list != List::Properties) {
    fields.push_back({"/unit", "Unit (0 = all)", Type::Integer, {}});
    fields.push_back({"/style", "Style (0 = all)", Type::Integer, {}});
  }
  return fields;
}

std::vector<Field> documentFields(Side side)
{
  if (side == Side::Symbol)
    return {{"/name", "Name", Type::Text, {}},
            {"/reference", "Reference", Type::Text, {}},
            {"/value", "Value", Type::Text, {}},
            {"/footprint", "Footprint", Type::Text, {}},
            {"/datasheet", "Datasheet", Type::Text, {}},
            {"/description", "Description", Type::Text, {}},
            {"/keywords", "Keywords", Type::Text, {}},
            {"/symbol/hidePinNumbers", "Hide pin numbers", Type::Check, {}},
            {"/symbol/hidePinNames", "Hide pin names", Type::Check, {}},
            {"/symbol/pinNameOffset", "Pin name offset mm", Type::Number, {}},
            {"/symbol/inBom", "In bill of materials", Type::Check, {}},
            {"/symbol/onBoard", "On board", Type::Check, {}},
            {"/symbol/excludeFromSim", "Exclude from simulation", Type::Check, {}}};
  return {{"/land/name", "Footprint name", Type::Text, {}},
          {"/land/description", "Description", Type::Text, {}},
          {"/land/tags", "Tags", Type::Text, {}},
          {"/land/attribute", "Attribute", Type::Choice, words({"smd", "through_hole", "none"})},
          {"/land/layer", "Placement layer", Type::Choice, words({"F.Cu", "B.Cu"})}};
}

std::vector<Field> tableFields(Side side)
{
  const std::vector<std::pair<QString, Json>> yesNo = {{"no", false}, {"yes", true}};
  if (side == Side::Symbol)
    return {{"/number", "Number", Type::Text, {}},
            {"/name", "Name", Type::Text, {}},
            typeOfPin(),
            shapeOfPin(),
            {"/unit", "Unit", Type::Integer, {}},
            {"/style", "Style", Type::Integer, {}},
            {"/x", "X", Type::Number, {}},
            {"/y", "Y", Type::Number, {}},
            {"/rotation", "Angle", Type::Choice, {{"0", 0}, {"90", 90}, {"180", 180}, {"270", 270}}},
            {"/length", "Length", Type::Number, {}},
            {"/hidden", "Hidden", Type::Choice, yesNo}};
  return {{"/number", "Number", Type::Text, {}},
          typeOfPad(),
          shapeOfPad(),
          {"/x", "X", Type::Number, {}},
          {"/y", "Y", Type::Number, {}},
          {"/rotation", "Angle", Type::Number, {}},
          {"/width", "Width", Type::Number, {}},
          {"/height", "Height", Type::Number, {}},
          {"/drill", "Drill", Type::Number, {}},
          {"/drillHeight", "Drill H", Type::Number, {}},
          {"/roundness", "Corner", Type::Number, {}},
          {"/layers", "Layers", Type::Layers, {}}};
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
  auto current = object.value("layers", Json::array());
  const auto same = [&](Json expected) {
    std::sort(current.begin(), current.end());
    std::sort(expected.begin(), expected.end());
    return current == expected;
  };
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
