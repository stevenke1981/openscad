#include "bsim.h"

#include "../advanced/solver.h"
#include "agent.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

namespace scadagent::eda {
namespace {

constexpr std::size_t kMaxCardBytes = 64uz * 1024;
constexpr std::size_t kMaxCardLine = 4096;
constexpr std::size_t kMaxParameters = 256;
constexpr std::size_t kMaxWarnings = 128;
constexpr std::size_t kMaxSamples = 2001;
constexpr double kMaxBias = 100.0;
constexpr double kMaxDimension = 0.1;

std::string lower(std::string value)
{
  for (char& c : value)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return value;
}

std::string upper(std::string value)
{
  for (char& c : value)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return value;
}

std::string_view trim(std::string_view text)
{
  while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r'))
    text.remove_prefix(1);
  while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r'))
    text.remove_suffix(1);
  return text;
}

bool safeName(std::string_view text)
{
  if (text.empty() || text.size() > 64) return false;
  for (std::size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' ||
          (i > 0 && c >= '0' && c <= '9')))
      return false;
  }
  return true;
}

std::vector<std::string> splitWords(std::string_view text)
{
  std::vector<std::string> result;
  for (std::size_t i = 0; i < text.size();) {
    while (i < text.size() && (text[i] == ' ' || text[i] == '\t')) ++i;
    if (i == text.size()) break;
    const std::size_t start = i;
    while (i < text.size() && text[i] != ' ' && text[i] != '\t') ++i;
    result.emplace_back(text.substr(start, i - start));
  }
  return result;
}

double number(std::string_view text)
{
  if (!text.empty() && text.front() == '+') text.remove_prefix(1);
  double value = 0;
  auto const parsed =
    std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::general);
  if (parsed.ec != std::errc{} || !std::isfinite(value))
    throw std::invalid_argument("model parameter must be a finite SPICE number");
  const std::string suffix = lower(std::string(parsed.ptr, text.data() + text.size()));
  double scale = 1.0;
  if (suffix.empty()) scale = 1;
  else if (suffix == "t") scale = 1e12;
  else if (suffix == "g") scale = 1e9;
  else if (suffix == "meg") scale = 1e6;
  else if (suffix == "k") scale = 1e3;
  else if (suffix == "m") scale = 1e-3;
  else if (suffix == "u") scale = 1e-6;
  else if (suffix == "n") scale = 1e-9;
  else if (suffix == "p") scale = 1e-12;
  else if (suffix == "f") scale = 1e-15;
  else throw std::invalid_argument("model parameter has an unsupported numeric suffix");
  value *= scale;
  if (!std::isfinite(value)) throw std::invalid_argument("model parameter overflows its numeric range");
  return value;
}

std::string format(double value)
{
  char buffer[64];
  auto [end, error] =
    std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general, 17);
  if (error != std::errc{}) throw std::invalid_argument("cannot normalize model number");
  return {buffer, end};
}

struct Model {
  std::string name;
  std::string type;
  int level = 0;
  std::string version;
  std::map<std::string, double> parameters;
  std::vector<std::string> warnings;
};

const std::set<std::string>& supportedParameters()
{
  static const std::set<std::string> values = {
    "a0",       "a1",       "a2",       "ags",      "alpha0",   "alpha1",  "at",        "b0",
    "b1",       "beta0",    "bigb",     "binunit",  "bv",       "bvd",     "bvs",       "capmod",
    "cdsc",     "cdscb",    "cdscd",    "cf",       "cgbo",     "cgdo",    "cgdl",      "cgso",
    "cgsl",     "ckappa",   "clc",      "cle",      "delta",    "dmcg",    "dmci",      "dmdg",
    "dmdg",     "dmdg",     "dmci",     "dsub",     "dvt0",     "dvt0w",   "dvt1",      "dvt1w",
    "dvt2",     "dvt2w",    "dwc",      "dwg",      "dwb",      "elm",     "eta0",      "etab",
    "fbjtii",   "ijthdfwd", "ijthsfwd", "ijthdrev", "ijthsrev", "js",      "jssw",      "jsswg",
    "k1",       "k1w1",     "k1w2",     "k2",       "k3",       "k3b",     "keta",      "kt1",
    "kt1l",     "kt2",      "ku0",      "kvth0",    "l",        "lint",    "ll",        "llc",
    "lln",      "lw",       "lwc",      "lwn",      "lwlc",     "mjsw",    "mjswg",     "mjd",
    "mjs",      "minv",     "moin",     "n",        "nch",      "nfactor", "ngate",     "nlx",
    "noff",     "nsub",     "ntnoi",    "pclm",     "pdibl1",   "pdibl2",  "pdiblc1",   "pdiblc2",
    "pdiblcb",  "pdits",    "pditsd",   "pditsl",   "pscbe1",   "pscbe2",  "psub",      "ptwg",
    "ptwgt",    "pvag",     "rdsw",     "rdw",      "rsw",      "rsh",     "rshg",      "rshb",
    "rshd",     "rshs",     "saref",    "sbref",    "sc",       "scref",   "ss",        "t",
    "tcj",      "tcjsw",    "tcjswg",   "tnom",     "tox",      "toxm",    "toxe",      "toxref",
    "u0",       "ua",       "ua1",      "ub",       "ub1",      "uc",      "uc1",       "ud",
    "ute",      "u0",       "vbm",      "vfb",      "voff",     "voffl",   "vsat",      "vth0",
    "w",        "w0",       "wint",     "wlc",      "wr",       "xj",      "xpart",     "xt",
    "xti",      "xtis",     "xtid",     "xtss",     "xtsd",     "xtssw",   "xtsswg",    "aigbacc",
    "aigbinv",  "bigbacc",  "bigbinv",  "cigbacc",  "cigbinv",  "eigbinv", "epsrox",    "gidlmod",
    "igcmod",   "igbmod",   "jss",      "jsd",      "jsws",     "jswd",    "jswgs",     "jswgd",
    "lpe0",     "lpeb",     "moin",     "noia",     "noib",     "noic",    "oxideedge", "rbodymod",
    "rgatemod", "rgeomod",  "tnoimod",  "xgw",      "xgl",      "voffcv",  "acde",      "mstar",
    "clc",      "cle",      "ckappas",  "ckappad",  "cgso",     "cgdo",    "cgbo"};
  return values;
}

