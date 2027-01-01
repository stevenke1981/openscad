#include "batch/project_input.h"
#include "live/live.h"
#include "batch/batch.h"
#include "command_schema.h"
#include "bsim/bsim.h"
#include "component/component.h"
#include "mechanical/model.h"
#include "agent.h"
#include "boardroute/boardroute.h"
#include "studio/studio.h"
#include "eda/project.h"
#include "eda/mna.h"
#include "eda/samples.h"
#include "drawing/drawing.h"
#include "drawing/glb.h"
#include "vendor/vendor.h"
#include "rules/rules.h"
#include "schematic/schematic.h"
#include "waveform/waveform.h"
#include <utility>
#include "footprints/footprints.h"
#include "spice/spice.h"
#include "models/models.h"
#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <ios>
#include <string>
#include <system_error>

#include <chrono>
#include <cctype>
#include <fstream>
#include <stdexcept>
#include <vector>

namespace scadagent {
namespace {
constexpr std::size_t maxSource = 1024uz * 1024;
// Official KiCad STEP models of connectors are larger than a document.
constexpr std::size_t maxModel = 8 * maxSource;

std::string filename(const Json& value, const std::string& extension)
{
  const auto name = value.get<std::string>();
  if (name.empty() || name.size() > 160 || name.front() == '.' || name.back() == '.' ||
      name.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-") !=
        std::string::npos ||
      fs::path(name).extension() != extension)
    throw std::invalid_argument("Use a flat ASCII filename with letters, digits, _ or - and extension " +
                                extension);
  auto stem = name.substr(0, name.find('.'));
  for (auto& ch : stem) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
  if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
      (stem.size() == 4 && (stem.starts_with("COM") || stem.starts_with("LPT")) &&
       std::isdigit(stem[3])))
    throw std::invalid_argument("Reserved filename");
  return name;
}

std::string readSource(const fs::path& path, std::size_t limit = maxSource)
{
  if (!fs::is_regular_file(fs::symlink_status(path)) || fs::hard_link_count(path) != 1)
    throw std::invalid_argument("Expected an existing, unlinked regular input file");
  const auto size = fs::file_size(path);
  if (size > limit)
    throw std::invalid_argument("Input file exceeds " + std::to_string(limit / maxSource) + " MiB");
  std::ifstream input(path, std::ios::binary);
  std::string text(size, '\0');
  if (!input.read(text.data(), static_cast<std::streamsize>(size)) || input.peek() != EOF)
    throw std::runtime_error("Failed to read complete input file");
  return text;
}

// Stage only in a newly created directory on the same volume. Publish new files
// with create_hard_link so a name collision never replaces another output.
struct Staging {
  fs::path dir;
  explicit Staging(const fs::path& root)
    : dir(root / (".openscad-agent-" +
                  std::to_string(std::chrono::steady_clock::now().time_since_epoch().count())))
  {
    if (!fs::create_directory(dir)) throw std::runtime_error("Cannot create temporary directory");
  }
  ~Staging()
  {
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  void write(const std::string& name, const std::string& data) const
  {
    std::ofstream out(dir / name, std::ios::binary);
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    out.close();
    if (!out) throw std::runtime_error("Failed to write temporary output");
  }
  void publish(const std::vector<std::string>& files) const
  {
    std::size_t created = 0;
    for (const auto& file : files) {
      std::error_code error;
      fs::create_hard_link(dir / file, dir.parent_path() / file, error);
      if (error) {
        while (created) {
          std::error_code cleanup;
          fs::remove(dir.parent_path() / files[--created], cleanup);
        }
        throw std::runtime_error("Cannot publish " + file + ": " + error.message());
      }
      ++created;
    }
  }
};

}  // namespace

Session::Session(const fs::path& directory, const fs::path& program, const fs::path& simulator)
{
  if (!fs::is_directory(directory)) throw std::invalid_argument("--root must be an existing directory");
  root = fs::canonical(directory);
  if (!simulator.empty()) ngspice = fs::absolute(simulator);
  if (!program.empty()) executable = fs::absolute(program);
}

Json Session::state() const
{
  return {{"revision", revision}, {"lastFile", lastFile}};
}

std::string projectBytes(const Session& session, const Json& path)
{
  return readSource(session.workspace() / filename(path, ".json"));
}
Json parseProject(const std::string& bytes)
{
  return Json::parse(bytes, [](int depth, Json::parse_event_t, Json&) {
    if (depth > 64) throw std::invalid_argument("Project nesting exceeds 64 levels");
    return true;
  });
}

Json Session::call(const std::string& name, const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("Expected a JSON object");
  const auto& schema = commandSchema(*this, name);
  for (const auto& [key, value] : args.items()) {
    if (!schema.at("properties").contains(key)) throw std::invalid_argument("Unexpected field: " + key);
  }
  for (const auto& key : schema.value("required", Json::array())) {
    if (!args.contains(key.get<std::string>()))
      throw std::invalid_argument("Required field: " + key.get<std::string>());
  }
  if (name == "batch") return evaluateBatch(*this, args.at("requests"));
  if (name == "help")
    return {{"usage",
             "openscad-agent [--root DIR] [--openscad EXE] [--ngspice EXE] COMMAND [JSON | --input "
             "FILE|-] [--output NAME]"},
            {"stream",
             "openscad-agent --root DIR stream (one read-only batch JSON object per line, one response "
             "per line)"},
            {"mcp", "openscad-agent --root DIR mcp (stdio, openscad://session)"},
            {"examples",
             {"openscad-agent doctor",
              "openscad-eda-studio",
              "openscad-eda-qt --root DIR",
              R"(openscad-agent --root DIR live '{"action":"read"}')",
              R"(openscad-agent component '{"action":"template","kind":"resistor"}' --output part.json)",
              "openscad-agent shove --input push.json",
              "openscad-agent layerchange --input via.json",
              "openscad-agent boardroute --input board.json",
              "openscad-agent pairroute --input pairroute.json",
              "openscad-agent pairroute --input vias.json",
              "openscad-agent cam --input cam.json",
              "openscad-agent powerboard --input powerboard.json",
              "openscad-agent powerboard --input powerboard-b.json",
              "openscad-agent filterboard --input filterboard.json",
              "openscad-agent wholeboard --input wholeboard.json",
              "openscad-agent partition --input partition.json",
              "openscad-agent bga --input bga.json",
              "openscad-agent multigpu --input multigpu.json",
              "openscad-agent motion --input motion.json",
              "openscad-agent gpufdtd --input gpufdtd.json",
              "openscad-agent sparsefem --input sparsefem.json",
              "openscad-agent bsimdc --input bsimdc.json",
              "openscad-agent foundry --input foundry.json",
              "openscad-agent globalroute --input globalroute.json",
              "openscad-agent x2 --input x2.json",
              "openscad-agent dfm --input dfm.json",
              "openscad-agent ecadfit --input ecadfit.json",
              "openscad-agent fdtd --input fdtd.json",
              "openscad-agent fem --input fem.json",
              "openscad-agent boardem --input boardem.json",
              "openscad-agent mos --input mos.json",
              "openscad-agent process --input process.json",
              "openscad-agent fanout --input fanout.json",
              "openscad-agent planes --input planes.json",
              "openscad-agent finish --input finish.json",
              "openscad-agent maxwell --input maxwell.json",
              "openscad-agent compact --input compact.json",
              "openscad-agent pdk --input pdk.json",
              "openscad-agent hdi --input hdi.json",
              "openscad-agent escape --input escape.json",
              "openscad-agent zones --input zones.json",
              "openscad-agent stackup --input stackup.json",
              "openscad-agent delay --input delay.json",
              "openscad-agent field --input field.json",
              "openscad-agent dense --input dense.json",
              "openscad-agent bsim --input bsim.json",
              "openscad-agent copper --input copper.json",
              "openscad-agent meander --input meander.json",
              "openscad-agent impedance --input impedance.json",
              "openscad-agent reroute --input reroute.json",
              "openscad-agent subckt --input vendor.lib",
              "openscad-agent assembly --input board-assembly.json",
              "openscad-agent batch --input batch.json",
              "openscad-agent diffpair --input pair.json",
              R"(openscad-agent device '{"action":"list"}')",
              R"(openscad-agent precision '{"action":"list"}')",
              R"(openscad-agent --root DIR scope '{"action":"read"}')",
              "openscad-agent autoroute --input auto.json",
              "openscad-agent transient --input mos.json",
              "openscad-agent studio --output divider.json",
              R"(openscad-agent editor '{"action":"view","path":"divider.json"}')",
              R"(openscad-agent routing '{"action":"view","path":"divider.json"}')",
              "openscad-agent catalog",
              "openscad-agent nonlinear --input nonlinear.json",
              R"(openscad-agent mechanical '{"action":"status"}')",
              "openscad-agent pcb --input divider.json --output board.scad",
              "openscad-agent simulate --input divider.json",
              "openscad-agent models",
              "openscad-agent footprints",
              "openscad-agent spice --input diode.cir",
              "openscad-agent bom --input assembly.json --output parts.csv",
              "openscad-agent vendors",
              "openscad-agent erc --input assembly.json",
              "openscad-agent drc --input multilayer.json",
              "openscad-agent schematic --input assembly.json --output divider.svg",
              "openscad-agent waveform --input ac.json --output bode.html",
              "openscad-agent eda --input eda-create.json --output divider.eda.json",
              "openscad-agent mna --input ac.json",
              R"(openscad-agent drawing '{"path":"motor.scad","output":"motor.svg"}')"}},
            {"limits",
             "Trusted single-writer workspace. One top layer or 2/4/6/8 copper layers. simulate uses "
             "R/C/I/V. spice "
             "uses ngspice op/tran/ac/dc with R/C/L/I/V/D/Q/M/X and checked "
             "models. Physical pinMap is one-based."},
            {"tools", catalogSchemas(*this)}};
  if (name == "state") return state();
  std::error_code ec;
  const bool ready = !executable.empty() && fs::is_regular_file(executable, ec);
  if (name == "doctor") {
    std::string status = "Set --openscad or OPENSCAD_BIN to an OpenSCAD executable";
    bool passed = false;
    if (ready) {
      try {
        const Staging probe(root);
        probe.write("probe.scad", "cube(1);\n");
        render(executable, probe.dir / "probe.scad", probe.dir / "probe.csg");
        passed = true;
        status = "CSG export succeeded";
      } catch (const std::exception& e) {
        status = e.what();
      }
    }
    Json projection{{"status", "Pass requireDrawing=true to test a complete sheet"}, {"stl", true}};
    const bool requireDrawing = args.value("requireDrawing", false);
    if (requireDrawing) {
      try {
        if (!ready)
          throw std::runtime_error("Configure OpenSCAD to export SCAD. Existing STL works offline");
        const Staging probe(root);
        probe.write("part.scad", "cube([2,3,4]);");
        render(executable, probe.dir / "part.scad", probe.dir / "part.stl");
        const auto sheet = drawing(probe.dir / "part.stl", Json::object());
        if (sheet.at("views").size() != 10 || sheet.at("size") != Json::array({2, 3, 4}))
          throw std::runtime_error("Unexpected projection probe result");
        projection = {{"ok", true}, {"stl", true}, {"status", "SCAD to STL and ten SVG views verified"}};
      } catch (const std::exception& e) {
        projection["ok"] = false;
        projection["status"] = e.what();
      }
    }
    Json sp{{"ok", false}, {"status", "Set --ngspice or NGSPICE_BIN to the console executable"}};
    if (!ngspice.empty()) {
      try {
        const Staging probe(root);
        const auto sample =
          spice(importSpice("probe\nV1 in 0 1\nR1 in 0 1k\n.op\n.end\n"), ngspice, probe.dir);
        if (sample.at("voltages").at("in") != 1.0) throw std::runtime_error("Expected 1 V from probe");
        sp = {{"ok", true}, {"status", "1 V operating point verified"}};
      } catch (const std::exception& e) {
        sp["status"] = e.what();
      }
    }
    const auto modelCount = models(Json::object()).at("models").size();
    const auto packageCount = footprints(Json::object()).at("footprints").size();
    auto modules = diagnoseElectronics();
    try {
      auto input = studio::engineeringExample("bsim");
      const bool available = sp.at("ok").get<bool>();
      if (!available) input = {{"action", "inspect"}, {"model", input.at("model")}};
      const Staging scratch(root);
      const auto out = eda::bsim(input, ngspice, scratch.dir);
      if (!out.contains("model") || (available && out.at("samples").empty()))
        throw std::runtime_error("BSIM probe failed");
      modules["bsim"] = {{"ok", true},
                         {"backendAvailable", available},
                         {"probe", available ? "ngspice Id vs Vgs" : "card parsing only"}};
    } catch (const std::exception& e) {
      modules["bsim"] = {{"ok", false}, {"error", e.what()}};
      modules["ok"] = false;
    }
    try {
      const Json job{{"name", "impedance"}, {"arguments", studio::engineeringExample("impedance")}};
      const auto batch = evaluateBatch(*this, Json::array({job, job}));
      if (batch.at("valid") != true || batch.at("results")[0] != batch.at("results")[1])
        throw std::runtime_error("Inconsistent batch evaluation");
      modules["batch"] = {{"ok", true}};
    } catch (const std::exception& e) {
      modules["batch"] = {{"ok", false}, {"error", e.what()}};
      modules["ok"] = false;
    }
    try {
      const Staging scratch(root);
      const auto demo = live::execute(scratch.dir, {{"action", "read"}});
      if (live::snapshot(scratch.dir) != demo.at("project"))
        throw std::runtime_error("Live roundtrip mismatch");
      modules["live"] = {{"ok", true}, {"resource", "openscad://live"}};
    } catch (const std::exception& e) {
      modules["live"] = {{"ok", false}, {"error", e.what()}};
      modules["ok"] = false;
    }
    try {
      const Staging scratch(root);
      const auto test = Json::parse(
        R"json({"action":"publish","expectedRevision":0,"signal":"V(a)","result":{"analysis":"tran","samples":[{"time":0,"voltages":{"a":0},"currents":{}},{"time":1,"voltages":{"a":1},"currents":{}}]}})json");
      if (live::scope(scratch.dir, test).at("cursor").at("value") != 0)
        throw std::runtime_error("Scope cursor mismatch");
      modules["scope"] = {{"ok", true}, {"resource", "openscad://scope"}};
    } catch (const std::exception& e) {
      modules["scope"] = {{"ok", false}, {"error", e.what()}};
      modules["ok"] = false;
    }
#ifdef SCADAGENT_QT_BUILT
    modules["qt"] = {{"built", true},
                     {"hostOption", "ENABLE_EDA_STUDIO"},
                     {"plugin", "openscad-eda-panel"},
                     {"views", {"Schematic", "Board", "Waves", "Engineering"}},
                     {"probe", "openscad-eda-qt --root DIR --screenshot preview.png"}};
#else
    modules["qt"] = {{"built", false}, {"option", "OPENSCAD_AGENT_QT"}};
#endif
    return {{"ok", passed && (!requireDrawing || projection.at("ok").get<bool>()) && modelCount &&
                     packageCount && modules.at("ok").get<bool>() &&
                     (!args.value("requireSpice", false) || sp.at("ok").get<bool>())},
            {"ngspice", sp},
            {"drawing", projection},
            {"electronics", modules},
            {"models", modelCount},
            {"footprints", packageCount},
            {"geometry", geometryBackend()},
            {"renderer", status},
            {"workspace", "existing directory"},
            {"simulation", {"DC", "RC transient"}},
            {"spiceAnalyses", {"op", "tran", "ac", "dc"}},
            {"protocol", "MCP stdio"}};
  }
  const auto changed = [&](const std::string& file) {
    ++revision;
    lastFile = file;
  };
  const auto save = [&](const std::string& extension, const std::string& bytes) {
    const auto file = filename(args.at("output"), extension);
    const Staging stage(root);
    stage.write(file, bytes);
    stage.publish({file});
    changed(file);
    return file;
  };
  if (name == "vendors") {
    if (!args.contains("card")) return vendorModels(args);
    if (args.size() != 1) throw std::invalid_argument("Provide only card for a local model");
    return {{"model", parseVendor(args.at("card").get<std::string>())}, {"scope", "local input only"}};
  }
  if (name == "erc") return erc(args);
  if (name == "drc") {
    auto checked = args;
    if (!checked.contains("rules")) checked["rules"] = Json::object();
    auto report = pcb(checked);
    report.erase("scad");
    report.erase("expanded");
    return report;
  }
  const auto document = [&](Json result, const char *field, const char *extension) {
    if (args.contains("output")) {
      result["output"] = save(extension, result.at(field).get_ref<const std::string&>());
      result.erase(field);
    }
    return result;
  };
  const auto publishFabrication = [&](const Json& files) -> Json {
    const auto base = filename(args.at("output"), "");
    std::vector<std::string> names;
    const Staging stage(root);
    const auto publish = [&](const std::string& suffix, const Json& bytes) {
      names.push_back(base + suffix);
      stage.write(names.back(), bytes.get_ref<const std::string&>());
    };
    if (files.contains("copperLayers")) {
      const auto& layers = files.at("copperLayers");
      for (std::size_t i = 0; i < layers.size(); ++i) {
        const std::string suffix =
          i == 0 ? ".gtl" : (i + 1 == layers.size() ? ".gbl" : ".g" + std::to_string(i + 1));
        publish(suffix, layers.at(i));
      }
    } else publish(".gtl", files.at("copper"));
    publish(".gko", files.at("outline"));
    publish(".drl", files.at("drill"));
    if (files.contains("drillUnplated")) publish("-NPTH.drl", files.at("drillUnplated"));
    if (files.contains("drillLayers")) {
      for (const auto& span : files.at("drillLayers")) {
        publish(".L" + std::to_string(span.at("fromLayer").get<int>()) + "-L" +
                  std::to_string(span.at("toLayer").get<int>()) + ".drl",
                span.at("data"));
      }
    }
    if (files.contains("bom")) publish(".bom.csv", files.at("bom"));
    if (files.contains("pnp")) publish(".pnp.csv", files.at("pnp"));
    stage.publish(names);
    changed(names.front());
    return {{"files", names}};
  };
  if (name == "mna" || name == "samples") {
    auto input = args;
    input.erase("output");
    if (name == "samples") return document(eda::samples(input), "csv", ".csv");
    auto result = eda::mna(input);
    if (args.contains("output")) result["output"] = save(".json", result.dump() + "\n");
    return result;
  }
  if (name == "scope") {
    auto channel = live::scope(root, args);
    if (channel.is_null()) return {{"revision", 0}, {"empty", true}};
    return channel;
  }
  if (name == "live") return live::execute(root, args);
  if (name == "component") {
    auto request = args;
    request.erase("output");
    const auto inlineFile = [&](const char *from, const char *to, const char *extension) {
      if (!request.contains(from)) return;
      if (request.contains(to))
        throw std::invalid_argument(std::string("Choose ").append(from).append(" or ").append(to));
      request[to] = readSource(root / filename(request.at(from), extension));
      request.erase(from);
    };
    inlineFile("libraryPath", "symbolLibrary", ".kicad_sym");
    inlineFile("footprintPath", "footprint", ".kicad_mod");
    if (request.contains("path")) {
      if (request.contains("component")) throw std::invalid_argument("Choose path or component");
      request["component"] = parseProject(readSource(root / filename(request.at("path"), ".json")));
      request.erase("path");
    }
    Json result;
    if (request.value("action", "") == "body") {
      const auto model = request.value("modelPath", "");
      const auto ext = fs::path(model).extension().string();
      std::string kind = ext;
      for (auto& c : kind) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      if (kind != ".step" && kind != ".stp" && kind != ".stl")
        throw std::invalid_argument("body needs modelPath ending in .step, .stp or .stl");
      result = eda::modelMesh(request, readSource(root / filename(model, ext), maxModel));
    } else {
      result = component::execute(request);
    }
    if (!args.contains("output")) return result;
    if (request.at("action") == "body") {
      result["output"] = save(".json", result.at("mesh").dump() + "\n");
      result.erase("mesh");
      return result;
    }
    if (request.at("action") != "export") {
      if (!result.contains("component")) throw std::invalid_argument("check has no file to publish");
      result["output"] = save(".json", result.at("component").dump(2) + "\n");
      return result;
    }
    if (result.at("valid") != true)
      throw std::invalid_argument("Fix the component before export: " + result.at("violations").dump());
    const auto base = filename(args.at("output"), "");
    std::vector<std::string> names;
    const Staging stage(root);
    for (const auto& [field, extension] :
         {std::pair{"symbolLibrary", ".kicad_sym"}, std::pair{"footprint", ".kicad_mod"}}) {
      if (!result.contains(field)) continue;
      names.push_back(base + extension);
      stage.write(names.back(), result.at(field).get_ref<const std::string&>());
      result.erase(field);
    }
    stage.publish(names);
    changed(names.front());
    result["files"] = names;
    return result;
  }
  if (name == "bsim") {
    auto request = args;
    request.erase("output");
    if (request.contains("path")) {
      if (request.contains("model")) throw std::invalid_argument("Choose model or path");
      const auto ext = fs::path(request.at("path").get<std::string>()).extension().string();
      if (ext != ".lib" && ext != ".mod" && ext != ".sp" && ext != ".cir" && ext != ".spice")
        throw std::invalid_argument("Use a single BSIM card in .lib, .mod, .sp, .cir or .spice");
      request["model"] = {{"card", readSource(root / filename(request.at("path"), ext))}};
      request.erase("path");
    }
    Json result;
    if (request.at("action") == "inspect") result = eda::bsim(request, {}, {});
    else {
      const Staging scratch(root);
      result = eda::bsim(request, ngspice, scratch.dir);
    }
    if (args.contains("output")) result["output"] = save(".json", result.dump() + "\n");
    return result;
  }
  if (name == "powerboard" || name == "filterboard" || name == "partition" || name == "wholeboard" ||
      name == "cam" || name == "bga" || name == "multigpu" || name == "gpufdtd" || name == "sparsefem" ||
      name == "bsimdc" || name == "foundry" || name == "globalroute" || name == "x2" || name == "dfm" ||
      name == "fdtd" || name == "fem" || name == "boardem" || name == "mos" || name == "process" ||
      (name == "motion" || name == "ecadfit") || name == "fanout" || name == "planes" ||
      name == "finish" || name == "maxwell" || name == "compact" || name == "pdk" || name == "hdi" ||
      name == "escape" || name == "zones" || name == "stackup" || name == "dense" || name == "copper" ||
      name == "field" || name == "delay" || name == "pairroute" || name == "meander" ||
      name == "impedance" || name == "reroute" || name == "subckt" || name == "assembly" ||
      name == "boardroute" || name == "diffpair" || name == "precision" || name == "device" ||
      name == "transient" || name == "shove" || name == "layerchange" || name == "autoroute" ||
      name == "eda" || name == "studio" || name == "editor" || name == "routing" || name == "catalog" ||
      name == "mechanical" || name == "nonlinear") {
    auto request = args;
    request.erase("output");
    if (name == "cam" && request.contains("path")) {
      if (request.contains("gerber")) throw std::invalid_argument("Choose inline Gerber or .gbr path");
      request["gerber"] = readSource(root / filename(request.at("path"), ".gbr"));
      request.erase("path");
    }
    if ((name == "process" || name == "pdk") && request.contains("path")) {
      if (request.contains("card")) throw std::invalid_argument("Choose inline PDK card or path");
      request["card"] = readSource(root / filename(request.at("path"), ".lib"));
      request.erase("path");
    }
    if (((name == "motion" || name == "ecadfit") || name == "finish" || name == "stackup") &&
        request.contains("housingPath")) {
      if (request.contains("housingStep"))
        throw std::invalid_argument("Choose housingStep or housingPath");
      request["housingStep"] = readSource(root / filename(request.at("housingPath"), ".step"));
      request.erase("housingPath");
    }
    if ((name == "motion" || name == "ecadfit") && request.contains("parts")) {
      std::size_t total = 0;
      for (auto& part : request.at("parts")) {
        if (!part.contains("path")) continue;
        if (part.contains("step") || part.contains("box"))
          throw std::invalid_argument("Choose part path, step or box");
        auto body = readSource(root / filename(part.at("path"), ".step"));
        total += body.size();
        if (total > 8 * maxSource) throw std::invalid_argument("Reduce combined STEP files below 8 MiB");
        part["step"] = std::move(body);
        part.erase("path");
      }
    }
    if (name == "subckt" && request.contains("path")) {
      if (request.contains("text")) throw std::invalid_argument("Choose path or inline SPICE text");
      const auto ext = fs::path(request.at("path").get<std::string>()).extension().string();
      if (ext != ".lib" && ext != ".sub" && ext != ".cir" && ext != ".spice" && ext != ".sp")
        throw std::invalid_argument("Use a flat .lib, .sub, .cir, .sp or .spice filename");
      request["text"] = readSource(root / filename(request.at("path"), ext));
      request.erase("path");
    }
    if (request.contains("path")) {
      if (request.contains("project")) throw std::invalid_argument("Choose path or inline project");
      request["project"] = parseProject(projectBytes(*this, request.at("path")));
      request.erase("path");
    }
    if (name != "eda") {
      if (request.contains("libraryPath")) {
        if (request.contains("library")) throw std::invalid_argument("Choose libraryPath or library");
        request["library"] =
          Json::parse(readSource(root / filename(request.at("libraryPath"), ".json")),
                      [](int depth, Json::parse_event_t, Json&) {
                        if (depth > 64) throw std::invalid_argument("Library nesting exceeds 64 levels");
                        return true;
                      });
        request.erase("libraryPath");
      }
      auto result = studio::dispatch({{"tool", name}, {"arguments", request}});
      if (!args.contains("output")) return result;
      if (name == "x2" || name == "planes" || name == "zones") {
        if (!result.value("valid", false) || !result.contains("gerber"))
          throw std::invalid_argument("No valid copper layer to export");
        return document(std::move(result), "gerber", ".gbr");
      }
      if ((name == "motion" || name == "ecadfit") || name == "finish" || name == "stackup" ||
          name == "mechanical" || name == "precision" || name == "assembly" || name == "copper") {
        if (!result.value("valid", false) || !result.contains("step"))
          throw std::invalid_argument("Require clean mechanical fit and stepRoundtrip for STEP output");
        return document(std::move(result), "step", ".step");
      }
      if (name == "powerboard" || name == "filterboard" || name == "partition" || name == "wholeboard" ||
          name == "cam" || name == "bga" || name == "multigpu" || name == "gpufdtd" ||
          name == "sparsefem" || name == "bsimdc" || name == "foundry" || name == "globalroute" ||
          name == "x2" || name == "dfm" || name == "fdtd" || name == "fem" || name == "boardem" ||
          name == "mos" || name == "process" || name == "fanout" || name == "nonlinear" ||
          name == "transient" || name == "device" || name == "subckt" || name == "impedance" ||
          name == "field" || name == "compact" || name == "maxwell" || name == "pdk" ||
          name == "escape") {
        result["output"] = save(".json", result.dump() + "\n");
        return result;
      }
      if (name == "catalog") {
        if (request.value("action", "list") == "instantiate" ||
            request.value("action", "list") == "search")
          throw std::invalid_argument("Publish list, upsert or remove only");
        result["output"] = save(".json", result.at("library").dump() + "\n");
        return result;
      }
      if (name != "studio" && request.at("action") != "apply")
        throw std::invalid_argument("Only apply can publish an edit");
      if (!result.value("valid", true))
        throw std::invalid_argument("Resolve routing conflicts before publishing");
      result["output"] = save(".json", result.at("project").dump() + "\n");
      result.erase("project");
      return result;
    }
    if (request.contains("componentPath")) {
      if (request.contains("component"))
        throw std::invalid_argument("Choose component or componentPath");
      request["component"] =
        parseProject(readSource(root / filename(request.at("componentPath"), ".json")));
      request.erase("componentPath");
    }
    if (request.contains("casePath")) {
      request["caseSource"] = readSource(root / filename(request.at("casePath"), ".scad"));
      request.erase("casePath");
    }
    auto result = request.at("action") == "place" ? eda::placeComponent(request) : eda::execute(request);
    if (!args.contains("output")) return result;
    const auto& action = request.at("action");
    if (action == "preview" || action == "place" || action == "inspect" || action == "fit" ||
        action == "verify")
      throw std::invalid_argument("Read-only EDA action cannot publish");
    if (action == "create" || action == "apply" || action == "undo" || action == "redo") {
      result["output"] = save(".json", result.at("project").dump() + "\n");
      result.erase("project");
      return result;
    }
    if (!result.value("valid", true)) throw std::invalid_argument("Resolve EDA conflicts before export");
    const auto out = args.at("output").get<std::string>();
    if (action == "manufacture" && !out.ends_with(".json")) {
      auto saved = publishFabrication(result.at("artifacts"));
      saved["checks"] = result.at("checks");
      saved["valid"] = true;
      return saved;
    }
    if ((action == "pcb" || action == "case") && out.ends_with(".glb")) {
      if (!ready) throw std::runtime_error("Configure OpenSCAD for GLB preview");
      (void)filename(args.at("output"), ".glb");
      const Staging stage(root);
      stage.write("assembly.scad", result.at("scad").get_ref<const std::string&>());
      const auto rendered = render(executable, stage.dir / "assembly.scad", stage.dir / "preview.stl");
      const auto top =
        action == "pcb" && result.contains("expanded") && !result.at("expanded").contains("layers")
          ? result.at("expanded").value("thickness", 1.6)
          : 0.0;
      const auto path = save(".glb", draft::glb(stage.dir / "preview.stl", top));
      return {{"output", path},
              {"units", "m"},
              {"origin", "bounding-box center"},
              {"previewOnly", true},
              {"diagnostics", rendered.at("diagnostics")}};
    }
    if (action == "pcb" || action == "case") return document(std::move(result), "scad", ".scad");
    if (action == "schematic") return document(std::move(result), "svg", ".svg");
    if (action == "netlist") return document(std::move(result), "netlist", ".cir");
    if (action == "waveform") return document(std::move(result), "html", ".html");
    if (action == "csv" || action == "pnp" || action == "bom")
      return document(std::move(result), "csv", ".csv");
    result["output"] = save(".json", result.dump() + "\n");
    return result;
  }
  if (name == "schematic") {
    auto result = schematic(args);
    result["erc"] = erc(args);
    return document(std::move(result), "svg", ".svg");
  }
  if (name == "waveform") {
    Json plot = args;
    plot.erase("output");
    if (!plot.contains("samples")) {
      auto circuit = plot;
      circuit.erase("signals");
      circuit.erase("title");
      plot = call("spice", circuit);
      for (const auto *field : {"signals", "title"})
        if (args.contains(field)) plot[field] = args.at(field);
    } else if (plot.contains("components") || plot.contains("netlist")) {
      throw std::invalid_argument("Pass samples or a circuit, not both");
    }
    return document(waveform(plot), "html", ".html");
  }
  if (name == "models") return models(args);
  if (name == "footprints") return footprints(args);
  if (name == "bom") {
    const auto assembly = place(args);
    if (assembly.at("bom").empty()) throw std::invalid_argument("BOM requires placements");
    Json result{{"bom", assembly.at("bom")}, {"violations", assembly.at("violations")}};
    if (args.contains("output")) result["output"] = save(".csv", eda::bomCsv(result.at("bom")));
    return result;
  }
  const bool hasBoard = args.contains("width") || args.contains("height") || args.contains("pads") ||
                        args.contains("traces") || args.contains("placements") ||
                        args.contains("thickness") || args.contains("clearance") ||
                        args.contains("layers") || args.contains("vias") || args.contains("planes") ||
                        args.contains("rules");
  if (name == "spice" || name == "netlist") {
    if (args.contains("netlist") && args.size() != 1uz + args.count("output") + args.count("title"))
      throw std::invalid_argument("Use either a SPICE netlist or structured circuit fields");
    if (hasBoard) {
      const auto board = pcb(args);
      if (!board.at("valid").get<bool>())
        throw std::invalid_argument("PCB validation failed: " + board.at("violations").front().dump());
    }
    Json circuit = Json::object();
    if (args.contains("netlist")) circuit = importSpice(args.at("netlist").get<std::string>());
    else
      for (const auto *field : {"components", "step", "steps", "uic", "sweep"})
        if (args.contains(field)) circuit[field] = args.at(field);
    if (name == "netlist") {
      auto result = netlist(circuit);
      if (args.contains("output")) result["output"] = save(".cir", result.at("netlist"));
      return result;
    }
    const Staging stage(root);
    auto result = spice(circuit, ngspice, stage.dir);
    result["boardChecked"] = hasBoard;
    return result;
  }
  if (name == "simulate") {
    for (const auto& part : args.at("components"))
      for (const auto *key : {"ac", "waveform", "phase", "model", "modelCard"})
        if (part.contains(key))
          throw std::invalid_argument("Use spice for source waveforms or device models");
  }
  if (name == "simulate" || name == "pcb" || name == "fabricate") {
    if (name == "simulate" && !hasBoard) return simulate(args);
    if (name == "fabricate") {
      Json files = fabricate(args);
      if (!args.contains("output")) return files;
      return publishFabrication(files);
    }
    Json board = pcb(args);
    if (!board.at("valid").get<bool>() && (name != "pcb" || args.contains("output")))
      throw std::invalid_argument("PCB validation failed: " + board.at("violations").front().dump());
    if (name == "simulate") {
      auto result = simulate(args);
      result["boardChecked"] = true;
      return result;
    }
    if (args.contains("output")) {
      const auto file = filename(args.at("output"), ".scad");
      const Staging stage(root);
      stage.write(file, board.at("scad"));
      stage.publish({file});
      changed(file);
      board.erase("scad");
      board["output"] = file;
    }
    return board;
  }
  if (name == "drawing") {
    const bool stl = args.at("path").get<std::string>().ends_with(".stl");
    const auto input = filename(args.at("path"), stl ? ".stl" : ".scad");
    if (args.contains("output")) {
      const auto output = filename(args.at("output"), ".svg");
      if (fs::symlink_status(root / output).type() != fs::file_type::not_found)
        throw std::invalid_argument("Output already exists");
    }
    if (stl) return document(drawing(root / input, args), "svg", ".svg");
    if (!ready) throw std::runtime_error("Configure OpenSCAD for SCAD input or supply an STL");
    (void)readSource(root / input);
    const Staging stage(root);
    const auto mesh = stage.dir / "model.stl";
    const auto exported = render(executable, root / input, mesh);
    auto sheet = drawing(mesh, args);
    sheet["diagnostics"] = exported.at("diagnostics");
    return document(std::move(sheet), "svg", ".svg");
  }
  const auto file = filename(args.at("path"), ".scad");
  if (name == "read") return {{"path", file}, {"scad", readSource(root / file)}};
  const Staging stage(root);
  if (name == "render") {
    if (!ready) throw std::runtime_error("Renderer unavailable. Run doctor");
    const auto ext = fs::path(args.at("output").get<std::string>()).extension().string();
    const auto output = filename(args.at("output"), ext);
    if (fs::symlink_status(root / output).type() != fs::file_type::not_found)
      throw std::invalid_argument("Output already exists");
    (void)readSource(root / file);
    auto result = render(executable, root / file, stage.dir / output);
    if (ext == ".echo") {
      const auto echo = readSource(stage.dir / output);
      if (echo.starts_with("ERROR:") || echo.contains("\nERROR:"))
        throw std::runtime_error("OpenSCAD echo failed: " + echo);
      result["echo"] = echo;
    }
    stage.publish({output});
    changed(output);
    result["output"] = output;
    return result;
  }
  const auto source = args.at("scad").get<std::string>();
  if (source.size() > maxSource || source.contains('\0'))
    throw std::invalid_argument("Invalid SCAD source");
  stage.write(file, source);
  if (name == "update") {
    if (readSource(root / file) != args.at("expected").get<std::string>())
      throw std::invalid_argument("Source changed. Read it again before updating");
    fs::rename(stage.dir / file, root / file);
  } else stage.publish({file});
  changed(file);
  return state();
}
}  // namespace scadagent
