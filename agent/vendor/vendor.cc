#include "vendor.h"

#include <charconv>
#include <cmath>
#include <cstddef>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
#include "agent.h"

namespace scadagent {
namespace {

struct Entry {
  const char *id;
  const char *type;
  const char *spice_type;
  const char *definition;
  const char *manufacturer;
  const char *part;
  const char *source;
  const char *provenance;
  const char *limitations;
};

constexpr Entry catalog[] = {
  {.id = "NEX_BAT54",
   .type = "D",
   .spice_type = "D",
   .definition = ".model NEX_BAT54 D(BV=30 CJO=10p IBV=2u IS=1u M=0.5 N=1.2 RS=0.3 VJ=0.5)",
   .manufacturer = "Nexperia",
   .part = "BAT54",
   .source = "https://assets.nexperia.com/documents/data-sheet/BAT54.pdf",
   .provenance =
     "Based on the official BAT54 datasheet: 30 V reverse rating, maximum 2 uA reverse current at 25 V, "
     "maximum 10 pF capacitance, and the listed forward-voltage limits. IS, N, RS, M, and VJ are fitted "
     "to the public current-voltage envelope; BV, IBV, and CJO use published limits.",
   .limitations =
     "Single-junction, room-temperature approximation. It does not model the BAT54 dual variants, "
     "package parasitics, temperature curves, or guaranteed limits as a production simulation model."},
  {.id = "ON_2N3904",
   .type = "Q",
   .spice_type = "NPN",
   .definition = ".model ON_2N3904 NPN(BF=100 CJE=8p CJC=4p IS=6.7f VAF=50)",
   .manufacturer = "onsemi",
   .part = "2N3904",
   .source = "https://www.onsemi.com/pdf/datasheet/2n3904-d.pdf",
   .provenance = "BF=100 follows the datasheet minimum DC gain at IC=10 mA; CJE=8 pF and CJC=4 pF use "
                 "published maximum input/output capacitances. IS is fitted to the datasheet "
                 "base-emitter curve near 1 mA, and VAF=50 V is a simple fitted output-slope value.",
   .limitations = "The constant BF cannot reproduce the datasheet gain variation with current, and the "
                  "fitted VAF is not a guaranteed Early voltage. No package, thermal, avalanche, or "
                  "detailed switching model is represented."},
  {.id = "ON_2N3906",
   .type = "Q",
   .spice_type = "PNP",
   .definition = ".model ON_2N3906 PNP(BF=100 CJE=10p CJC=4.5p IS=7f VAF=40)",
   .manufacturer = "onsemi",
   .part = "2N3906",
   .source = "https://www.onsemi.com/pdf/datasheet/2n3906-d.pdf",
   .provenance = "BF=100 follows the datasheet minimum DC gain at IC=10 mA; CJE=10 pF and CJC=4.5 pF "
                 "use published maximum input/output capacitances. IS is fitted to the published "
                 "base-emitter curve near 1 mA, and VAF=40 V is a simple fitted output-slope value.",
   .limitations =
     "The constant BF cannot reproduce gain roll-off with current or temperature. VAF and IS are fitted "
     "approximations, not guaranteed device limits; package and thermal behavior are omitted."},
  {.id = "AOS_AO3400A",
   .type = "M",
   .spice_type = "NMOS",
   .definition =
     ".model AOS_AO3400A NMOS(CBD=25p CGDO=5u CGSO=58u KP=24.5 LAMBDA=0.01 RD=10m RS=10m VTO=1.05)",
   .manufacturer = "Alpha and Omega Semiconductor",
   .part = "AO3400A",
   .source = "https://www.aosmd.com/res/data_sheets/AO3400A.pdf",
   .provenance = "VTO=1.05 V uses the published typical threshold. KP, RD, RS, and LAMBDA are fitted "
                 "against the public RDS(on) limits at VGS=2.5 V, 4.5 V, and 10 V. CGSO, CGDO, and CBD "
                 "are derived from published Ciss, Crss, and Coss.",
   .limitations =
     "Level-1 DC approximation around the datasheet test points. It omits package/thermal behavior, "
     "nonlinear charge and capacitance curves, body-diode recovery, SOA, and production spread."},
  {.id = "AOS_AO3401A",
   .type = "M",
   .spice_type = "PMOS",
   .definition =
     ".model AOS_AO3401A PMOS(CBD=25p CGDO=5.5u CGSO=59u KP=9.6 LAMBDA=0.01 RD=10m RS=10m VTO=-0.9)",
   .manufacturer = "Alpha and Omega Semiconductor",
   .part = "AO3401A",
   .source = "https://www.aosmd.com/res/datasheets/AO3401A.pdf",
   .provenance = "VTO=-0.9 V uses the published typical threshold. KP, RD, RS, and LAMBDA are fitted "
                 "against public RDS(on) limits at |VGS|=2.5 V, 4.5 V, and 10 V. CGSO, CGDO, and CBD "
                 "are derived from published Ciss, Crss, and Coss.",
   .limitations =
     "Level-1 DC approximation around the datasheet test points. It omits package/thermal behavior, "
     "nonlinear charge and capacitance curves, body-diode recovery, SOA, and production spread."},
};

std::string upper(std::string_view value)
{
  std::string out(value);
  for (char& c : out)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return out;
}
std::string lower(std::string_view value)
{
  std::string out(value);
  for (char& c : out)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return out;
}
bool validId(std::string_view value)
{
  if (value.empty() || value.size() > 64 || value.front() < 'A' || value.front() > 'Z') return false;
  for (const unsigned char c : value)
    if (!((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_')) return false;
  return true;
}
const Entry *findId(std::string_view id)
{
  const std::string key = upper(id);
  for (const auto& item : catalog)
    if (key == item.id) return &item;
  return nullptr;
}
Json asJson(const Entry& e)
{
  return Json{{"id", e.id},
              {"name", e.id},
              {"type", e.type},
              {"spiceType", e.spice_type},
              {"definition", e.definition},
              {"manufacturer", e.manufacturer},
              {"part", e.part},
              {"source", e.source},
              {"provenance", e.provenance},
              {"limitations", e.limitations}};
}

double parseNumber(std::string_view token)
{
  if (token.empty()) throw std::invalid_argument("model parameter value is empty");
  const char *first = token.data();
  const char *last = first + token.size();
  if (*first == '+') ++first;
  double value = 0;
  const auto parsed = std::from_chars(first, last, value, std::chars_format::general);
  if (parsed.ec != std::errc{} || parsed.ptr == first || !std::isfinite(value))
    throw std::invalid_argument("model parameter must be a finite number");
  const std::string suffix = lower({parsed.ptr, static_cast<std::size_t>(last - parsed.ptr)});
  double scale = 1.0;
  if (suffix == "") scale = 1.0;
  else if (suffix == "t") scale = 1e12;
  else if (suffix == "g") scale = 1e9;
  else if (suffix == "meg") scale = 1e6;
  else if (suffix == "k") scale = 1e3;
  else if (suffix == "m") scale = 1e-3;
  else if (suffix == "u") scale = 1e-6;
  else if (suffix == "n") scale = 1e-9;
  else if (suffix == "p") scale = 1e-12;
  else if (suffix == "f") scale = 1e-15;
  else throw std::invalid_argument("unsupported model parameter suffix");
  value *= scale;
  if (!std::isfinite(value)) throw std::invalid_argument("model parameter is out of range");
  return value;
}

std::string formatNumber(double value)
{
  char buffer[64];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value, std::chars_format::general);
  if (result.ec != std::errc{}) throw std::invalid_argument("cannot normalize model parameter");
  return {buffer, result.ptr};
}

struct Range {
  double low;
  double high;
};
Range parameterRange(const std::string& type, const std::string& key)
{
  static const std::map<std::string, Range> d = {
    {"BV", {.low = 0, .high = 1e6}},      {"CJO", {.low = 0, .high = 1e-3}},
    {"EG", {.low = 0, .high = 5}},        {"IBV", {.low = 0, .high = 1e3}},
    {"IS", {.low = 1e-30, .high = 1e-2}}, {"M", {.low = 0, .high = 1}},
    {"N", {.low = 0.1, .high = 10}},      {"RS", {.low = 0, .high = 1e9}},
    {"TT", {.low = 0, .high = 1e3}},      {"VJ", {.low = 0.05, .high = 10}},
    {"XTI", {.low = -100, .high = 100}},
  };
  static const std::map<std::string, Range> q = {
    {"BF", {.low = 1e-6, .high = 1e9}},   {"BR", {.low = 1e-6, .high = 1e9}},
    {"CJE", {.low = 0, .high = 1e-3}},    {"CJC", {.low = 0, .high = 1e-3}},
    {"IKF", {.low = 0, .high = 1e9}},     {"IKR", {.low = 0, .high = 1e9}},
    {"IS", {.low = 1e-30, .high = 1e-2}}, {"ISE", {.low = 1e-30, .high = 1e-2}},
    {"MJE", {.low = 0, .high = 1}},       {"MJC", {.low = 0, .high = 1}},
    {"NE", {.low = 0.1, .high = 10}},     {"NF", {.low = 0.1, .high = 10}},
    {"NR", {.low = 0.1, .high = 10}},     {"RB", {.low = 0, .high = 1e9}},
    {"RC", {.low = 0, .high = 1e9}},      {"RE", {.low = 0, .high = 1e9}},
    {"TF", {.low = 0, .high = 1e3}},      {"TR", {.low = 0, .high = 1e3}},
    {"VAF", {.low = 0, .high = 1e9}},     {"VAR", {.low = 0, .high = 1e9}},
    {"VJE", {.low = 0.05, .high = 10}},   {"VJC", {.low = 0.05, .high = 10}},
  };
  static const std::map<std::string, Range> m = {
    {"CBD", {.low = 0, .high = 1e-3}},    {"CBS", {.low = 0, .high = 1e-3}},
    {"CGBO", {.low = 0, .high = 1}},      {"CGDO", {.low = 0, .high = 1}},
    {"CGSO", {.low = 0, .high = 1}},      {"IBV", {.low = 0, .high = 1e3}},
    {"IS", {.low = 1e-30, .high = 1e-2}}, {"KP", {.low = 1e-12, .high = 1e6}},
    {"LAMBDA", {.low = 0, .high = 1e3}},  {"N", {.low = 0.1, .high = 10}},
    {"PB", {.low = 0.05, .high = 10}},    {"RD", {.low = 0, .high = 1e9}},
    {"RS", {.low = 0, .high = 1e9}},      {"VTO", {.low = -100, .high = 100}},
  };
  const auto& table = type == "D" ? d : type == "Q" ? q : m;
  const auto found = table.find(key);
  if (found == table.end())
    throw std::invalid_argument("unsupported parameter '" + key + "' for " + type);
  return found->second;
}

std::vector<std::string_view> whitespaceTokens(std::string_view text)
{
  std::vector<std::string_view> result;
  for (std::size_t pos = 0; pos < text.size();) {
    while (pos < text.size() && (text[pos] == ' ' || text[pos] == '\t')) ++pos;
    if (pos == text.size()) break;
    const std::size_t start = pos;
    while (pos < text.size() && text[pos] != ' ' && text[pos] != '\t') ++pos;
    result.push_back(text.substr(start, pos - start));
  }
  return result;
}

}  // namespace

Json vendorModels(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("vendorModels arguments must be an object");
  for (const auto& [key, value] : args.items()) {
    if (key != "id" && key != "manufacturer")
      throw std::invalid_argument("vendorModels supports only id or manufacturer filters");
    if (!value.is_string()) throw std::invalid_argument("vendor filter must be a string");
  }
  if (args.contains("id") && args.contains("manufacturer"))
    throw std::invalid_argument("provide either id or manufacturer, not both");
  Json models = Json::array();
  if (args.contains("id")) {
    const std::string id = args["id"].get<std::string>();
    const Entry *entry = findId(id);
    if (!entry) throw std::invalid_argument("unknown vendor model id '" + id + "'");
    models.push_back(asJson(*entry));
  } else if (args.contains("manufacturer")) {
    const std::string manufacturer = args["manufacturer"].get<std::string>();
    bool found = false;
    for (const auto& entry : catalog) {
      if (lower(entry.manufacturer) == lower(manufacturer)) {
        models.push_back(asJson(entry));
        found = true;
      }
    }
    if (!found) throw std::invalid_argument("unknown vendor manufacturer '" + manufacturer + "'");
  } else {
    for (const auto& entry : catalog) models.push_back(asJson(entry));
  }
  return Json{{"models", std::move(models)}};
}

Json vendorModel(const std::string& id)
{
  const Entry *entry = findId(id);
  if (!entry) throw std::invalid_argument("unknown vendor model id '" + id + "'");
  return asJson(*entry);
}

Json parseVendor(const std::string& card)
{
  if (card.empty() || card.size() > 4096)
    throw std::invalid_argument("model card must contain 1 to 4096 bytes");
  for (const unsigned char ch : card)
    if ((ch < 0x20 && ch != '\t') || ch == 0x7f)
      throw std::invalid_argument("model card must be one line without control characters");
  std::string_view line(card);
  while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
  while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) line.remove_suffix(1);

  const auto word = [&line]() {
    while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
    const std::size_t end = line.find_first_of(" \t(");
    const std::size_t size = end == std::string_view::npos ? line.size() : end;
    const auto result = line.substr(0, size);
    line.remove_prefix(size);
    return result;
  };
  if (lower(word()) != ".model") throw std::invalid_argument("model card must start with .model");
  const std::string id = upper(word());
  if (!validId(id))
    throw std::invalid_argument("model id must use uppercase letters, digits, and underscores");
  const std::string spice_type = upper(word());
  std::string type;
  if (spice_type == "D") type = "D";
  else if (spice_type == "NPN" || spice_type == "PNP") type = "Q";
  else if (spice_type == "NMOS" || spice_type == "PMOS") type = "M";
  else throw std::invalid_argument("model type must be D, NPN, PNP, NMOS, or PMOS");

  while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) line.remove_prefix(1);
  if (line.size() < 2 || line.front() != '(' || line.back() != ')')
    throw std::invalid_argument("model parameters must be enclosed in parentheses");
  line.remove_prefix(1);
  line.remove_suffix(1);
  const auto fields = whitespaceTokens(line);
  if (fields.empty() || fields.size() > 32)
    throw std::invalid_argument("model card must contain 1 to 32 parameters");

