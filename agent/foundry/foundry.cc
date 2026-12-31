#include "foundry.h"

#include "../process/process.h"
#include "../spiceexpr/spiceexpr.h"
#include "agent.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstddef>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <system_error>
#include <vector>

namespace scadagent::eda {
namespace {

using FileMap = std::map<std::string, std::string>;
using ModelMap = std::map<std::string, std::vector<std::string>>;

Json stringArray(const std::set<std::string>& values)
{
  Json result = Json::array();
  for (const auto& value : values) result.push_back(value);
  return result;
}

std::string upper(std::string s)
{
  for (char& c : s)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
  return s;
}
std::string trim(std::string_view s)
{
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return std::string(s);
}
bool safeToken(std::string_view s)
{
  if (s.empty() || s.size() > 64) return false;
  for (std::size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || (i && c >= '0' && c <= '9')))
      return false;
  }
  return true;
}
std::string pathKey(std::string_view raw)
{
  if (raw.empty() || raw.size() > 256) throw std::invalid_argument("virtual file key is invalid");
  std::string text(raw);
  for (char& c : text)
    if (c == '\\') c = '/';
  if (text.front() == '/' || (text.size() > 1 && text[1] == ':'))
    throw std::invalid_argument("absolute virtual paths are forbidden");
  std::vector<std::string> parts;
  std::size_t pos = 0;
  while (pos <= text.size()) {
    const auto end = text.find('/', pos);
    const auto part = text.substr(pos, end == std::string::npos ? text.size() - pos : end - pos);
    if (part == "..") throw std::invalid_argument("virtual path traversal is forbidden");
    if (!part.empty() && part != ".") parts.push_back(part);
    if (end == std::string::npos) break;
    pos = end + 1;
  }
  if (parts.empty()) throw std::invalid_argument("virtual path is empty");
  std::string out;
  for (const auto& part : parts) {
    if (!out.empty()) out += '/';
    out += part;
  }
  return out;
}
std::string resolve(const std::string& from, const std::string& child)
{
  std::string normalized = child;
  for (char& c : normalized)
    if (c == '\\') c = '/';
  if (!normalized.empty() &&
      (normalized.front() == '/' || (normalized.size() > 1 && normalized[1] == ':')))
    throw std::invalid_argument("absolute include paths are forbidden");
  const auto slash = from.find_last_of('/');
  return pathKey((slash == std::string::npos ? std::string{} : from.substr(0, slash + 1)) + normalized);
}
std::string word(std::string_view& s)
{
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  if (s.empty()) return {};
  if (s.front() == '"' || s.front() == '\'') {
    const char quote = s.front();
    s.remove_prefix(1);
    const auto end = s.find(quote);
    if (end == std::string_view::npos) throw std::invalid_argument("unterminated quoted SPICE path");
    const std::string out(s.substr(0, end));
    s.remove_prefix(end + 1);
    return out;
  }
  const auto end = s.find_first_of(" \t");
  const auto n = end == std::string_view::npos ? s.size() : end;
  const std::string out(s.substr(0, n));
  s.remove_prefix(n);
  return out;
}

std::vector<std::string> physical(const std::string& source)
{
  std::vector<std::string> lines;
  std::size_t pos = 0;
  while (pos <= source.size()) {
    const auto end = source.find('\n', pos);
    std::string line = trim(
      std::string_view(source).substr(pos, end == std::string::npos ? source.size() - pos : end - pos));
    if (line.size() > 4096) throw std::invalid_argument("virtual SPICE line exceeds 4096 bytes");
    for (const unsigned char c : line)
      if ((c < 0x20 && c != '\t' && c != '\r') || c == 0x7f)
        throw std::invalid_argument("virtual SPICE file contains control characters");
    if (!line.empty() && line.front() != '*') {
      if (line.front() == '+') {
        if (lines.empty()) throw std::invalid_argument("orphan continuation");
        lines.back() += " " + trim(std::string_view(line).substr(1));
      } else lines.push_back(std::move(line));
    }
    if (end == std::string::npos) break;
    pos = end + 1;
  }
  return lines;
}

