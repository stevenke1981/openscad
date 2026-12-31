#include "agent.h"
#include "eda/project.h"
#include "eda/enclosure.h"
#include "eda/mna.h"
#include "eda/samples.h"
#include "eda/readback.h"
#include "spice/spice.h"
#include "schematic/schematic.h"
#include "waveform/waveform.h"
#include <set>
#include <charconv>
#include <cmath>
#include <system_error>
#include <string>
#include <string_view>
#include <stdexcept>
#include <utility>

namespace scadagent::eda {
std::string bomCsv(const Json& parts)
{
  std::string csv = "Reference,Footprint,Value\r\n";
  for (const auto& part : parts) {
    for (const auto *key : {"name", "footprint", "value"}) {
      const auto& text = part.at(key).get_ref<const std::string&>();
      csv += '"';
      const auto start = text.find_first_not_of(" \t\r\n");
      if (start != std::string::npos && std::string_view("+-=@").contains(text[start])) csv += '\'';
      for (const auto ch : text) {
        if (ch == '"') csv += '"';
        csv += ch;
      }
      csv += "\",";
    }
    csv.back() = '\r';
    csv += '\n';
  }
  return csv;
}

namespace {
// Read only the generated literal parameter block. Do not evaluate any SCAD program.
Json caseParameters(std::string_view source)
{
  if (!source.starts_with("// Parametric enclosure preview"))
    throw std::invalid_argument("Use the generated case SCAD file");
  const auto end = source.find("inner_width=");
  if (end > 2048) throw std::invalid_argument("Missing case parameter block");
  source = source.substr(0, end);
  Json params = Json::object();
  for (const auto *key : {"width", "height", "depth", "wall", "base", "lid", "clearance", "headroom",
                          "radius", "standoff_height"}) {
    const auto assignment =
      (std::string_view(key) == "standoff_height" ? std::string() : std::string("case_")) + key + "=";
    const auto pos = source.find(assignment);
    if (pos == std::string_view::npos || source.find(assignment, pos + 1) != std::string_view::npos)
      throw std::invalid_argument("Expected one literal " + assignment);
    double value = 0;
    const auto parsed =
      std::from_chars(source.data() + pos + assignment.size(), source.data() + source.size(), value);
    if (parsed.ec != std::errc{} || parsed.ptr == source.data() + source.size() || *parsed.ptr != ';' ||
        !std::isfinite(value))
      throw std::invalid_argument("Expected numeric literal followed by ; for " + assignment);
    params[std::string_view(key) == "radius" ? "corner_radius" : key] = value;
  }
  return params;
}

Json manufacturing(const Json& assembly, const Json& args)
{
  const auto board = pcb(assembly);
  const auto& placements = assembly.at("placements");
  const auto& bom = board.at("bom");
  const auto& action = args.at("action");
  if (action == "pnp") return {{"csv", pnpCsv(placements)}};
  if (action == "bom") return {{"csv", bomCsv(bom)}};
  Json files;
  if (action == "verify") {
    files = args.at("artifacts");
    if (!files.contains("bom") || !files.contains("pnp"))
      throw std::invalid_argument("Require BOM and PnP for full bundle verification");
  } else {
    files = fabricate(assembly);
    if (files.contains("copper")) {
      files["copperLayers"] = Json::array({files.at("copper")});
      files.erase("copper");
    }
    files["pnp"] = pnpCsv(placements);
    files["bom"] = bomCsv(bom);
  }
  auto result = readback({{"board", board.at("expanded")},
                          {"artifacts", files},
                          {"expected", {{"bom", bom}, {"pnp", placements}}}});
  if (action == "manufacture" && result.at("valid") == true) result["artifacts"] = std::move(files);
  return result;
}

void validate(const Json& args, const std::string& action)
{
  std::set<std::string> allowed{"action", "project"};
  if (action == "create") allowed = {"action", "id", "design"};
  else if (action == "preview" || action == "apply") allowed.insert({"changes", "expectedRevision"});
  else if (action == "undo" || action == "redo") allowed.insert("expectedRevision");
  else if (action == "verify") allowed.insert("artifacts");
  else if (action == "case") allowed.insert("housing");
  else if (action == "fit") allowed.insert("caseSource");
  else if (action == "solve" || action == "csv" || action == "waveform" || action == "netlist") {
    allowed.insert({"step", "steps", "sweep", "uic"});
    if (action == "csv") allowed.insert("cursor");
  } else if (action != "inspect" && action != "schematic" && action != "pcb" && action != "pnp" &&
             action != "bom" && action != "manufacture")
    throw std::invalid_argument("Unknown EDA action. See help");
  for (const auto& [key, value] : args.items())
    if (!allowed.contains(key))
      throw std::invalid_argument(
        std::string("Unexpected field for ").append(action).append(": ").append(key));
}
}  // namespace

Json execute(const Json& args)
{
  const auto action = args.at("action").get<std::string>();
  validate(args, action);
  auto state = project(args);
  auto report = inspect(state.at("design"));
  const bool valid = report.at("valid").get<bool>();
  if (action == "create" || action == "apply" || action == "inspect" || action == "preview" ||
      action == "undo" || action == "redo") {
    if (!valid && action == "apply")
      throw std::invalid_argument("Edit rejected by connectivity/ERC/DRC. Preview for findings");
    state["valid"] = valid;
    state["report"] = std::move(report);
    state["revision"] = state.at("project").at("revision");
    return state;
  }
  Json circuit{{"components", report.at("components")}};
  if (action == "schematic") return schematic(circuit);
  if (report.at("erc").at("valid") != true || !report.at("violations").empty())
    throw std::invalid_argument("Resolve connectivity and ERC findings before analysis or export");
  for (const auto *key : {"step", "steps", "sweep", "uic"})
    if (args.contains(key)) circuit[key] = args.at(key);
  if (action == "netlist") return netlist(circuit);
  if (action == "solve" || action == "csv" || action == "waveform") {
    auto result = mna(circuit);
    if (action == "solve") return result;
    Json options{{"result", std::move(result)}};
    if (args.contains("cursor")) options["cursor"] = args.at("cursor");
    auto data = samples(options);
    if (action == "waveform") return waveform(data.at("plot"));
    return data;
  }
  if (!valid || !report.contains("assembly"))
    throw std::invalid_argument("Require PCB and clean DRC. Run inspect");
  const auto& assembly = report.at("assembly");
  if (action == "pcb") return pcb(assembly);
  if (action == "fit") {
    const auto params = caseParameters(args.at("caseSource").get_ref<const std::string&>());
    auto check = enclosure({{"board", assembly}, {"housing", params}});
    check.erase("scad");
    check["housing"] = params;
    const auto& limits = check.at("constraint_preview").at("max_board");
    if (limits.at("width") > 0 && limits.at("height") > 0 &&
        (limits.at("width") != assembly.at("width") || limits.at("height") != assembly.at("height"))) {
      Json const change{{"collection", "board"},
                        {"id", "outline"},
                        {"after", {{"width", limits.at("width")}, {"height", limits.at("height")}}}};
      check["proposal"] = {{"action", "preview"},
                           {"expectedRevision", state.at("project").at("revision")},
                           {"changes", Json::array({change})}};
    }
    return check;
  }
  if (action == "case") {
    auto result = enclosure({{"board", assembly}, {"housing", args.at("housing")}});
    if (result.at("valid") == true) {
      result.at("scad").get_ref<std::string&>() +=
        "\ntranslate(board_offset) {\n" + pcb(assembly).at("scad").get<std::string>() + "\n}\n";
    }
    return result;
  }
  return manufacturing(assembly, args);
}
}  // namespace scadagent::eda
