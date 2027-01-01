#include "agent.h"
#include "component/component.h"

#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace scadagent::component {
namespace {
Json extra()
{
  return Json::array();
}

Json symbolProperty(std::string key, double x, double y, double size = 1.27)
{
  return Json{{"key", std::move(key)}, {"x", x},          {"y", y},          {"rotation", 0.0},
              {"size", size},          {"hidden", false}, {"extra", extra()}};
}

Json landProperty(std::string key, std::string value, double x, double y, std::string layer,
                  double size = 1.0)
{
  return Json{{"key", std::move(key)}, {"value", std::move(value)}, {"x", x},       {"y", y},
              {"rotation", 0.0},       {"layer", std::move(layer)}, {"size", size}, {"thickness", 0.15},
              {"hidden", false},       {"extra", extra()}};
}

Json standardSymbolProperties(double extent)
{
  return Json::array({symbolProperty("Reference", 0, extent + 0.635),
                      symbolProperty("Value", 0, -extent - 0.635), symbolProperty("Footprint", 0, 0),
                      symbolProperty("Datasheet", 0, 0), symbolProperty("Description", 0, 0)});
}

Json standardLandProperties(const std::string& name)
{
  return Json::array({landProperty("Reference", "REF**", 0, -1.65, "F.SilkS"),
                      landProperty("Value", name, 0, 1.65, "F.Fab")});
}

Json blankDocument(std::string name)
{
  Json doc = {{"format", "openscad.component/1"},
              {"name", name},
              {"reference", "U"},
              {"value", name},
              {"footprint", ""},
              {"datasheet", ""},
              {"description", ""},
              {"keywords", ""},
              {"symbol", Json{{"version", 20231120},
                              {"hidePinNumbers", false},
                              {"hidePinNames", false},
                              {"pinNameOffset", 0.508},
                              {"inBom", true},
                              {"onBoard", true},
                              {"excludeFromSim", false},
                              {"pins", Json::array()},
                              {"graphics", Json::array()},
                              {"properties", standardSymbolProperties(0)},
                              {"extra", extra()}}},
              {"land", Json{{"version", 20240108},
                            {"name", name},
                            {"layer", "F.Cu"},
                            {"description", ""},
                            {"tags", ""},
                            {"attribute", "none"},
                            {"pads", Json::array()},
                            {"graphics", Json::array()},
                            {"properties", standardLandProperties(name)},
                            {"extra", extra()}}}};
  return doc;
}

Json pin(std::string number, std::string name, double x, double y, double rotation)
{
  return Json{{"number", std::move(number)},
              {"name", std::move(name)},
              {"type", "passive"},
              {"shape", "line"},
              {"x", x},
              {"y", y},
              {"rotation", rotation},
              {"length", 1.27},
              {"hidden", false},
              {"unit", 1},
              {"style", 1},
              {"nameSize", 1.27},
              {"numberSize", 1.27},
              {"extra", extra()}};
}

Json symbolGraphic(std::string kind, double x1, double y1, double x2, double y2)
{
  return Json{{"kind", std::move(kind)},
              {"x1", x1},
              {"y1", y1},
              {"x2", x2},
              {"y2", y2},
              {"strokeWidth", 0.254},
              {"strokeType", "default"},
              {"fill", "background"},
              {"unit", 0},
              {"style", 0},
              {"extra", extra()}};
}

Json pad(std::string number, std::string type, std::string shape, double x, double y, double width,
         double height, double drill, Json layers, double rotation = 0)
{
  return Json{{"number", std::move(number)},
              {"type", std::move(type)},
              {"shape", std::move(shape)},
              {"x", x},
              {"y", y},
              {"rotation", rotation},
              {"width", width},
              {"height", height},
              {"drill", drill},
              {"drillHeight", 0.0},
              {"roundness", 0.25},
              {"layers", std::move(layers)},
              {"extra", extra()}};
}

Json landGraphic(std::string kind, double x1, double y1, double x2, double y2, std::string layer,
                 double strokeWidth, bool fill = false)
{
  return Json{{"kind", std::move(kind)},
              {"x1", x1},
              {"y1", y1},
              {"x2", x2},
              {"y2", y2},
              {"layer", std::move(layer)},
              {"strokeWidth", strokeWidth},
              {"strokeType", "solid"},
              {"fill", fill},
              {"extra", extra()}};
}

Json templateDocument(const std::string& kind, const std::string& name)
{
  Json doc = blankDocument(name);
  if (kind == "blank") return doc;

  if (kind == "resistor") {
    doc["reference"] = "R";
    doc["symbol"]["properties"] = standardSymbolProperties(2.54);
    doc["symbol"]["pins"] = Json::array({pin("1", "~", 0, 3.81, 270), pin("2", "~", 0, -3.81, 90)});
    doc["symbol"]["graphics"] = Json::array({symbolGraphic("rectangle", -1.016, -2.54, 1.016, 2.54)});

    doc["land"]["attribute"] = "smd";
    doc["land"]["pads"] = Json::array(
      {pad("1", "smd", "rect", -0.9125, 0, 1.025, 1.4, 0, Json::array({"F.Cu", "F.Mask", "F.Paste"})),
       pad("2", "smd", "rect", 0.9125, 0, 1.025, 1.4, 0, Json::array({"F.Cu", "F.Mask", "F.Paste"}))});
    doc["land"]["graphics"] =
      Json::array({landGraphic("line", -1.016, -0.635, -1.016, 0.635, "F.SilkS", 0.12),
                   landGraphic("line", 1.016, -0.635, 1.016, 0.635, "F.SilkS", 0.12),
                   landGraphic("line", -1.016, -0.635, 1.016, -0.635, "F.SilkS", 0.12),
                   landGraphic("line", -1.016, 0.635, 1.016, 0.635, "F.SilkS", 0.12),
                   landGraphic("rect", -1.65, -1.65, 1.65, 1.65, "F.CrtYd", 0.05)});
    doc["land"]["properties"] = standardLandProperties(name);
    return doc;
  }

  // Two-pin, 2.54 mm pitch through-hole header.
  doc["reference"] = "J";
  doc["symbol"]["properties"] = standardSymbolProperties(2.54);
  doc["symbol"]["pins"] = Json::array({pin("1", "~", -1.27, 3.81, 270), pin("2", "~", 1.27, 3.81, 270)});
  doc["symbol"]["graphics"] = Json::array({symbolGraphic("rectangle", -2.54, -1.27, 2.54, 2.54)});
  doc["land"]["attribute"] = "through_hole";
  const Json layers = Json::array({"*.Cu", "*.Mask"});
  doc["land"]["pads"] = Json::array({pad("1", "thru_hole", "rect", 0, 0, 1.7, 1.7, 1.0, layers),
                                     pad("2", "thru_hole", "circle", 2.54, 0, 1.7, 1.7, 1.0, layers)});
  doc["land"]["graphics"] =
    Json::array({landGraphic("rect", -1.27, -1.27, 3.81, 1.27, "F.SilkS", 0.12),
                 landGraphic("rect", -1.77, -1.77, 4.31, 1.77, "F.CrtYd", 0.05)});
  doc["land"]["properties"] = standardLandProperties(name);
  return doc;
}

void requestKeys(const Json& request, std::initializer_list<std::string_view> allowed)
{
  if (!request.is_object()) throw std::invalid_argument("request must be an object");
  for (auto it = request.begin(); it != request.end(); ++it) {
    bool found = false;
    for (const auto key : allowed) found = found || it.key() == key;
    if (!found) throw std::invalid_argument("unknown request field: " + it.key());
  }
}

std::string requiredText(const Json& object, const char *key)
{
  const auto it = object.find(key);
  if (it == object.end() || !it->is_string())
    throw std::invalid_argument(std::string("missing or non-string field: ") + key);
  return it->get<std::string>();
}

std::string optionalText(const Json& object, const char *key, std::string fallback = {})
{
  const auto it = object.find(key);
  if (it == object.end()) return fallback;
  if (!it->is_string()) throw std::invalid_argument(std::string("field must be a string: ") + key);
  return it->get<std::string>();
}
}  // namespace

