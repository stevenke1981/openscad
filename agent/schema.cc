#include "agent.h"
#include "command_schema.h"
#include <algorithm>
#include <stdexcept>
#include "drawing/drawing.h"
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
Json sweepSchema()
{
  const Json text{{"type", "string"}}, number{{"type", "number"}};
  return object({{"type", {{"type", "string"}, {"enum", {"ac", "dc"}}}},
                 {"scale", {{"type", "string"}, {"enum", {"dec", "oct", "lin"}}}},
                 {"points", {{"type", "integer"}}},
                 {"source", text},
                 {"start", number},
                 {"stop", number},
                 {"step", number}},
                {"type", "start", "stop"});
}
Json edaSchema()
{
  const Json text{{"type", "string"}}, number{{"type", "number"}}, record{{"type", "object"}};
  const Json action{
    {"type", "string"},
    {"enum",
     {"create", "inspect", "preview", "apply", "undo", "redo", "solve", "netlist", "schematic",
      "waveform", "csv", "place", "pcb", "case", "fit", "bom", "pnp", "manufacture", "verify"}}};
  const auto change =
    object({{"collection",
             {{"type", "string"},
              {"enum",
               {"parts", "sheets", "wires", "junctions", "placements", "traces", "vias", "planes",
                "netClasses", "references", "library", "board"}}}},
            {"id", text},
            {"after",
             {{"description",
               "Full object including same id, null for delete, or board parameters with id outline"},
              {"type", {"object", "null"}}}}},
           {"collection", "id", "after"});
  const auto design = object({{"sheets", list(record)},
                              {"parts", list(record)},
                              {"wires", list(record)},
                              {"junctions", list(record)},
                              {"board", record},
                              {"netClasses", list(record)},
                              {"library", list(record)}},
                             {"sheets", "parts", "wires", "junctions"});
  return object(
    {{"action", action},
     {"id", text},
     {"project", record},
     {"path", text},
     {"design", design},
     {"expectedRevision", {{"type", "integer"}, {"minimum", 0}}},
     {"changes", list(change)},
     {"component",
      {{"type", "object"},
       {"description", "place only. Component editor document to put into the project"}}},
     {"componentPath", text},
     {"library", {{"type", "string"}, {"description", "place only. Existing library id"}}},
     {"height", number},
     {"model",
      {{"type", "object"}, {"description", "place only. Simulation model of a new library entry"}}},
     {"mesh", {{"type", "object"}, {"description", "place only. 3D body of a new library entry"}}},
     {"part", record},
     {"connect", {{"type", "object"}, {"description", "place only. Pin number to net name"}}},
     {"placement",
      {{"type", "object"},
       {"description",
        "place only. id, x, y, rotation in [0,360) degrees, side top or bottom, overhang true to "
        "reach past the board edge"}}},
     {"route",
      {{"type", "object"},
       {"description",
        "place only. Route the nets of the new part with boardroute options grid, width, "
        "diameter, drill, viaCost, layers"}}},
     {"housing", record},
     {"casePath",
      {{"type", "string"},
       {"description",
        "fit only. Read the numeric parameter header of a generated .scad and propose new "
        "board limits."}}},
     {"artifacts", record},
     {"cursor", number},
     {"step", number},
     {"steps", {{"type", "integer"}}},
     {"sweep", sweepSchema()},
     {"uic", {{"type", "boolean"}}},
     {"output", text}},
    {"action"});
}
Json batchSchema()
{
  const Json text{{"type", "string"}}, record{{"type", "object"}};
  return object(
    {{"requests", list(object({{"name", text}, {"arguments", record}}, {"name", "arguments"}))}},
    {"requests"});
}
}  // namespace

const Json& catalogSchemas(const Session& session)
{
  static const auto definitions = session.tools();
  return definitions;
}
const Json& commandSchema(const Session& session, const std::string& name)
{
  // Common solver requests do not need to instantiate the entire discovery catalog.
  if (name == "eda") {
    static const auto schema = edaSchema();
    return schema;
  }
  if (name == "batch") {
    static const auto schema = batchSchema();
    return schema;
  }
  const auto& definitions = catalogSchemas(session);
  const auto tool =
    std::ranges::find_if(definitions, [&](const Json& entry) { return entry.at("name") == name; });
  if (tool == definitions.end()) throw std::invalid_argument("Unknown command. Run openscad-agent help");
  return tool->at("inputSchema");
}