  std::map<std::string, double> parameters;
  for (const auto field : fields) {
    const std::size_t equal = field.find('=');
    if (equal == std::string_view::npos || equal == 0 || equal + 1 >= field.size() ||
        field.find('=', equal + 1) != std::string_view::npos)
      throw std::invalid_argument("model parameter must have NAME=VALUE form");
    const std::string key = upper(field.substr(0, equal));
    for (const unsigned char ch : key)
      if (ch < 'A' || ch > 'Z')
        throw std::invalid_argument("model parameter names must use letters only");
    const Range range = parameterRange(type, key);
    const double value = parseNumber(field.substr(equal + 1));
    if (value < range.low || value > range.high)
      throw std::invalid_argument("model parameter '" + key + "' is outside the accepted range");
    if (!parameters.emplace(key, value).second)
      throw std::invalid_argument("duplicate model parameter '" + key + "'");
  }

  std::string definition = ".model " + id + " " + spice_type + "(";
  bool first = true;
  for (const auto& [key, value] : parameters) {
    if (!first) definition.push_back(' ');
    definition += key + "=" + formatNumber(value);
    first = false;
  }
  definition.push_back(')');
  return Json{{"id", id},
              {"name", id},
              {"type", type},
              {"spiceType", spice_type},
              {"definition", std::move(definition)}};
}

}  // namespace scadagent
