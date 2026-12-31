#include "process.h"
#include "../pdkdeck/pdkdeck.h"

#include "../bsim/bsim.h"
#include "agent.h"

#include <charconv>
#include <cmath>
#include <cstddef>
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

std::string upper(std::string s)
{
  for (char& c : s)
    if (c >= 'a' && c <= 'z') c -= 32;
  return s;
}
std::string lower(std::string s)
{
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c += 32;
  return s;
}
std::string trim(std::string_view s)
{
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return std::string(s);
}
bool token(std::string_view s)
{
  if (s.empty() || s.size() > 64) return false;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' ||
          (i > 0 && c >= '0' && c <= '9')))
      return false;
  }
  return true;
}
double number(std::string_view s)
{
  double v = 0;
  const auto r = std::from_chars(s.data(), s.data() + s.size(), v, std::chars_format::general);
  if (r.ec != std::errc{} || r.ptr == s.data() || !std::isfinite(v))
    throw std::invalid_argument("process model values must be finite numeric literals");
  const auto suffix = lower(std::string(r.ptr, s.data() + s.size()));
  double f = 1;
  if (suffix.empty()) f = 1;
  else if (suffix == "t") f = 1e12;
  else if (suffix == "g") f = 1e9;
  else if (suffix == "meg") f = 1e6;
  else if (suffix == "k") f = 1e3;
  else if (suffix == "m") f = 1e-3;
  else if (suffix == "u") f = 1e-6;
  else if (suffix == "n") f = 1e-9;
  else if (suffix == "p") f = 1e-12;
  else if (suffix == "f") f = 1e-15;
  else throw std::invalid_argument("unsupported process numeric suffix");
  // Apply a suffix as a decimal exponent before rounding to binary64.
  const std::string mantissa(s.substr(0, static_cast<std::size_t>(r.ptr - s.data())));
  if (!suffix.empty() && mantissa.find_first_of("eE") == std::string::npos) {
    const auto decimal = mantissa + "e" + std::to_string(std::lround(std::log10(f)));
    if (std::from_chars(decimal.data(), decimal.data() + decimal.size(), v).ec != std::errc{})
      throw std::invalid_argument("process model value out of range");
  } else v *= f;
  if (!std::isfinite(v) || std::abs(v) > 1e100)
    throw std::invalid_argument("process model value out of range");
  return v;
}
std::string format(double v)
{
  char b[64];
  const auto r = std::to_chars(b, b + sizeof b, v, std::chars_format::general);
  if (r.ec != std::errc{}) throw std::invalid_argument("cannot normalize process model value");
  return {b, r.ptr};
}
std::string word(std::string_view& s)
{
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  const auto n = s.find_first_of(" \t(");
  const auto count = n == std::string_view::npos ? s.size() : n;
  std::string out(s.substr(0, count));
  s.remove_prefix(count);
  return out;
}

struct Card {
  std::string name, type, corner, version;
  std::map<std::string, double> p;

  bool hasToxe = false, hasTox = false;
  double lmin = 0, lmax = 1e100, wmin = 0, wmax = 1e100;
  bool hasLmin = false, hasLmax = false, hasWmin = false, hasWmax = false;
};