Json Session::tools() const
{
  Json tools = Json::array();
  const auto add = [&](const char *name, const char *description, const Json& schema) {
    tools.push_back({{"name", name}, {"description", description}, {"inputSchema", schema}});
  };
  const auto empty = object(Json::object());
  add("help", "Discover commands, input schemas and examples.", empty);
  add("doctor",
      "Probe OpenSCAD, engineering drawings, electronics modules, catalogs and ngspice. Enable "
      "requireDrawing to verify a ten-view SCAD sheet and requireSpice for strict ngspice readiness.",
      object({{"requireSpice", {{"type", "boolean"}}}, {"requireDrawing", {{"type", "boolean"}}}}));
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

  add("drawing",
      "Create an A3 or A4 third-angle SVG from trusted SCAD or STL. Six orthographic and four isometric "
      "views, or select one view. Set hidden for dashed hidden edges and guides for projection marks.",
      drawingSchema());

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
  const auto placement = object(
    {{"name", text},
     {"footprint", text},
     {"x", number},
     {"y", number},
     {"rotation",
      {{"type", "number"},
       {"minimum", 0},
       {"exclusiveMaximum", 360},
       {"description", "Degrees counterclockwise as seen from the top"}}},
     {"side",
      {{"type", "string"},
       {"enum", {"top", "bottom"}},
       {"description", "A bottom footprint is mirrored (x to -x), then rotated"}}},
     {"overhang", {{"type", "boolean"}, {"description", "Let the body reach past the board edge"}}},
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
  const Json layer{{"type", "integer"}, {"minimum", 1}, {"maximum", 8}};
  const auto via = object({{"net", text},
                           {"x", number},
                           {"y", number},
                           {"diameter", number},
                           {"drill", number},
                           {"kind", {{"type", "string"}, {"enum", {"through", "blind", "buried"}}}},
                           {"fromLayer", layer},
                           {"toLayer", layer}},
                          {"net", "x", "y", "diameter", "drill"});
  const auto plane =
    object({{"net", text}, {"layer", layer}, {"clearance", number}}, {"net", "layer", "clearance"});
  props["pads"]["items"]["properties"]["layer"] = layer;
  props["traces"]["items"]["properties"]["layer"] = layer;
  props["layers"] = {{"type", "integer"},
                     {"enum", {2, 4, 6, 8}},
                     {"description", "Even layer count, top is 1. Omit for a single layer."}};
  props["vias"] = list(via);
  props["planes"] = list(plane);
  props["rules"] = object({{"minTrace", number},
                           {"minDrill", number},
                           {"minVia", number},
                           {"minHoleGap", number},
                           {"minAnnular", number},
                           {"minEdge", number}});
  add("vendors",
      "Browse traceable device models by id or manufacturer. Supply only card to check a local .model "
      "line.",
      object({{"id", text}, {"manufacturer", text}, {"card", text}}));
  add("models", "List generic SPICE models. Optional filter D, Q, M or X.", object({{"type", text}}));
  add("footprints", "List package dimensions and pad offsets in mm. Optionally select a footprint id.",
      object({{"id", text}}));
  auto linear = props;
  auto& item = linear["components"]["items"];
  item["properties"]["type"]["enum"] = {"R", "C", "I", "V"};
  item["required"] = {"type", "name", "a", "b", "value"};
  add("simulate", "Internal DC or transient R/C/I/V solver. Set step in seconds and steps together.",
      object(linear, {"components"}));

  auto& fields = props["components"]["items"]["properties"];
  fields["modelCard"] = {{"type", "string"},
                         {"description", "Local numeric .model card. The id must match model."}};
  fields["ac"] = number;
  fields["phase"] = number;
  fields["waveform"] = object({{"type", {{"type", "string"}, {"enum", {"pulse", "sin"}}}},
                               {"low", number},
                               {"high", number},
                               {"delay", number},
                               {"rise", number},
                               {"fall", number},
                               {"width", number},
                               {"period", number},
                               {"offset", number},
                               {"amplitude", number},
                               {"frequency", number},
                               {"damping", number},
                               {"phase", number}},
                              {"type"});
  props["sweep"] = sweepSchema();
  const Json record{{"type", "object"}};
  auto parts = props.at("components");
  auto& part = parts.at("items");
  part["properties"]["type"]["enum"] = {"R", "L", "C", "V", "I"};
  part["required"] = {"name", "type", "a", "b", "value"};
  for (const auto *key :
       {"model", "modelCard", "pinMap", "c", "d", "e", "g", "s", "bulk", "plus", "minus", "out"})
    part["properties"].erase(key);
  const Json sweep = props.at("sweep");
  const Json revision{{"type", "integer"}, {"minimum", 0}};
  const Json editAction{{"type", "string"}, {"enum", {"view", "preview", "apply"}}};
  add("live",
      "Share one revisioned project with openscad-eda-qt in --root. Read initializes a missing demo. "
      "Subscribe to openscad://live for committed changes.",
      object(
        {{"action",
          {{"type", "string"}, {"enum", {"read", "init", "preview", "place", "apply", "undo", "redo"}}}},
         {"expectedRevision", revision},
         {"project", record},
         {"changes", list(record)},
         {"component",
          {{"type", "object"},
           {"description", "place only, with the same fields as eda place. Returns changes"}}},
         {"library", text},
         {"id", text},
         {"height", number},
         {"model", record},
         {"mesh", record},
         {"part", record},
         {"connect", record},
         {"placement", record},
         {"route", record}},
        {"action"}));
  const Json routeBase{{"action", {{"type", "string"}, {"enum", {"preview", "apply"}}}},
                       {"project", record},
                       {"path", text},
                       {"expectedRevision", revision},
                       {"id", text},
                       {"net", text},
                       {"width", number},
                       {"layer", layer},
                       {"output", text}};
  auto push = routeBase;
  push.update(Json{{"points", list(point)},
                   {"locked", list(text)},
                   {"maxPush", number},
                   {"mode", text},
                   {"grid", number}});
  add("shove",
      "Preview/apply a route while moving unlocked traces within maxPush mm. Check valid before "
      "applying changes.",
      object(push, {"action", "expectedRevision", "id", "net", "width", "points"}));
  auto layerEdit = routeBase;
  layerEdit.update(Json{{"points", list(point)},
                        {"viaIndex", revision},
                        {"toLayer", layer},
                        {"diameter", number},
                        {"drill", number},
                        {"kind", {{"type", "string"}, {"enum", {"through", "blind", "buried"}}}},
                        {"viaId", text},
                        {"nextId", text}});
  add("layerchange",
      "Split a trace at an interior zero-based viaIndex. Layers start at 1. All distances in mm.",
      object(layerEdit, {"action", "expectedRevision", "id", "net", "width", "points", "layer",
                         "toLayer", "viaIndex", "diameter", "drill"}));
  auto autoRoute = routeBase;
  autoRoute.update(Json{{"from", point}, {"to", point}, {"grid", number}});
  add("autoroute", "Route one net on one copper layer using bounded A* from/to XY coordinates in mm.",
      object(autoRoute, {"action", "expectedRevision", "id", "net", "from", "to"}));
  auto boardRoute = routeBase;
  boardRoute.erase("id");
  boardRoute.erase("net");
  boardRoute.erase("layer");
  boardRoute.update(Json{{"layers", list(layer)},
                         {"grid", number},
                         {"diameter", number},
                         {"drill", number},
                         {"viaCost", {{"type", "number"}, {"minimum", 0}}},
                         {"nets", list(text)}});
  boardRoute["searchBudget"] = {{"type", "integer"}, {"minimum", 1}, {"maximum", 1000000}};
  boardRoute["viaInPad"] = {{"type", "boolean"}};
  add("boardroute",
      "Connect disconnected board nets with bounded multilayer search and through vias. Inspect valid "
      "and changes before committing.",
      object(boardRoute, {"action", "expectedRevision"}));
  auto dense = boardRoute;
  dense.erase("searchBudget");
  dense.erase("viaInPad");
  add(
    "dense",
    "Route dense multilayer boards with spatial indexing and bounded search. Inspect DRC before apply.",
    object(dense, {"action", "expectedRevision"}));
  auto hdi = dense;
  hdi["escape"] = object({{"traces", list(record)}, {"vias", list(record)}}, {"traces", "vias"});
  add("hdi",
      "Preview multilayer routing with depth-limited vias and optional BGA fanout. Review DRC before "
      "apply.",
      object(hdi, {"action", "expectedRevision"}));
  add("escape",
      "Generate dogbones and blind fanout vias for a BGA net map. Check the returned board and DRC.",
      object({{"board", record},
              {"bga", object({{"name", text},
                              {"origin", point},
                              {"rows", revision},
                              {"cols", revision},
                              {"pitch", number},
                              {"padDiameter", number},
                              {"nets", list(record)}},
                             {"name", "origin", "rows", "cols", "pitch", "padDiameter", "nets"})},
              {"via", object({{"diameter", number}, {"drill", number}, {"layer", layer}},
                             {"diameter", "drill", "layer"})},
              {"traceWidth", number},
              {"escapeLength", number},
              {"output", text}},
             {"board", "bga", "via", "traceWidth", "escapeLength"}));
  add("powerboard",
      "USB-C 5V to 3.3V. Set revision B for protected native socket, transient, thermal, independent "
      "CAM and OCCT tolerance "
      "check. Set fabrication for X2 and separate drill files.",
      object({{"revision", text},
              {"ambientC", number},
              {"assemblyToleranceMm", number},
              {"step", {{"type", "boolean"}}},
              {"auditFiles", {{"type", "object"}, {"additionalProperties", {{"type", "string"}}}}},
              {"inputV", number},
              {"loadMa", number},
              {"ledOhm", number},
              {"lidHeightMm", number},
              {"fabrication", {{"type", "boolean"}}},
              {"requireOcct", {{"type", "boolean"}}},
              {"output", text}}));
  add("filterboard",
      "Generate a two-layer RC filter PCB with MNA, CAM readback, X2, PTH drills and assembly files.",
      object({{"resistanceOhm", number},
              {"capacitanceNf", number},
              {"inputV", number},
              {"traceWidthMm", number},
              {"output", text}}));
  add("partition", "Solve a 3D potential grid in Z slabs with halo exchange on CPUs or OpenCL devices.",
      object({{"backend", text},
              {"nx", revision},
              {"ny", revision},
              {"nz", revision},
              {"iterations", revision},
              {"tolerance", number},
              {"source", record},
              {"slabs", revision},
              {"deviceIndices", list(revision)},
              {"output", text}},
             {"nx", "ny", "nz", "iterations", "tolerance", "source"}));
  add("wholeboard",
      "Route disconnected pad groups, preserve locked copper and explicitly remove listed traces or "
      "vias before rerouting.",
      object({{"board", record},
              {"ripup", list(text)},
              {"locked", list(text)},
              {"grid", number},
              {"width", number},
              {"diameter", number},
              {"drill", number},
              {"viaCost", number},
              {"maxRipupPasses", revision},
              {"searchBudget", revision},
              {"output", text}},
             {"board"}));
  add("cam",
      "Read a 4.6 mm Gerber X2 artwork, validate attributes and compare an optional reference. Supply "
      "gerber or workspace path.",
      object({{"gerber", text},
              {"path", text},
              {"reference", text},
              {"fileFunction", text},
              {"output", text}}));
  add("bga", "Plan array fanout and inspect its vias, routes and clearance report.",
      object({{"board", record},
              {"bga", record},
              {"via", record},
              {"traceWidth", number},
              {"escapeRadius", number},
              {"maxCandidates", revision},
              {"output", text}},
             {"board", "bga", "via", "traceWidth"}));
  add("multigpu",
      "Schedule independent gpufdtd or sparsefem cases across OpenCL devices. CPU fallback is explicit.",
      object({{"jobs", list(record)}, {"fallback", text}, {"output", text}}, {"jobs"}));
  add("gpufdtd",
      "Run 3D Yee FDTD with explicit CPU, OpenCL GPU or automatic backend. Inspect device availability "
      "with action devices.",
      object({{"action", text},
              {"backend", text},
              {"deviceIndex", revision},
              {"boundary", record},
              {"nx", revision},
              {"ny", revision},
              {"nz", revision},
              {"dxMm", number},
              {"dyMm", number},
              {"dzMm", number},
              {"steps", revision},
              {"sampleStride", revision},
              {"cflSafety", number},
              {"materials", record},
              {"source", record},
              {"probe", record},
              {"frequenciesHz", list(number)},
              {"slice", record},
              {"output", text}}));
  add("sparsefem",
      "Solve 3D edge-element Maxwell systems using sparse iterative arithmetic. Inspect convergence and "
      "residuals.",
      object({{"width", number},
              {"height", number},
              {"thickness", number},
              {"mesh", list(revision)},
              {"epsr", number},
              {"conductivity", number},
              {"frequenciesHz", list(number)},
              {"source", record},
              {"slice", record},
              {"materials", record},
              {"tolerance", number},
              {"maxIterations", revision},
              {"backend", text},
              {"deviceIndex", revision},
              {"output", text}},
             {"mesh", "frequenciesHz"}));
  add("bsimdc",
      "Evaluate native supported BSIM3 and BSIM4 terminal currents and charges. Review coverage before "
      "use.",
      object({{"model", record},
              {"w", number},
              {"l", number},
              {"tempC", number},
              {"bias", record},
              {"sweep", record},
              {"junction", record},
              {"output", text}},
             {"model", "w", "l", "bias", "sweep"}));
  add("foundry",
      "Resolve PDK libraries in an inline file map. Select model, corner and size bin with reproducible "
      "parameter variation.",
      object({{"action", text},
              {"files", record},
              {"entry", text},
              {"corner", text},
              {"model", text},
              {"w", number},
              {"l", number},
              {"variation", record},
              {"output", text}},
             {"entry", "files"}));
  add("globalroute",
      "Route a set of HDI connections across a multilayer board, then check the result with DRC.",
      object({{"board", record},
              {"connections", list(record)},
              {"grid", number},
              {"width", number},
              {"diameter", number},
              {"drill", number},
              {"viaCost", number},
              {"maxRipupPasses", revision},
              {"searchBudget", revision},
              {"output", text}},
             {"board", "connections"}));
  add("x2",
      "Export one attributed Gerber X2 artwork (copper, mask, paste, silk or profile) after checking "
      "the board.",
      object({{"board", record},
              {"project", record},
              {"path", text},
              {"kind", text},
              {"layer", layer},
              {"zones", list(record)},
              {"rules", record},
              {"silk", record},
              {"output", text}}));
  add("dfm",
      "Check manufacturability with explicit mm limits for traces, gaps, drills, annular rings, mask "
      "and silk.",
      object({{"board", record},
              {"project", record},
              {"path", text},
              {"rules", record},
              {"silk", record},
              {"output", text}}));
  add("ecadfit",
      "Transform and fit STEP or box parts against a finished board. Inspect common solid volumes "
      "before STEP export.",
      object({{"action", text},
              {"project", record},
              {"path", text},
              {"layers", list(record)},
              {"mask", record},
              {"silk", record},
              {"zones", list(record)},
              {"pours", list(record)},
              {"housingStep", text},
              {"housingPath", text},
              {"housingTransform", record},
              {"parts", list(record)},
              {"output", text}},
             {"action", "layers", "parts"}));
  add("motion",
      "Check sampled or continuous motion of a finished assembly using exact solid distances, "
      "tolerances and common "
      "volume.",
      object({{"action", text},
              {"project", record},
              {"path", text},
              {"layers", list(record)},
              {"mask", record},
              {"silk", record},
              {"zones", list(record)},
              {"pours", list(record)},
              {"housingStep", text},
              {"housingPath", text},
              {"housingTransform", record},
              {"parts", list(record)},
              {"motion", record},
              {"output", text}},
             {"action", "layers", "parts", "motion"}));
  add("fdtd",
      "3D Yee FDTD with optional CPML or graded loss and PEC walls, lossy media, time samples and probe "
      "DFT. "
      "Grid spacing in mm.",
      object({{"boundary", record},
              {"nx", revision},
              {"ny", revision},
              {"nz", revision},
              {"steps", revision},
              {"dxMm", number},
              {"dyMm", number},
              {"dzMm", number},
              {"materials", record},
              {"source", record},
              {"probe", record},
              {"frequenciesHz", list(number)},
              {"sampleStride", revision},
              {"cflSafety", number},
              {"slice", record},
              {"output", text}},
             {"nx", "ny", "nz", "steps", "materials", "source", "probe", "frequenciesHz"}));
  add("fem",
      "Solve a 3D PEC cavity with tetrahedral edge elements. Dimensions in mm, frequencies in Hz.",
      object({{"width", number},
              {"height", number},
              {"thickness", number},
              {"mesh", list(revision)},
              {"epsr", number},
              {"conductivity", number},
              {"frequenciesHz", list(number)},
              {"source", record},
              {"slice", record},
              {"materials", record},
              {"output", text}},
             {"mesh", "frequenciesHz"}));
  add("boardem",
      "Map a PCB to a 3D material grid and run fdtd, gpufdtd, fem or sparsefem. Supply project, path or "
      "board.",
      object({{"method", text},
              {"simulation", record},
              {"er", number},
              {"sigmaSm", number},
              {"airCells", revision},
              {"project", record},
              {"path", text},
              {"board", record},
              {"output", text}},
             {"method", "simulation"}));
  add("mos",
      "Evaluate the supported BSIM3/4 parameter subset, terminal derivatives and charge over DC bias. "
      "W,L in metres.",
      object({{"model", record},
              {"w", number},
              {"l", number},
              {"tempC", number},
              {"bias", record},
              {"sweep", record},
              {"output", text}},
             {"model", "w", "l", "bias", "sweep"}));
  add("process",
      "Select a MOS .lib corner and geometry bin. Supply inline card or workspace path and inspect "
      "warnings.",
      object({{"action", text},
              {"card", text},
              {"path", text},
              {"corner", text},
              {"model", text},
              {"w", number},
              {"l", number},
              {"output", text}},
             {"w", "l"}));
  add("fanout",
      "Create DRC-checked BGA dogbones and paired blind and buried microvias on a multilayer board.",
      object({{"board", record},
              {"bga", record},
              {"via", record},
              {"traceWidth", number},
              {"escapeRadius", number},
              {"maxCandidates", revision},
              {"output", text}},
             {"board", "bga", "via", "traceWidth"}));
  add("planes",
      "Resolve priorities and pad-connected islands across layers. Select one Gerber output layer.",
      object({{"board", record},
              {"project", record},
              {"path", text},
              {"zones", list(record)},
              {"layer", layer},
              {"output", text}},
             {"zones"}));
  add("finish",
      "Build OCCT mask openings, silk strokes and thermals from project and zones. Inspect or export "
      "STEP.",
      object({{"action", text},
              {"project", record},
              {"path", text},
              {"layers", list(record)},
              {"mask", record},
              {"silk", record},
              {"zones", list(record)},
              {"pours", list(record)},
              {"housingStep", text},
              {"housingPath", text},
              {"housingTransform", record},
              {"output", text}},
             {"action", "layers"}));
  add("maxwell",
      "Sweep a Debye dielectric transmission section in TEM parallel-plate or TE10 waveguide mode. "
      "Dimensions in mm, sweep in Hz.",
      object({{"mode", {{"type", "string"}, {"enum", {"tem", "te10"}}}},
              {"aMm", number},
              {"bMm", number},
              {"lengthMm", number},
              {"erInf", number},
              {"deltaEr", number},
              {"tauPs", number},
              {"conductivitySm", number},
              {"frequenciesHz", list(number)},
              {"output", text}},
             {"mode", "aMm", "bMm", "lengthMm", "erInf", "deltaEr", "tauPs", "conductivitySm",
              "frequenciesHz"}));
  add("compact",
      "Native Newton MNA DC sweep for resistor, voltage source and supported BSIM channel parameters. "
      "Check residuals and model limits.",
      object({{"components", list(record)},
              {"sweep", object({{"source", text}, {"start", number}, {"stop", number}, {"step", number}},
                               {"source", "start", "stop", "step"})},
              {"output", text}},
             {"components", "sweep"}));
  add(
    "pdk",
    "Select a named .lib MOS corner and resolve parameters. Supply either card or workspace .lib path.",
    object({{"action", {{"type", "string"}, {"enum", {"select"}}}},
            {"card", text},
            {"path", text},
            {"model", text},
            {"corner", text},
            {"overrides", record},
            {"output", text}}));
  add("zones",
      "Fill a polygon, isolate foreign conductors, connect thermal spokes and discard islands. Supply a "
      "multilayer board or project. Output .gbr.",
      object({{"board", record},
              {"project", record},
              {"path", text},
              {"layer", layer},
              {"net", text},
              {"points", list(point)},
              {"keepouts", list(list(point))},
              {"thermalGap", number},
              {"spokeWidth", number},
              {"clearance", number},
              {"minAreaMm2", number},
              {"removeIslands", {{"type", "boolean"}}},
              {"output", text}},
             {"layer", "net", "points"}));
  add("stackup",
      "Check physical material layers and optional housing STEP against the PCB assembly. Use "
      "housingPath or housingStep.",
      object({{"action", {{"type", "string"}, {"enum", {"inspect", "step"}}}},
              {"project", record},
              {"path", text},
              {"layers",
               list(object({{"name", text}, {"kind", text}, {"material", text}, {"thicknessMm", number}},
                           {"name", "kind", "thicknessMm"}))},
              {"pours", list(record)},
              {"housingStep", text},
              {"housingPath", text},
              {"housingTransform", object({{"x", number},
                                           {"y", number},
                                           {"z", number},
                                           {"rotationX", number},
                                           {"rotationY", number},
                                           {"rotationZ", number}})},
              {"output", text}},
             {"layers"}));
  const auto member = object({{"id", text}, {"net", text}, {"packageDelayPs", number}}, {"id", "net"});
  add("delay",
      "Tune one branch of an existing routed pair. Use base IDs. viaDelayPs is per traversed layer "
      "interval.",
      object({{"action", routeBase.at("action")},
              {"project", record},
              {"path", text},
              {"expectedRevision", revision},
              {"positive", member},
              {"negative", member},
              {"layerPropagation",
               list(object({{"layer", layer}, {"psPerMm", number}}, {"layer", "psPerMm"}))},
              {"viaDelayPs", number},
              {"tolerancePs", number},
              {"pitch", number},
              {"maxAmplitude", number},
              {"segment", revision},
              {"side", {{"type", "integer"}, {"enum", {-1, 1}}}},
              {"output", text}},
             {"action", "expectedRevision", "positive", "negative", "layerPropagation", "viaDelayPs",
              "tolerancePs", "pitch"}));
  const auto grid = object({{"nx", revision}, {"ny", revision}}, {"nx", "ny"});
  add("field",
      "Solve the 2D electrostatic cross section. Check residuals and mesh refinement before using "
      "impedance or ps/mm.",
      object({{"geometry", {{"type", "string"}, {"enum", {"parallel_plate", "microstrip"}}}},
              {"mode", {{"type", "string"}, {"enum", {"singleEnded", "oddDifferential"}}}},
              {"widthMm", number},
              {"gapMm", number},
              {"substrateHeightMm", number},
              {"airHeightMm", number},
              {"substrateEr", number},
              {"grid", grid},
              {"refinements", list(grid)},
              {"tolerance", number},
              {"maxIterations", revision},
              {"output", text}},
             {"geometry", "widthMm", "substrateEr", "grid"}));
  add("bsim",
      "Inspect a numeric BSIM .model card or measure Id versus Vgs with ngspice. Use model.card or a "
      "workspace file.",
      object({{"action", {{"type", "string"}, {"enum", {"inspect", "measure"}}}},
              {"path", text},
              {"model", object({{"card", text}}, {"card"})},
              {"measurement", text},
              {"vds", number},
              {"w", number},
              {"l", number},
              {"sweep", object({{"start", number}, {"stop", number}, {"step", number}},
                               {"start", "stop", "step"})},
              {"output", text}},
             {"action"}));
  add("copper",
      "Build layered OCCT conductors, cleared polygon pours and housing. Reject interference before "
      "STEP export.",
      object({{"action", {{"type", "string"}, {"enum", {"inspect", "step"}}}},
              {"project", record},
              {"path", text},
              {"copperThicknessMm", number},
              {"clearanceMm", number},
              {"pours", list(object({{"id", text},
                                     {"net", text},
                                     {"layer", layer},
                                     {"clearance", number},
                                     {"points", list(point)}},
                                    {"id", "net", "layer", "points"}))},
              {"housing", object({{"width", number},
                                  {"height", number},
                                  {"depth", number},
                                  {"wall", number},
                                  {"base", number},
                                  {"lid", number}})},
              {"output", text}},
             {"action"}));
  auto pairRoute = routeBase;
  pairRoute.erase("id");
  pairRoute.erase("net");
  const auto pairMember = object({{"id", text}, {"net", text}}, {"id", "net"});
  pairRoute.update(Json{{"positive", pairMember},
                        {"negative", pairMember},
                        {"gap", number},
                        {"centerline", list(point)},
                        {"maxSkew", number}});
  add("diffpair", "Offset a pair along a centerline in mm. Check skew, gap, pad endpoints and DRC.",
      object(pairRoute, {"action", "expectedRevision", "positive", "negative", "centerline", "width",
                         "gap", "layer", "maxSkew"}));
  const Json profile{{"geometry", {{"type", "string"}, {"enum", {"microstrip", "stripline"}}}},
                     {"er", number},
                     {"height", number},
                     {"thickness", number},
                     {"target", number},
                     {"tolerance", number}};
  auto perLayer = profile;
  perLayer["layer"] = layer;
  auto calculation = profile;
  calculation.update(Json{{"action", {{"type", "string"}, {"enum", {"analyze", "synthesize"}}}},
                          {"width", number},
                          {"gap", number},
                          {"widthStep", number},
                          {"output", text}});
  add("impedance",
      "Estimate nominal ohms or synthesize width in mm. Add gap for differential. Height is dielectric "
      "to one plane. Tolerance in percent.",
      object(calculation, {"action", "er", "height", "thickness"}));
  pairRoute.update(
    Json{{"diameter", number},
         {"drill", number},
         {"transitions",
          list(object({{"index", revision},
                       {"layer", layer},
                       {"kind", {{"type", "string"}, {"enum", {"through", "blind", "buried"}}}}},
                      {"index", "layer"}))},
         {"impedance", list(object(perLayer, {"layer", "er", "height", "thickness", "target"}))}});
  add("pairroute",
      "Route a pair with matched through, blind or buried vias at straight centerline vertices. "
      "Optionally check a "
      "nominal impedance rule per used layer.",
      object(pairRoute, {"action", "expectedRevision", "positive", "negative", "centerline", "width",
                         "gap", "layer", "maxSkew", "transitions"}));
  add("meander",
      "Lengthen a trace with a serpentine. Set pitch and either targetLength in mm or matchTraceId.",
      object({{"action", routeBase.at("action")},
              {"expectedRevision", revision},
              {"project", record},
              {"path", text},
              {"traceId", text},
              {"pitch", number},
              {"targetLength", number},
              {"matchTraceId", text},
              {"segment", revision},
              {"side", {{"type", "integer"}, {"enum", {-1, 1}}}},
              {"maxAmplitude", number},
              {"tolerance", number},
              {"output", text}},
             {"action", "expectedRevision", "traceId", "pitch"}));
  boardRoute.erase("searchBudget");
  boardRoute.erase("viaInPad");
  boardRoute.erase("nets");
  boardRoute["movable"] = object({{"traces", list(text)}, {"vias", list(text)}});
  add("reroute",
      "Search alternate net orders. Only explicitly movable trace and via IDs may be removed. Review "
      "changes before apply.",
      object(boardRoute, {"action", "expectedRevision", "movable"}));
  add("subckt",
      "Inspect, expand or simulate a bounded SPICE .SUBCKT library. Supply text or a workspace file. "
      "Bind X pins in declared order.",
      object({{"action", {{"type", "string"}, {"enum", {"inspect", "expand", "simulate"}}}},
              {"text", text},
              {"path", text},
              {"name", text},
              {"instance", text},
              {"pins", list(text)},
              {"params", record},
              {"components", list(record)},
              {"step", number},
              {"steps", revision},
              {"uic", {{"type", "boolean"}}},
              {"reltol", number},
              {"abstol", number},
              {"vntol", number},
              {"maxSubsteps", revision},
              {"output", text}},
             {"action"}));
  add("assembly",
      "Resolve all board packages and check OCCT solid interference. STEP requires an available backend "
      "and a clean assembly.",
      object({{"action", {{"type", "string"}, {"enum", {"inspect", "step"}}}},
              {"project", record},
              {"path", text},
              {"packages", record},
              {"variant", {{"type", "string"}, {"enum", {"minimum", "nominal", "maximum"}}}},
              {"output", text}},
             {"action"}));
  add(
    "batch",
    "Run 1 to 64 ordered read-only analyses or route previews in one session. No publication or nested "
    "batches.",
    batchSchema());
  add("precision",
      "List or inspect packages and tolerance variants. STEP requires OCCT23. Optional board placement "
      "uses matching footprint.",
      object({{"action", {{"type", "string"}, {"enum", {"list", "inspect", "step"}}}},
              {"packageId", text},
              {"project", record},
              {"path", text},
              {"placementId", text},
              {"variant", {{"type", "string"}, {"enum", {"minimum", "nominal", "maximum"}}}},
              {"output", text}},
             {"action"}));
  add("scope",
      "Publish a tran result or a DC sweep (sweepUnit V), or select a zero-based index and V(node) or "
      "I(part) signal. Use "
      "expectedRevision 0 for first publish. Subscribe to openscad://scope.",
      object({{"action", {{"type", "string"}, {"enum", {"read", "publish", "select"}}}},
              {"result", record},
              {"expectedRevision", revision},
              {"index", revision},
              {"signal", text}},
             {"action"}));
  add("device",
      "List sourced compact models, expand a transistor or simulate an adaptive transient with vendor "
      "model IDs. SI units.",
      object({{"action", {{"type", "string"}, {"enum", {"list", "expand", "simulate"}}}},
              {"type", text},
              {"model", text},
              {"name", text},
              {"c", text},
              {"b", text},
              {"e", text},
              {"d", text},
              {"g", text},
              {"s", text},
              {"bulk", text},
              {"w", number},
              {"l", number},
              {"components", list(record)},
              {"step", number},
              {"steps", revision},
              {"uic", {{"type", "boolean"}}},
              {"reltol", number},
              {"abstol", number},
              {"vntol", number},
              {"maxSubsteps", revision},
              {"output", text}},
             {"action"}));
  add("transient",
      "Adaptive nonlinear R C V I D M Q transient in SI units. Set output step and steps. Returns "
      "samples and accepted/rejected internal steps.",
      object({{"components", list(record)},
              {"step", number},
              {"steps", revision},
              {"uic", {{"type", "boolean"}}},
              {"reltol", number},
              {"abstol", number},
              {"vntol", number},
              {"maxSubsteps", revision},
              {"output", text}},
             {"components", "step", "steps"}));
  add("studio",
      "Open a project or create the built-in divider. Start openscad-eda-studio locally for interactive "
      "editing.",
      object({{"action", {{"type", "string"}, {"enum", {"demo", "open"}}}},
              {"project", record},
              {"path", text},
              {"output", text}}));
  add("editor",
      "Schematic view or revision-checked edit. Batch move, put, connect and delete operations. Publish "
      "apply only.",
      object({{"action", editAction},
              {"project", record},
              {"path", text},
              {"expectedRevision", revision},
              {"operations", list(record)},
              {"output", text}},
             {"action"}));
  add("routing",
      "PCB view or DRC-checked trace preview/apply. Provide trace id, net, width and at least two XY "
      "points in mm.",
      object({{"action", editAction},
              {"project", record},
              {"path", text},
              {"expectedRevision", revision},
              {"id", text},
              {"net", text},
              {"width", number},
              {"points", list(point)},
              {"layer", layer},
              {"mode", {{"type", "string"}, {"enum", {"direct", "orthogonal", "45"}}}},
              {"grid", number},
              {"output", text}},
             {"action"}));
  add("catalog",
      "Versioned component library. Search by query, upsert component or remove id at expectedRevision. "
      "Instantiate returns proposed EDA changes.",
      object({{"action",
               {{"type", "string"}, {"enum", {"list", "search", "upsert", "remove", "instantiate"}}}},
              {"library", record},
              {"libraryPath", text},
              {"project", record},
              {"path", text},
              {"expectedRevision", revision},
              {"id", text},
              {"component", record},
              {"expectedProjectRevision", revision},
              {"part", record},
              {"placement", record},
              {"query", text},
              {"type", text},
              {"footprint", text},
              {"model", text},
              {"output", text}}));
  add("mechanical",
      "Check OCCT23 availability with status or pass a project with optional housing, detailed catalog "
      "solids and mountingHoles (mm). Request "
      "stepRoundtrip to verify STEP before new .step output.",
      object({{"action", {{"type", "string"}, {"enum", {"status", "check"}}}},
              {"project", record},
              {"path", text},
              {"housing", record},
              {"detailed", {{"type", "boolean"}}},
              {"mountingHoles", list(object({{"x", number}, {"y", number}, {"diameter", number}},
                                            {"x", "y", "diameter"}))},
              {"stepRoundtrip", {{"type", "boolean"}}},
              {"output", text}}));
  add("nonlinear",
      "Nonlinear DC operating point or sweep with Shockley diodes. SI units. Throws on failed "
      "convergence.",
      object({{"components", list(record)},
              {"sweep", record},
              {"iterations", revision},
              {"damping", number},
              {"output", text}},
             {"components"}));
  add("mna",
      "Solve a linear RLCVI circuit in SI units offline. Default operating point, sweep for DC/AC, step "
      "and steps for transient. Optional new JSON output.",
      object({{"components", parts},
              {"step", number},
              {"steps", props.at("steps")},
              {"sweep", sweep},
              {"uic", {{"type", "boolean"}}},
              {"output", text}},
             {"components"}));
  add("samples",
      "Read an MNA result with units, optional cursor on the analysis axis and optional new CSV output.",
      object({{"result", record},
              {"cursor", number},
              {"title", text},
              {"signals", list(text)},
              {"output", text}},
             {"result"}));
  add("eda",
      "Versioned EDA project in mm and SI. Create with id and design. Otherwise supply inline project "
      "or workspace JSON path. Preview/apply ID-addressed changes, undo/redo at expectedRevision. "
      "New files only. pcb/case accept .scad or .glb. manufacture accepts a file stem or .json. See "
      "EDA.md.",
      edaSchema());
  add("component",
      "Create, check and convert one library component in mm. Import and export KiCad .kicad_sym and "
      ".kicad_mod text or workspace files. Export into an existing library keeps its other symbols. "
      "body reads a STEP or STL workspace file as the mesh of a library entry. See COMPONENT.md.",
      object(
        {{"action", {{"type", "string"}, {"enum", {"template", "check", "export", "import", "body"}}}},
         {"modelPath", text},
         {"offset", list(number)},
         {"rotation", list(number)},
         {"scale", list(number)},
         {"color", list(number)},
         {"tolerance", number},
         {"kind", {{"type", "string"}, {"enum", {"resistor", "header", "blank"}}}},
         {"name", text},
         {"component", record},
         {"path", text},
         {"symbolLibrary", text},
         {"libraryPath", text},
         {"symbol", text},
         {"footprint", text},
         {"footprintPath", text},
         {"output",
          {{"type", "string"}, {"description", "New .json, or for export a stem without extension"}}}},
        {"action"}));
  props["uic"] = {{"type", "boolean"},
                  {"description", "Use initial conditions for SPICE transient (default true)"}};
  props["symbols"] = list(object({{"name", text},
                                  {"x", number},
                                  {"y", number},
                                  {"rotation", {{"type", "integer"}, {"enum", {0, 90, 180, 270}}}}},
                                 {"name", "x", "y"}));
  props["title"] = text;
  auto drawing = props;
  drawing["output"] = {{"type", "string"}, {"description", "New .svg filename"}};
  add("schematic",
      "Draw circuit symbols and net labels in SVG. Supply components and optional symbol layout.",
      object(drawing, {"components"}));
  add("erc", "Check electrical topology, names, ground returns and source conflicts.",
      object(props, {"components"}));
  add("drc", "Check routing, connectivity, placement and manufacturing limits in mm.",
      object(props, {"width", "height"}));
  auto circuit = props;
  circuit["netlist"] = {{"type", "string"},
                        {"description", "Restricted SPICE deck instead of components"}};
  add("spice", "Run ngspice .op, .tran, .ac or .dc. V/I accept ac, phase or a pulse/sin waveform.",
      object(circuit));
  auto plot = circuit;
  plot["signals"] = list(text);
  plot["output"] = {{"type", "string"}, {"description", "New offline .html filename"}};
  plot["samples"] = list(Json{{"type", "object"}});
  for (const auto *key : {"analysis", "backend", "diagnostics"}) plot[key] = text;
  plot["boardChecked"] = {{"type", "boolean"}};
  for (const auto *key : {"voltages", "currents", "summary", "nodes", "axis", "metadata"})
    plot[key] = Json::object();
  add("waveform",
      "View AC Bode, DC or transient samples in interactive offline HTML. Pass a circuit or a spice "
      "result. Signals use v(out) or i(v1).",
      object(plot));
  circuit["output"] = {{"type", "string"}, {"description", "New .cir filename"}};
  add("netlist",
      "Generate or normalize a restricted .op, .tran, .ac or .dc SPICE deck, optionally saving it.",
      object(circuit));
  props["output"] = {{"type", "string"}, {"description", "Optional new .csv filename"}};
  add("bom", "Return a bill of materials from placements. Optionally write a CSV.",
      object(props, {"width", "height", "placements"}));
  props["output"] = path;
  add("pcb", "Check a 1, 2, 4, 6 or 8 layer board in mm. Generate SCAD with optional placed 3D parts.",
      object(props, {"width", "height"}));
  props["output"] = {{"type", "string"}, {"description", "Optional filename stem without extension"}};
  add("fabricate",
      "Check board and return Gerber copper, outline and Excellon drill. Optional output stem.",
      object(props, {"width", "height"}));
  return tools;
}
}  // namespace scadagent