bool safeVersion(std::string_view version)
{
  if (version.empty() || version.size() > 16) return false;
  bool digit = false;
  for (char const c : version) {
    if (c >= '0' && c <= '9') digit = true;
    else if (c == '.') {
      if (!digit) return false;
      digit = false;
    } else return false;
  }
  return digit;
}

Model parseModel(const Json& input)
{
  if (!input.is_object() || input.size() != 1 || !input.contains("card") || !input["card"].is_string())
    throw std::invalid_argument("model must contain only a string 'card'");
  const std::string source = input["card"].get<std::string>();
  if (source.empty() || source.size() > kMaxCardBytes || source.find('\0') != std::string::npos)
    throw std::invalid_argument("model card must contain 1..65536 text bytes");
  std::vector<std::string> statements;
  std::size_t start = 0;
  while (start <= source.size()) {
    const std::size_t end = source.find('\n', start);
    std::string line =
      std::string(source.substr(start, end == std::string::npos ? source.size() - start : end - start));
    if (line.size() > kMaxCardLine) throw std::invalid_argument("model card line exceeds 4096 bytes");
    const auto dollar = line.find('$');
    if (dollar != std::string::npos) line.resize(dollar);
    const std::string_view content = trim(line);
    if (!content.empty() && content.front() != '*') {
      if (content.front() == '+') {
        if (statements.empty()) throw std::invalid_argument("model continuation has no .model line");
        statements.back() += ' ';
        statements.back() += trim(content.substr(1));
      } else statements.emplace_back(content);
    }
    if (end == std::string::npos) break;
    start = end + 1;
  }
  if (statements.size() != 1)
    throw std::invalid_argument("model card may contain exactly one .model statement");
  std::string normalized = statements.front();
  for (char& c : normalized)
    if (c == '(' || c == ')' || c == ',') c = ' ';
  auto fields = splitWords(normalized);
  if (fields.size() < 4 || lower(fields[0]) != ".model")
    throw std::invalid_argument("model card must be one .model <name> <nmos|pmos> statement");
  Model model;
  if (!safeName(fields[1]))
    throw std::invalid_argument("model name must be a safe 1-64 character token");
  model.name = fields[1];
  model.type = lower(fields[2]);
  if (model.type != "nmos" && model.type != "pmos")
    throw std::invalid_argument("BSIM model type must be NMOS or PMOS");
  std::set<std::string> seen;
  for (std::size_t i = 3; i < fields.size(); ++i) {
    const std::size_t equal = fields[i].find('=');
    if (equal == std::string::npos || equal == 0 || equal + 1 == fields[i].size() ||
        fields[i].find('=', equal + 1) != std::string::npos)
      throw std::invalid_argument("model fields must use KEY=NUMBER syntax");
    const std::string key = lower(fields[i].substr(0, equal));
    if (!seen.insert(key).second) throw std::invalid_argument("duplicate model parameter '" + key + "'");
    const std::string_view raw(fields[i].data() + equal + 1, fields[i].size() - equal - 1);
    if (key == "version") {
      if (!safeVersion(raw))
        throw std::invalid_argument("model version must be a dotted numeric version");
      model.version = std::string(raw);
    } else {
      const double value = number(raw);
      if (key == "level") {
        if (std::floor(value) != value || value < 1 || value > 100)
          throw std::invalid_argument("model level must be an integer in the supported range");
        model.level = static_cast<int>(value);
      } else if (supportedParameters().contains(key)) {
        model.parameters.emplace(key, value);
      } else {
        if (model.warnings.size() >= kMaxWarnings)
          throw std::invalid_argument("model card has too many unknown parameters");
        model.warnings.push_back(key);
      }
    }
    if (seen.size() > kMaxParameters) throw std::invalid_argument("model card exceeds 256 parameters");
  }
  if (model.level != 14 && model.level != 49 && model.level != 54)
    throw std::invalid_argument("only BSIM3 LEVEL=49 and BSIM4 LEVEL=14 or 54 are supported");
  if ((model.level == 49 && !model.version.empty() && model.version.front() != '3') ||
      ((model.level == 14 || model.level == 54) && !model.version.empty() &&
       model.version.front() != '4'))
    throw std::invalid_argument("model VERSION does not match the selected BSIM level");
  const auto positive = [&](const char *key) {
    if (const auto it = model.parameters.find(key); it != model.parameters.end() && it->second <= 0)
      throw std::invalid_argument(std::string("model parameter '") + key + "' must be positive");
  };
  positive("u0");
  positive("tox");
  positive("toxm");
  positive("toxe");
  if (model.level == 49 && model.parameters.contains("toxe"))
    throw std::invalid_argument("Use TOX for LEVEL=49");
  positive("nch");
  positive("xj");
  positive("vsat");
  for (const auto& [key, value] : model.parameters) {
    if ((key.starts_with("cg") || key.starts_with("cj") || key.starts_with("js") || key == "rdsw" ||
         key == "rdw" || key == "rsw") &&
        value < 0)
      throw std::invalid_argument(
        "capacitance, junction-current, and series-resistance parameters cannot be negative");
  }
  return model;
}