Json execute(const Json& request)
{
  if (!request.is_object()) throw std::invalid_argument("request must be an object");
  const std::string action = requiredText(request, "action");
  if (action == "template") {
    requestKeys(request, {"action", "kind", "name"});
    const std::string kind = requiredText(request, "kind");
    if (kind != "resistor" && kind != "header" && kind != "blank")
      throw std::invalid_argument("unknown template kind");
    const std::string name = optionalText(request, "name",
                                          kind == "resistor" ? "R"
                                          : kind == "header" ? "Conn_01x02"
                                                             : "New_Component");
    return Json{{"component", templateDocument(kind, name)}};
  }
  if (action == "check") {
    requestKeys(request, {"action", "component"});
    const auto it = request.find("component");
    if (it == request.end()) throw std::invalid_argument("missing component");
    return check(*it);
  }
  if (action == "export") {
    requestKeys(request, {"action", "component", "symbolLibrary"});
    const auto it = request.find("component");
    if (it == request.end()) throw std::invalid_argument("missing component");
    const Json result = check(*it);
    Json output{{"valid", result.at("valid")}, {"violations", result.at("violations")}};
    if (!result.at("valid").get<bool>()) return output;
    const std::string existing = optionalText(request, "symbolLibrary");
    output["symbolLibrary"] = writeSymbol(*it, existing);
    const auto land = it->find("land");
    if (land == it->end() || !land->is_object() || !land->contains("pads") ||
        !land->at("pads").is_array())
      throw std::invalid_argument("component.land.pads must be an array");
    if (!land->at("pads").empty()) output["footprint"] = writeFootprint(*it);
    return output;
  }
  if (action == "import") {
    requestKeys(request, {"action", "symbolLibrary", "symbol", "footprint"});
    const std::string library = optionalText(request, "symbolLibrary");
    const std::string selectedName = optionalText(request, "symbol");
    const std::string footprintText = optionalText(request, "footprint");
    if (library.empty() && footprintText.empty())
      throw std::invalid_argument("import requires a symbol library or footprint text");

    Json names = Json::array();
    Json doc;
    if (!library.empty()) {
      names = symbolNames(library);
      if (names.empty()) throw std::invalid_argument("symbol library contains no symbols");
      const std::string selected = selectedName.empty() ? names.at(0).get<std::string>() : selectedName;
      doc = parseSymbol(library, selected);
    } else {
      const std::string name = parseFootprint(footprintText).at("name").get<std::string>();
      doc = blankDocument(name);
    }
    if (!footprintText.empty()) doc["land"] = parseFootprint(footprintText);
    // parseSymbol intentionally returns no footprint; complete the other half of the
    // component using the same empty land structure as the blank template.
    if (library.size() && footprintText.empty())
      doc["land"] = blankDocument(doc.at("name").get<std::string>()).at("land");
    // A footprint-only import takes its identity from the footprint. Otherwise the selected
    // symbol is authoritative, while the footprint remains independently named.
    return Json{{"component", std::move(doc)}, {"symbols", std::move(names)}};
  }
  throw std::invalid_argument("unknown action: " + action);
}

}  // namespace scadagent::component