std::vector<std::pair<std::string, std::string>> assignments(std::string_view s)
{
  std::vector<std::pair<std::string, std::string>> result;
  std::size_t pos = 0;
  while (pos < s.size()) {
    while (pos < s.size() &&
           (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '(' || s[pos] == ')' || s[pos] == ','))
      ++pos;
    if (pos == s.size()) break;
    const auto begin = pos;
    while (pos < s.size() && ((s[pos] >= 'A' && s[pos] <= 'Z') || (s[pos] >= 'a' && s[pos] <= 'z') ||
                              s[pos] == '_' || (s[pos] >= '0' && s[pos] <= '9')))
      ++pos;
    if (pos == begin) throw std::invalid_argument("invalid SPICE assignment name");
    const std::string key = upper(std::string(s.substr(begin, pos - begin)));
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) ++pos;
    if (pos == s.size() || s[pos] != '=')
      throw std::invalid_argument("SPICE assignment requires NAME=VALUE");
    ++pos;
    while (pos < s.size() && (s[pos] == ' ' || s[pos] == '\t')) ++pos;
    const auto valueStart = pos;
    if (pos == s.size()) throw std::invalid_argument("SPICE assignment value is missing");
    if (s[pos] == '{') {
      int depth = 0;
      do {
        if (s[pos] == '{') ++depth;
        else if (s[pos] == '}') --depth;
        ++pos;
        if (depth > 1) throw std::invalid_argument("nested braces unsupported");
        if (pos == s.size() && depth) throw std::invalid_argument("unclosed expression brace");
      } while (depth);
    } else
      while (pos < s.size() && s[pos] != ' ' && s[pos] != '\t' && s[pos] != ')' && s[pos] != ',') ++pos;
    result.emplace_back(key, std::string(s.substr(valueStart, pos - valueStart)));
    if (result.size() > 256) throw std::invalid_argument("too many assignments in SPICE statement");
  }
  return result;
}

std::string numeric(double value)
{
  char b[64];
  const auto r = std::to_chars(b, b + sizeof b, value, std::chars_format::general, 17);
  if (r.ec != std::errc{}) throw std::invalid_argument("cannot normalize SPICE expression");
  return {b, r.ptr};
}

std::string normalizeModel(std::string_view text, const std::map<std::string, double>& params)
{
  const auto dot = text.find_first_of(" \t");
  if (dot == std::string_view::npos) throw std::invalid_argument("incomplete .model statement");
  std::string_view rest = text.substr(dot);
  const std::string name = upper(word(rest));
  const std::string type = upper(word(rest));
  if (!safeToken(name) || (type != "NMOS" && type != "PMOS"))
    throw std::invalid_argument("foundry supports named NMOS/PMOS models only");
  std::string out = ".model " + name + " " + type;
  for (const auto& [rawKey, rawValue] : assignments(rest)) {
    std::string key = rawKey;
    if (key == "VTHO") key = "VTH0";
    if (key == "VERSION") {
      if (rawValue.empty() || rawValue.size() > 16 ||
          rawValue.find_first_not_of("0123456789.") != std::string::npos)
        throw std::invalid_argument("VERSION must be dotted numeric");
      out += " VERSION=" + rawValue;
    } else out += " " + key + "=" + numeric(spiceValue(rawValue, params));
  }
  return out;
}

