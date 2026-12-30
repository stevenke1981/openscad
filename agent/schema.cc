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
  add("doctor", "Check renderer availability and geometry backend.", empty);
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
  const auto component = object({{"name", text},
                                 {"a", text},
                                 {"b", text},
                                 {"value", number},
                                 {"type", {{"type", "string"}, {"enum", {"R", "C", "I", "V"}}}}},
                                {"name", "a", "b", "type", "value"});
  Json props{{"width", number},
             {"height", number},
             {"thickness", number},
             {"clearance", number},
             {"pads", list(pad)},
             {"traces", list(trace)},
             {"components", list(component)},
             {"step", number},
             {"steps", {{"type", "integer"}}}};
  add("simulate", "Solve linear DC or transient (step in seconds and steps). Ground is 0. Use SI units.",
      object(props, {"components"}));
  props["output"] = path;
  add("pcb",
      "Check single-layer board in mm. Return SCAD and violations. Save valid boards with output.",
      object(props, {"width", "height"}));
  props["output"] = {{"type", "string"}, {"description", "Optional filename stem without extension"}};
  add("fabricate",
      "Check board and return Gerber copper, outline and Excellon drill. Optional output stem.",
      object(props, {"width", "height"}));
  return tools;
}
}  // namespace scadagent