std::vector<Card> parse(std::string_view source, std::set<std::string>& corners)
{
  if (source.empty() || source.size() > 1024uz * 1024)
    throw std::invalid_argument("process requires 1..1 MiB inline SPICE text");
  std::vector<std::string> lines;
  std::size_t pos = 0;
  while (pos <= source.size()) {
    const auto end = source.find('\n', pos);
    auto line =
      trim(source.substr(pos, end == std::string_view::npos ? source.size() - pos : end - pos));
    if (line.size() > 4096) throw std::invalid_argument("process source line exceeds 4096 bytes");
    for (const unsigned char c : line)
      if ((c < 0x20 && c != '\t' && c != '\r') || c == 0x7f)
        throw std::invalid_argument("process source has control characters");
    if (!line.empty() && line.front() != '*') {
      if (line.front() == '+') {
        if (lines.empty()) throw std::invalid_argument("orphan continuation");
        lines.back() += " " + trim(std::string_view(line).substr(1));
      } else lines.push_back(std::move(line));
    }
    if (end == std::string_view::npos) break;
    pos = end + 1;
  }
  std::vector<Card> cards;
  std::string corner;
  bool control = false;
  for (const auto& line : lines) {
    std::string_view rest(line);
    const auto head = upper(word(rest));
    if (head == ".INCLUDE" || head == ".INC" || head == ".LIBFILE")
      throw std::invalid_argument("external model files are forbidden");
    if (head == ".CONTROL") {
      if (control) throw std::invalid_argument("nested .control");
      control = true;
      continue;
    }
    if (head == ".ENDC") {
      if (!control) throw std::invalid_argument(".endc without .control");
      control = false;
      continue;
    }
    if (control) continue;
    if (head == ".LIB") {
      if (!corner.empty()) throw std::invalid_argument("nested .lib");
      corner = upper(word(rest));
      if (!token(corner) || !trim(rest).empty() || !corners.insert(corner).second)
        throw std::invalid_argument("invalid/duplicate .lib corner");
      continue;
    }
    if (head == ".ENDL") {
      if (corner.empty()) throw std::invalid_argument(".endl without .lib");
      const auto end = upper(word(rest));
      if ((!end.empty() && end != corner) || !trim(rest).empty())
        throw std::invalid_argument(".endl mismatch");
      corner.clear();
      continue;
    }
    if (head != ".MODEL") continue;
    Card card;
    card.name = upper(word(rest));
    card.type = upper(word(rest));
    card.corner = corner;
    if (!token(card.name) || (card.type != "NMOS" && card.type != "PMOS"))
      throw std::invalid_argument("process accepts named NMOS/PMOS models only");
    while (!rest.empty()) {
      while (!rest.empty() && (rest.front() == ' ' || rest.front() == '\t' || rest.front() == '(' ||
                               rest.front() == ')' || rest.front() == ','))
        rest.remove_prefix(1);
      if (rest.empty()) break;
      const auto end = rest.find_first_of(" \t(),");
      const std::string field(rest.substr(0, end == std::string_view::npos ? rest.size() : end));
      if (end == std::string_view::npos) rest = {};
      else rest.remove_prefix(end);
      const auto eq = field.find('=');
      if (eq == std::string::npos || eq == 0 || eq + 1 == field.size() ||
          field.find('=', eq + 1) != std::string::npos)
        throw std::invalid_argument("model field requires NAME=NUMBER");
      std::string key = upper(field.substr(0, eq));
      if (!token(key)) throw std::invalid_argument("invalid model parameter name");
      if (key == "TOXE") {
        card.hasToxe = true;

      } else if (key == "TOX") card.hasTox = true;
      if (key == "VTHO") key = "VTH0";
      const auto raw = std::string_view(field).substr(eq + 1);
      if (key == "VERSION") {
        if (raw.empty() || raw.size() > 16 ||
            raw.find_first_not_of("0123456789.") != std::string_view::npos)
          throw std::invalid_argument("VERSION must be dotted numeric");
        card.version = std::string(raw);
        continue;
      }
      const double value = number(raw);
      if (key == "LMIN") card.lmin = value, card.hasLmin = true;
      else if (key == "LMAX") card.lmax = value, card.hasLmax = true;
      else if (key == "WMIN") card.wmin = value, card.hasWmin = true;
      else if (key == "WMAX") card.wmax = value, card.hasWmax = true;
      else if (!card.p.emplace(key, value).second) {
        if ((key == "TOX" || key == "VTH0") && card.p.at(key) == value) continue;
        throw std::invalid_argument("duplicate/conflicting parameter '" + key + "'");
      }
    }
    if (card.hasLmin && card.hasLmax && card.lmin > card.lmax)
      throw std::invalid_argument("invalid LMIN/LMAX");
    if (card.hasWmin && card.hasWmax && card.wmin > card.wmax)
      throw std::invalid_argument("invalid WMIN/WMAX");
    cards.push_back(std::move(card));
    if (cards.size() > 256) throw std::invalid_argument("too many model cards");
  }
  if (control || !corner.empty()) throw std::invalid_argument("unterminated .control or .lib");
  if (cards.empty()) throw std::invalid_argument("no NMOS/PMOS model cards found");
  return cards;
}

}  // namespace