void collect(const FileMap& files, const std::string& path, const std::string& filter,
             const std::map<std::string, double>& inherited, ModelMap& out,
             std::vector<std::string>& stack, std::set<std::string>& loaded, std::size_t depth,
             std::map<std::string, double> *returnedParams = nullptr)
{
  if (depth > 32) throw std::invalid_argument("virtual include depth exceeds 32");
  if (std::ranges::find(stack, path) != stack.end())
    throw std::invalid_argument("virtual include cycle at '" + path + "'");
  const auto source = files.find(path);
  if (source == files.end()) throw std::invalid_argument("virtual include not found: '" + path + "'");
  stack.push_back(path);
  loaded.insert(path);
  auto params = inherited;
  std::vector<std::string> active;
  std::vector<std::map<std::string, double>> scopes;
  for (const auto& line : physical(source->second)) {
    std::string_view rest(line);
    const std::string head = upper(word(rest));
    if (head == ".INCLUDE" || head == ".INC") {
      const std::string childName = word(rest);
      if (childName.empty() || !trim(rest).empty())
        throw std::invalid_argument(".include requires one path");
      ModelMap childModels;
      const std::string childFilter = active.empty() ? filter : std::string{};
      collect(files, resolve(path, childName), childFilter, params, childModels, stack, loaded,
              depth + 1, &params);
      for (auto& [childCorner, models] : childModels) {
        auto& target = out[active.empty() ? childCorner : active.front()];
        target.insert(target.end(), std::make_move_iterator(models.begin()),
                      std::make_move_iterator(models.end()));
      }
      continue;
    }
    if (head == ".LIB") {
      const std::string first = word(rest);
      if (first.empty()) throw std::invalid_argument(".lib requires a corner or virtual file path");
      bool external = false;
      std::string child;
      try {
        child = resolve(path, first);
        external = files.contains(child);
      } catch (const std::invalid_argument&) {
        external = false;
      }
      if (external) {
        const std::string childCorner = upper(word(rest));
        if (!safeToken(childCorner) || !trim(rest).empty())
          throw std::invalid_argument("external .lib requires path and corner");
        if (active.empty() && !filter.empty() && childCorner != filter) continue;
        ModelMap childModels;
        collect(files, child, childCorner, params, childModels, stack, loaded, depth + 1);
        for (auto& [unused, models] : childModels) {
          (void)unused;
          auto& target = out[active.empty() ? childCorner : active.front()];
          target.insert(target.end(), std::make_move_iterator(models.begin()),
                        std::make_move_iterator(models.end()));
        }
        continue;
      }
      const std::string local = upper(first);
      if (!safeToken(local) || !trim(rest).empty())
        throw std::invalid_argument("invalid local .lib corner");
      scopes.push_back(params);
      active.push_back(local);
      continue;
    }
    if (head == ".ENDL") {
      if (active.empty()) throw std::invalid_argument(".endl without local .lib");
      const auto name = upper(word(rest));
      if ((!name.empty() && name != active.back()) || !trim(rest).empty())
        throw std::invalid_argument(".endl corner mismatch");
      active.pop_back();
      params = std::move(scopes.back());
      scopes.pop_back();
      continue;
    }
    const std::string corner = active.empty() ? filter : active.front();
    if (!filter.empty() && !active.empty() && active.front() != filter) continue;
    if (head == ".PARAM") {
      for (const auto& [key, value] : assignments(rest)) params[key] = spiceValue(value, params);
      continue;
    }
    if (head == ".MODEL") out[corner].push_back(normalizeModel(line, params));
  }
  if (!active.empty()) throw std::invalid_argument("unterminated local .lib section in '" + path + "'");
  if (returnedParams) *returnedParams = std::move(params);
  stack.pop_back();
}

}  // namespace