Json modelJson(const Model& model)
{
  Json parameters = Json::object();
  parameters["level"] = model.level;
  if (!model.version.empty()) parameters["version"] = model.version;
  for (const auto& [key, value] : model.parameters) parameters[key] = value;
  return Json{{"name", model.name},
              {"type", model.type},
              {"level", model.level},
              {"version", model.version},
              {"parameters", std::move(parameters)}};
}

double requiredNumber(const Json& object, const char *key, double minimum, double maximum,
                      bool allowEqualMinimum = true)
{
  if (!object.is_object() || !object.contains(key) || !object[key].is_number())
    throw std::invalid_argument(std::string("'") + key + "' must be a finite number");
  const double value = object[key].get<double>();
  if (!std::isfinite(value) || (allowEqualMinimum ? value < minimum : value <= minimum) ||
      value > maximum)
    throw std::invalid_argument(std::string("'") + key + "' is outside its supported range");
  return value;
}

}  // namespace

Json bsim(const Json& args, const std::filesystem::path& ngspice, const std::filesystem::path& scratch)
{
  if (!args.is_object() || !args.contains("action") || !args["action"].is_string() ||
      !args.contains("model"))
    throw std::invalid_argument("bsim requires action and model card");
  const std::string action = lower(args["action"].get<std::string>());
  if (action != "inspect" && action != "measure")
    throw std::invalid_argument("bsim action must be inspect or measure");
  const Model model = parseModel(args["model"]);
  Json warnings = model.warnings;
  if (action == "inspect") {
    if (args.size() != 2) throw std::invalid_argument("inspect accepts only action and model");
    Json result{{"model", modelJson(model)}, {"warnings", warnings}};
    if (!warnings.empty()) result["status"] = "unsupported_parameters";
    else result["status"] = "ready";
    return result;
  }
  if (!warnings.empty()) {
    std::string message = "measure rejects unknown model parameters:";
    for (const auto& item : warnings) message += " " + item.get<std::string>();
    throw std::invalid_argument(message);
  }
  if (args.contains("measurement") &&
      (!args["measurement"].is_string() || args["measurement"] != "id_vg"))
    throw std::invalid_argument("only id_vg measurement is supported");
  if (!args.contains("sweep") || !args["sweep"].is_object())
    throw std::invalid_argument("measure requires sweep {start,stop,step}");
  const auto& sweep = args["sweep"];
  const double start = requiredNumber(sweep, "start", -kMaxBias, kMaxBias);
  const double stop = requiredNumber(sweep, "stop", -kMaxBias, kMaxBias);
  const double step = requiredNumber(sweep, "step", -kMaxBias, kMaxBias, false);
  const bool pmos = model.type == "pmos";
  if ((stop - start) * step < 0 || (pmos && step > 0) || (!pmos && step < 0))
    throw std::invalid_argument(
      "VGS sweep direction must follow the transistor polarity and reach stop");
  const double intervals = (stop - start) / step;
  const double rounded = std::round(intervals);
  if (!std::isfinite(intervals) || std::abs(intervals - rounded) > 1e-8 || rounded < 0 ||
      rounded + 1 > kMaxSamples)
    throw std::invalid_argument("VGS sweep must land on stop and contain at most 2001 points");
  const double vdsMagnitude = requiredNumber(args, "vds", 1e-12, kMaxBias, false);
  const double width =
    args.contains("w") ? requiredNumber(args, "w", 1e-12, kMaxDimension, false) : 10e-6;
  const double length =
    args.contains("l") ? requiredNumber(args, "l", 1e-12, kMaxDimension, false) : 1e-6;
  for (const auto& [key, value] : args.items())
    if (key != "action" && key != "model" && key != "measurement" && key != "sweep" && key != "vds" &&
        key != "w" && key != "l")
      throw std::invalid_argument("unsupported bsim request field '" + key + "'");
  if (!ngspice.is_absolute() || !std::filesystem::is_regular_file(ngspice))
    throw std::runtime_error("ngspice backend is unavailable; configure --ngspice or NGSPICE_BIN");
  if (!scratch.is_absolute() || !std::filesystem::is_directory(scratch))
    throw std::invalid_argument("BSIM scratch directory must be an existing absolute directory");
  const std::string modelReference = "BSIM_MODEL";
  std::string modelLine =
    ".model " + modelReference + " " + upper(model.type) + " level=" + std::to_string(model.level);
  if (!model.version.empty()) modelLine += " version=" + model.version;
  for (const auto& [key, value] : model.parameters) modelLine += " " + key + "=" + format(value);
  const double signedVds = pmos ? -vdsMagnitude : vdsMagnitude;
  const std::string netlist =
    ".title normalized BSIM Id-Vgs measurement\n"
    ".option filetype=ascii\n.save all\n"
    "VDS d 0 DC " +
    format(signedVds) +
    "\n"
    "VGS g 0 DC 0\n"
    "M1 d g 0 0 " +
    modelReference + " L=" + format(length) + " W=" + format(width) + " AD=" + format(width * length) +
    " AS=" + format(width * length) + " PD=" + format(2.0 * width) + " PS=" + format(2.0 * width) +
    "\n" + modelLine + "\n.dc VGS " + format(start) + " " + format(stop) + " " + format(step) +
    "\n.end\n";
  const Json sweepMetadata{{"source", "VGS"}, {"start", start}, {"stop", stop}, {"step", step}};
  const Json solved = solveSweep(
    Json{{"analysis", "dc"}, {"sweep", sweepMetadata}, {"netlist", netlist}}, ngspice, scratch);
  if (solved.contains("diagnostics"))
    throw std::runtime_error(
      "ngspice reported a warning for the normalized BSIM model; measurement stopped");
  if (!solved.contains("samples") || !solved["samples"].is_array() ||
      solved["samples"].size() != static_cast<std::size_t>(rounded + 1))
    throw std::runtime_error("ngspice BSIM sweep returned an incomplete sample set");
  Json samples = Json::array();
  double previousGate = 0;
  for (std::size_t i = 0; i < solved["samples"].size(); ++i) {
    const Json& point = solved["samples"][i];
    if (!point.contains("sweep") || !point["sweep"].is_number() || !point.contains("voltages") ||
        !point["voltages"].is_object() || !point.contains("currents") ||
        !point["currents"].is_object() || !point["currents"].contains("vds") ||
        !point["currents"]["vds"].is_number())
      throw std::runtime_error("ngspice BSIM raw result is missing expected vectors");
    const double gate = point["sweep"].get<double>();
    const double branch = point["currents"]["vds"].get<double>();
    // Id is defined as conventional current entering the drain terminal for both polarities.
    // The ngspice branch current is positive into VDS, so the terminal current is -i(VDS).
    const double drainCurrent = -branch;
    if (!std::isfinite(gate) || !std::isfinite(branch) || !std::isfinite(drainCurrent) ||
        (i > 0 && (pmos ? gate >= previousGate : gate <= previousGate)))
      throw std::runtime_error("ngspice BSIM raw result has invalid sweep or current values");
    previousGate = gate;
    samples.push_back({{"sweep", gate},
                       {"voltages", point["voltages"]},
                       {"currents", point["currents"]},
                       {"id", drainCurrent}});
  }
  Json result{{"analysis", "dc"},
              {"backend", "ngspice"},
              {"measurement", "id_vg"},
              {"model", modelJson(model)},
              {"sweep", sweepMetadata},
              {"vds", signedVds},
              {"w", width},
              {"l", length},
              {"polarity", pmos ? "negative_into_drain" : "positive_into_drain"},
              {"samples", std::move(samples)},
              {"warnings", warnings}};
  return result;
}

}  // namespace scadagent::eda
