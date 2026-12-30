#include "agent.h"
#include <initializer_list>
#include <utility>
#include <string>

namespace scadagent {
namespace {
Json object(Json properties, std::initializer_list<std::string> required = {})
{
  Json result{
    {"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
  if (required.size()) result["required"] = required;
  return result;
}

Json list(const Json& item)
{
  return {{"type", "array"}, {"items", item}};
}
}  // namespace

Json Session::tools() const
{
  Json tools = Json::array();
  const auto add = [&](const char *name, const char *description, const Json& schema) {
    tools.push_back({{"name", name}, {"description", description}, {"inputSchema", schema}});
  };
  const auto empty = object(Json::object());
  add("help", "Discover commands, input schemas and examples.", empty);
  add("doctor", "Probe OpenSCAD, catalogs and ngspice. Enable requireSpice for strict readiness.",
      object({{"requireSpice", {{"type", "boolean"}}}}));
  add("state", "Read the session revision and last published file.", empty);
  const Json text{{"type", "string"}};
  const Json number{{"type", "number"}};
  const Json path{{"type", "string"},
                  {"description", "Flat .scad filename in the configured workspace"}};
  add("read", "Read SCAD source.", object({{"path", path}}, {"path"}));
  add("write", "Create a new SCAD file.", object({{"path", path}, {"scad", text}}, {"path", "scad"}));
  add("update", "Replace SCAD if expected equals the complete previous source. Read first.",
      object({{"path", path}, {"scad", text}, {"expected", text}}, {"path", "scad", "expected"}));
  add("render",
      "Run OpenSCAD on trusted source. Choose a new .stl, .png, .csg, .dxf, .svg or .echo output.",
      object({{"path", path}, {"output", text}}, {"path", "output"}));

  const auto pad = object({{"name", text},
                           {"net", text},
                           {"x", number},
                           {"y", number},
                           {"diameter", number},
                           {"drill", number}},
                          {"name", "net", "x", "y", "diameter"});
  auto point = list(number);
  point["minItems"] = point["maxItems"] = 2;
  const auto trace =
    object({{"net", text}, {"width", number}, {"points", list(point)}}, {"net", "width", "points"});
  const auto pinMap = list(Json{{"type", "integer"}, {"minimum", 1}, {"maximum", 512}});
  const auto component =
    object({{"name", text},
            {"a", text},
            {"b", text},
            {"c", text},
            {"e", text},
            {"d", text},
            {"g", text},
            {"s", text},
            {"bulk", text},
            {"plus", text},
            {"minus", text},
            {"out", text},
            {"value", number},
            {"model", text},
            {"pinMap", pinMap},
            {"type", {{"type", "string"}, {"enum", {"R", "C", "I", "V", "L", "D", "Q", "M", "X"}}}}},
           {"name", "type"});
  const auto placement = object({{"name", text},
                                 {"footprint", text},
                                 {"x", number},
                                 {"y", number},
                                 {"rotation", {{"type", "integer"}, {"enum", {0, 90, 180, 270}}}},
                                 {"nets", list(text)},
                                 {"value", text}},
                                {"name", "footprint", "x", "y", "nets"});
  Json props{{"width", number},
             {"height", number},
             {"thickness", number},
             {"clearance", number},
             {"pads", list(pad)},
             {"traces", list(trace)},
             {"placements", list(placement)},
             {"components", list(component)},
             {"step", number},
             {"steps", {{"type", "integer"}}}};
  add("models", "List generic SPICE models. Optional filter D, Q, M or X.", object({{"type", text}}));
  add("footprints", "List package dimensions and pad offsets in mm. Optionally select a footprint id.",
      object({{"id", text}}));
  auto linear = props;
  auto& item = linear["components"]["items"];
  item["properties"]["type"]["enum"] = {"R", "C", "I", "V"};
  item["required"] = {"type", "name", "a", "b", "value"};
  add("simulate", "Internal DC or transient R/C/I/V solver. Set step in seconds and steps together.",
      object(linear, {"components"}));
  props["uic"] = {{"type", "boolean"},
                  {"description", "Use initial conditions for SPICE transient (default true)"}};
  auto circuit = props;
  circuit["netlist"] = {{"type", "string"},
                        {"description", "Restricted SPICE deck instead of components"}};
  add(
    "spice",
    "Run ngspice on a validated netlist or component circuit. Returns real values and adaptive samples.",
    object(circuit));
  circuit["output"] = {{"type", "string"}, {"description", "New .cir filename"}};
  add("netlist", "Generate or normalize a restricted .op or .tran SPICE deck, optionally saving it.",
      object(circuit));
  props["output"] = {{"type", "string"}, {"description", "Optional new .csv filename"}};
  add("bom", "Return a bill of materials from placements. Optionally write a CSV.",
      object(props, {"width", "height", "placements"}));
  props["output"] = path;
  add("pcb", "Check a single-layer board in mm. Generate SCAD with optional placed 3D parts.",
      object(props, {"width", "height"}));
  props["output"] = {{"type", "string"}, {"description", "Optional filename stem without extension"}};
  add("fabricate",
      "Check board and return Gerber copper, outline and Excellon drill. Optional output stem.",
      object(props, {"width", "height"}));
  return tools;
}
}  // namespace scadagent