Json foundry(const Json& args)
{
  if (!args.is_object()) throw std::invalid_argument("foundry arguments must be an object");
  const std::set<std::string> allowed{"action", "files", "entry", "corner",
                                      "model",  "w",     "l",     "variation"};
  for (const auto& [key, value] : args.items()) {
    (void)value;
    if (!allowed.contains(key)) throw std::invalid_argument("unsupported foundry field '" + key + "'");
  }
  const std::string action = args.contains("action") ? args.at("action").get<std::string>() : "select";
  if (action != "select" && action != "inspect")
    throw std::invalid_argument("action must be select or inspect");
  if (!args.contains("files") || !args.at("files").is_object() || args.at("files").empty() ||
      args.at("files").size() > 128)
    throw std::invalid_argument("foundry requires 1..128 virtual files");
  FileMap files;
  std::size_t total = 0;
  for (const auto& [raw, value] : args.at("files").items()) {
    if (!value.is_string()) throw std::invalid_argument("virtual file contents must be strings");
    const auto key = pathKey(raw);
    const auto text = value.get<std::string>();
    if (text.size() > 1024uz * 1024 || total > 4uz * 1024 * 1024 - text.size())
      throw std::invalid_argument("virtual files exceed size limits");
    total += text.size();
    if (!files.emplace(key, text).second)
      throw std::invalid_argument("duplicate canonical virtual file path");
  }
  if (!args.contains("entry") || !args.at("entry").is_string())
    throw std::invalid_argument("entry virtual path is required");
  const auto entry = pathKey(args.at("entry").get<std::string>());
  if (!files.contains(entry)) throw std::invalid_argument("entry virtual file is missing");
  const std::string requestedCorner =
    args.contains("corner") ? upper(args.at("corner").get<std::string>()) : "";
  const std::string requestedModel =
    args.contains("model") ? upper(args.at("model").get<std::string>()) : "";
  if ((!requestedCorner.empty() && !safeToken(requestedCorner)) ||
      (!requestedModel.empty() && !safeToken(requestedModel)))
    throw std::invalid_argument("corner/model must be safe identifiers");
  std::set<std::string> loaded;
  std::vector<std::string> stack;
  ModelMap found;
  collect(files, entry, requestedCorner, {}, found, stack, loaded, 0, nullptr);
  std::set<std::string> corners;
  for (const auto& [name, cards] : found)
    if (!name.empty() && !cards.empty()) corners.insert(name);
  if (!requestedCorner.empty() && !found.contains(requestedCorner))
    throw std::invalid_argument("requested corner has no model cards");
  if (action == "inspect") {
    Json catalog = Json::array();
    for (const auto& [name, cards] : found)
      for (const auto& card : cards)
        catalog.push_back({{"corner", name.empty() ? "default" : name}, {"card", card}});
    return {{"entry", entry},
            {"loadedFiles", stringArray(loaded)},
            {"corners", stringArray(corners)},
            {"models", std::move(catalog)}};
  }
  if (requestedCorner.empty() && corners.size() > 1)
    throw std::invalid_argument("select a named PDK corner");
  const std::string corner =
    requestedCorner.empty() && !corners.empty() ? *corners.begin() : requestedCorner;
  std::vector<std::string> cards;
  if (found.contains("")) cards.insert(cards.end(), found.at("").begin(), found.at("").end());
  if (!corner.empty() && found.contains(corner))
    cards.insert(cards.end(), found.at(corner).begin(), found.at(corner).end());
  if (cards.empty()) throw std::invalid_argument("selected corner contains no model cards");
  if (!args.contains("w") || !args.contains("l") || !args.at("w").is_number() ||
      !args.at("l").is_number())
    throw std::invalid_argument("foundry select requires numeric w and l in metres");
  std::string inlineText;
  if (!corner.empty()) inlineText = ".lib " + corner + "\n";
  for (const auto& card : cards) inlineText += card + "\n";
  if (!corner.empty()) inlineText += ".endl " + corner + "\n";
  Json request{{"action", "select"}, {"card", inlineText}, {"w", args.at("w")}, {"l", args.at("l")}};
  if (!corner.empty()) request["corner"] = corner;
  if (!requestedModel.empty()) request["model"] = requestedModel;
  Json result = process(request);
  result["sourceDialect"] = "SPICE/BSIM3-4";
  Json diagnostics = result.value("warnings", Json::array());
  static const std::set<std::string> nativeKeys{
    "vth0",  "u0",      "tox",     "toxe",    "k1",      "k2",     "phi",   "ua",     "ub",
    "uc",    "vsat",    "at",      "ute",     "tnom",    "eta0",   "rdsw",  "lint",   "wint",
    "dlc",   "dwc",     "pclm",    "pdiblc1", "pdiblc2", "cgso",   "cgdo",  "cgbo",   "cbd",
    "cbs",   "nfactor", "voff",    "kt1",     "kt2",     "lambda", "nch",   "dvt0",   "dvt1",
    "dvt2",  "dvt0w",   "dvt1w",   "dvt2w",   "k3",      "k3b",    "xj",    "js",     "jsw",
    "jswg",  "jss",     "jssw",    "jsswg",   "jsd",     "jsws",   "jswd",  "jswgs",  "jswgd",
    "cj",    "cjd",     "cjs",     "cjsw",    "cjswg",   "mj",     "mjd",   "mjs",    "mjsw",
    "mjswg", "pb",      "pbsw",    "pbswg",   "fc",      "xti",    "tt",    "igbmod", "gidlmod",
    "egidl", "aigbacc", "aigbinv", "bigbacc", "bigbinv", "agidl",  "bgidl", "cgidl",  "agisl",
    "bgisl", "cgisl",   "egisl",   "n"};
  auto& nativeModel = result["model"];
  auto& nativeParams = nativeModel["parameters"];
  std::string_view cardFields = result.at("normalizedCard").get_ref<const std::string&>();
  (void)word(cardFields);
  (void)word(cardFields);
  (void)word(cardFields);
  while (!cardFields.empty()) {
    const std::string field = word(cardFields);
    if (field.empty()) break;
    const auto equal = field.find('=');
    if (equal == std::string::npos) throw std::logic_error("normalized model card invariant failed");
    const std::string key = upper(field.substr(0, equal));
    if (key == "LEVEL" || key == "VERSION") continue;
    double value = 0;
    const std::string_view text(field.data() + equal + 1, field.size() - equal - 1);
    const auto parsed =
      std::from_chars(text.data(), text.data() + text.size(), value, std::chars_format::general);
    if (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || !std::isfinite(value))
      throw std::logic_error("normalized model card has nonnumeric value");
    std::string normalizedKey = key;
    for (char& c : normalizedKey)
      if (c >= 'A' && c <= 'Z') c += 32;
    if (normalizedKey == "tox" && nativeModel.at("level") == 54 && nativeParams.contains("toxe"))
      continue;
    if (!nativeParams.contains(normalizedKey)) nativeParams[normalizedKey] = value;
  }
  Json filtered = Json::array();
  for (const auto& diagnostic : diagnostics) {
    bool handled = false;
    if (diagnostic.is_string()) {
      const std::string text = diagnostic.get<std::string>();
      const std::string prefix = "native unsupported: ";
      if (text.starts_with(prefix) && nativeKeys.contains(text.substr(prefix.size()))) handled = true;
    }
    if (!handled) filtered.push_back(diagnostic);
  }
  diagnostics = std::move(filtered);
  const int level = nativeModel.at("level").get<int>();
  const std::string oxide = level == 54 ? "toxe" : "tox";
  bool compatible = level != 14 && nativeParams.contains("vth0") && nativeParams.contains("u0") &&
                    nativeParams.contains(oxide) && diagnostics.empty();
  for (const auto& [key, value] : nativeParams.items()) {
    (void)value;
    if (!nativeKeys.contains(key)) {
      diagnostics.push_back("native unsupported: " + key);
      compatible = false;
    }
  }
  nativeModel["nativeCompatible"] = compatible;
  Json variationResult = nullptr;
  if (args.contains("variation")) {
    const auto& variation = args.at("variation");
    if (variation.is_object()) {
      for (const auto& [key, value] : variation.items()) {
        (void)value;
        if (key != "seed" && key != "percent" && key != "parameters")
          throw std::invalid_argument("unsupported variation field '" + key + "'");
      }
    }
    if (!variation.is_object() || !variation.contains("seed") ||
        !variation.at("seed").is_number_integer() || !variation.contains("percent") ||
        !variation.at("percent").is_number() || variation.size() > 3)
      throw std::invalid_argument("variation requires seed and percent");
    const auto seed = variation.at("seed").get<std::int64_t>();
    const double percent = variation.at("percent").get<double>();
    if (seed < 0 || seed > 0x7fffffff || !std::isfinite(percent) || percent < 0 || percent > 0.5)
      throw std::invalid_argument("variation seed/percent out of range");
    auto& params = nativeModel["parameters"];
    std::set<std::string> keys;
    if (variation.contains("parameters")) {
      if (!variation.at("parameters").is_array() || variation.at("parameters").size() > 128)
        throw std::invalid_argument("variation parameters must be an array");
      for (const auto& item : variation.at("parameters")) {
        if (!item.is_string()) throw std::invalid_argument("variation keys must be strings");
        std::string key = upper(item.get<std::string>());
        for (char& c : key)
          if (c >= 'A' && c <= 'Z') c += 32;
        keys.insert(key);
      }
    } else {
      for (const auto& [key, value] : params.items()) {
        (void)value;
        if (nativeKeys.contains(key)) keys.insert(key);
      }
    }
    Json applied = Json::object();
    for (const auto& key : keys) {
      if (!params.contains(key) || !params.at(key).is_number())
        throw std::invalid_argument("variation parameter missing or nonnumeric: " + key);
      const double nominal = params.at(key).get<double>();
      std::uint64_t hash = 1469598103934665603ull;
      const std::string identity = std::to_string(seed)
                                     .append("/")
                                     .append(nativeModel.at("name").get<std::string>())
                                     .append("/")
                                     .append(corner)
                                     .append("/")
                                     .append(key);
      for (const unsigned char c : identity) {
        hash ^= c;
        hash *= 1099511628211ull;
      }
      const double unit = static_cast<double>(hash >> 11u) / 9007199254740992.0;
      const double factor = 1.0 + (2 * unit - 1.0) * percent;
      const double varied = nominal * factor;
      if (!std::isfinite(varied)) throw std::invalid_argument("variation overflow");
      params[key] = varied;
      applied[key] = {{"nominal", nominal}, {"value", varied}, {"factor", factor}};
    }
    variationResult = {{"seed", seed}, {"percent", percent}, {"applied", std::move(applied)}};
    std::string normalized = ".model " + nativeModel.at("name").get<std::string>() + " " +
                             upper(nativeModel.at("type").get<std::string>());
    if (!nativeModel.at("version").get<std::string>().empty())
      normalized += " VERSION=" + nativeModel.at("version").get<std::string>();
    normalized += " LEVEL=" + std::to_string(level);
    for (const auto& [key, value] : params.items()) {
      const std::string spiceKey = key == "toxe" ? "TOX" : upper(key);
      normalized += " " + spiceKey + "=" + numeric(value.get<double>());
    }
    result["normalizedCard"] = normalized;
  }
  if (!variationResult.is_null()) result["variation"] = std::move(variationResult);
  result["entry"] = entry;
  result["loadedFiles"] = stringArray(loaded);
  result["diagnostics"] = std::move(diagnostics);
  return result;
}

}  // namespace scadagent::eda