Json process(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("process arguments must be an object");
  const std::set<std::string> allowed{"action", "card", "corner", "model", "w", "l"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (!allowed.contains(key)) throw std::invalid_argument("unsupported process field '" + key + "'");
  }
  if (args.contains("action") &&
      (!args.at("action").is_string() || lower(args.at("action").get<std::string>()) != "select"))
    throw std::invalid_argument("process action must be select");
  if (!args.contains("card") || !args.at("card").is_string())
    throw std::invalid_argument("process requires inline card text");
  auto const dimension = [&](const char *key) {
    if (!args.contains(key) || !args.at(key).is_number())
      throw std::invalid_argument(std::string("process requires ") + key + " in metres");
    const double value = args.at(key).get<double>();
    if (!std::isfinite(value) || value <= 0 || value > 0.1)
      throw std::invalid_argument(std::string(key) + " must be in (0,0.1]");
    return value;
  };
  const double w = dimension("w"), l = dimension("l");
  const std::string requestedCorner =
    args.contains("corner") ? upper(args.at("corner").get<std::string>()) : "";
  const std::string requestedModel =
    args.contains("model") ? upper(args.at("model").get<std::string>()) : "";
  if ((!requestedCorner.empty() && !token(requestedCorner)) ||
      (!requestedModel.empty() && !token(requestedModel)))
    throw std::invalid_argument("corner/model must be safe identifiers");
  std::set<std::string> corners;
  const auto cards = parse(args.at("card").get<std::string>(), corners);
  if (!corners.empty() && requestedCorner.empty()) throw std::invalid_argument("select a .lib corner");
  if (corners.empty() && !requestedCorner.empty())
    throw std::invalid_argument("source has no .lib corners");
  if (!requestedCorner.empty() && !corners.contains(requestedCorner))
    throw std::invalid_argument("unknown process corner");
  std::vector<const Card *> matches;
  for (const auto& card : cards)
    if ((card.corner.empty() || card.corner == requestedCorner) &&
        (requestedModel.empty() || card.name == requestedModel) && w >= card.wmin && w <= card.wmax &&
        l >= card.lmin && l <= card.lmax)
      matches.push_back(&card);
  if (matches.empty()) throw std::invalid_argument("no model bin contains requested w/l");
  if (matches.size() != 1)
    throw std::invalid_argument(
      "model/bin selection is ambiguous; specify a model and non-overlapping geometry");
  Card selected = *matches.front();
  const auto binUnit = applyBinning(selected.p, w, l);
  const auto level = selected.p.find("LEVEL");
  if (level == selected.p.end()) throw std::invalid_argument("selected model requires LEVEL");
  if (level->second != 49 && level->second != 14 && level->second != 54)
    throw std::invalid_argument("Unsupported MOS level");
  const int levelValue = static_cast<int>(level->second);

  if (selected.hasToxe && selected.hasTox)
    throw std::invalid_argument("model supplies both TOX and TOXE; use one unambiguous oxide field");
  std::string normalized = ".model " + selected.name + " " + selected.type;
  if (!selected.version.empty()) normalized += " VERSION=" + selected.version;
  for (const auto& [key, value] : selected.p) normalized += " " + key + "=" + format(value);
  const Json inspected = bsim({{"action", "inspect"}, {"model", {{"card", normalized}}}}, {}, {});
  const Json& fullModel = inspected.at("model");
  static const std::set<std::string> nativeKeys{
    "vth0", "u0",      "tox",  "toxe",    "k1",      "k2",     "phi",  "ua",   "ub",
    "uc",   "vsat",    "at",   "ute",     "tnom",    "eta0",   "rdsw", "lint", "wint",
    "dlc",  "dwc",     "pclm", "pdiblc1", "pdiblc2", "cgso",   "cgdo", "cgbo", "cbd",
    "cbs",  "nfactor", "voff", "kt1",     "kt2",     "lambda", "nch"};
  // Native parameters and the external simulator have distinct support tables.
  // Preserve the source values even when the external inspector skips a key.
  Json parameters = Json::object(), warnings = Json::array();
  for (const auto& [raw, value] : selected.p) {
    if (raw == "LEVEL") continue;
    const auto key = lower(raw);
    parameters[key] = value;
    if (!nativeKeys.contains(key)) warnings.push_back("native unsupported: " + key);
  }

  const std::string oxide = levelValue == 54 ? "toxe" : "tox";
  const bool compatible = levelValue != 14 && parameters.contains("vth0") && parameters.contains("u0") &&
                          parameters.contains(oxide) && warnings.empty();
  if (!parameters.contains("vth0")) warnings.push_back("missing native VTH0");
  if (!parameters.contains("u0")) warnings.push_back("missing native U0");
  if (!parameters.contains(oxide)) warnings.push_back("missing native oxide parameter " + upper(oxide));
  if (levelValue == 14) warnings.push_back("native compact engine does not support LEVEL=14");
  Json model{{"name", selected.name},
             {"type", lower(selected.type)},
             {"level", levelValue},
             {"version", selected.version},
             {"parameters", std::move(parameters)},
             {"nativeCompatible", compatible}};
  Json bin{{"lmin", selected.hasLmin ? Json(selected.lmin) : Json(nullptr)},
           {"lmax", selected.hasLmax ? Json(selected.lmax) : Json(nullptr)},
           {"wmin", selected.hasWmin ? Json(selected.wmin) : Json(nullptr)},
           {"wmax", selected.hasWmax ? Json(selected.wmax) : Json(nullptr)}};
  return {{"corner", requestedCorner.empty() ? "default" : requestedCorner},
          {"model", std::move(model)},
          {"normalizedCard", normalized},
          {"geometry", {{"w", w}, {"l", l}, {"bin", std::move(bin)}, {"binUnit", binUnit}}},
          {"warnings", std::move(warnings)},
          {"bsimWarnings", inspected.value("warnings", Json::array())},
          {"bsimModel", fullModel}};
}
}  // namespace scadagent::eda
