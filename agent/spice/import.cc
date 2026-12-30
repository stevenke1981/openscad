#include "agent.h"
#include <cstddef>
#include <system_error>
#include <utility>
#include "spice.h"
#include "../models/models.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace scadagent {
namespace {
constexpr std::size_t max_bytes = 1024uz * 1024, max_line = 4096, max_parts = 2048, max_steps = 100000,
                      max_name = 128;

std::string upper(std::string_view s)
{
  std::string r(s);
  for (char& c : r)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return r;
}
std::string lower(std::string_view s)
{
  std::string r(s);
  for (char& c : r)
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  return r;
}
std::string_view trim(std::string_view s)
{
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) s.remove_prefix(1);
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
  return s;
}
std::vector<std::string_view> split(std::string_view s)
{
  std::vector<std::string_view> out;
  for (std::size_t p = 0; p < s.size();) {
    while (p < s.size() && (s[p] == ' ' || s[p] == '\t')) ++p;
    if (p == s.size()) break;
    const auto start = p;
    while (p < s.size() && s[p] != ' ' && s[p] != '\t') ++p;
    out.push_back(s.substr(start, p - start));
  }
  return out;
}
bool identifier(std::string_view s)
{
  if (s.empty() || s.size() > max_name) return false;
  for (const unsigned char c : s)
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
          c == '.' || c == '$' || c == ':' || c == '-'))
      return false;
  return true;
}
double number(std::string_view s, std::string_view where)
{
  if (s.empty()) throw std::invalid_argument(std::string(where) + " must be a finite SI number");
  const char *first = s.data(), *last = first + s.size();
  if (*first == '+') ++first;
  double base = 0;
  const auto p = std::from_chars(first, last, base, std::chars_format::general);
  if (p.ec != std::errc{} || p.ptr == first || !std::isfinite(base))
    throw std::invalid_argument(std::string(where) + " must be a finite SI number");
  const auto suffix = lower({p.ptr, static_cast<std::size_t>(last - p.ptr)});
  double scale = 1;
  if (suffix == "t") scale = 1e12;
  else if (suffix == "g") scale = 1e9;
  else if (suffix == "meg") scale = 1e6;
  else if (suffix == "k") scale = 1e3;
  else if (suffix == "m") scale = 1e-3;
  else if (suffix == "u") scale = 1e-6;
  else if (suffix == "n") scale = 1e-9;
  else if (suffix == "p") scale = 1e-12;
  else if (suffix == "f") scale = 1e-15;
  else if (!suffix.empty())
    throw std::invalid_argument(std::string(where) + " has an unsupported SI suffix");
  const double value = base * scale;
  if (!std::isfinite(value)) throw std::invalid_argument(std::string(where) + " must be finite");
  return value;
}

Json makeComponent(const std::vector<std::string_view>& w, std::size_t line)
{
  const std::string where = "SPICE line " + std::to_string(line) + ": ";
  if (w.empty() || !identifier(w[0])) throw std::invalid_argument(where + "invalid component name");
  const char type = upper(w[0].substr(0, 1))[0];
  if (std::string_view("RCLVIDQMX").find(type) == std::string_view::npos)
    throw std::invalid_argument(where + "unsupported component type");
  Json item{{"name", w[0]}, {"type", std::string(1, type)}};
  const auto pin = [&](const char *key, std::size_t index) {
    if (index >= w.size() || !identifier(w[index]))
      throw std::invalid_argument(where + "invalid terminal name");
    item[key] = w[index];
  };
  const auto model = [&](std::size_t index) {
    if (index >= w.size() || !identifier(w[index]))
      throw std::invalid_argument(where + "invalid model name");
    item["model"] = upper(w[index]);
  };
  if (type == 'R' || type == 'C' || type == 'L' || type == 'V' || type == 'I') {
    const bool source = type == 'V' || type == 'I';
    if (w.size() != 4 && !(source && w.size() == 5))
      throw std::invalid_argument(where + "expected name, two nodes, and value");
    pin("a", 1);
    pin("b", 2);
    const std::size_t value_index = w.size() - 1;
    if (w.size() == 5 && upper(w[3]) != "DC")
      throw std::invalid_argument(where + "only DC sources are supported");
    item["value"] = number(w[value_index], "component value");
  } else if (type == 'D') {
    if (w.size() != 4) throw std::invalid_argument(where + "expected name, two nodes, and model");
    pin("a", 1);
    pin("b", 2);
    model(3);
  } else if (type == 'Q') {
    if (w.size() != 5)
      throw std::invalid_argument(where + "expected name, collector, base, emitter, and model");
    pin("c", 1);
    pin("b", 2);
    pin("e", 3);
    model(4);
  } else if (type == 'M') {
    if (w.size() != 8 || upper(w[6]) != "L=10U" || upper(w[7]) != "W=10U")
      throw std::invalid_argument(where + "expected model and fixed L=10u W=10u parameters");
    pin("d", 1);
    pin("g", 2);
    pin("s", 3);
    pin("bulk", 4);
    model(5);
  } else {
    if (w.size() != 5)
      throw std::invalid_argument(where + "expected name, plus, minus, output, and model");
    pin("plus", 1);
    pin("minus", 2);
    pin("out", 3);
    model(4);
  }
  return item;
}

struct Deck {
  Json components = Json::array();
  std::map<std::string, std::string> definitions;
  bool transient = false, uic = false;
  double step = 0;
  std::size_t steps = 0;
};
void addDefinition(Deck& deck, const std::string& name, std::string text, std::size_t line)
{
  if (!deck.definitions.emplace(upper(name), std::move(text)).second)
    throw std::invalid_argument("SPICE line " + std::to_string(line) + ": duplicate model definition");
}
}  // namespace

Json importSpice(const std::string& text)
{
  if (text.empty()) throw std::invalid_argument("SPICE input must include a title");
  if (text.size() > max_bytes) throw std::invalid_argument("SPICE input exceeds 1048576 bytes");
  for (const unsigned char c : text)
    if ((c < 0x20 && c != '\n' && c != '\r' && c != '\t') || c == 0x7f)
      throw std::invalid_argument("SPICE input contains a control character");

  std::vector<std::string_view> lines;
  for (std::size_t start = 0; start < text.size();) {
    const std::size_t end = text.find('\n', start);
    const std::size_t count = (end == std::string::npos ? text.size() : end) - start;
    if (count > max_line) throw std::invalid_argument("SPICE line exceeds 4096 bytes");
    lines.push_back(trim(std::string_view(text).substr(start, count)));
    start = end == std::string::npos ? text.size() : end + 1;
  }

  std::size_t pos = 0;
  bool title = false;
  for (; pos < lines.size(); ++pos) {
    const auto line = lines[pos];
    if (line.empty()) continue;
    if (line.front() == '.') {
      const auto words = split(line);
      if (words.size() < 2 || lower(words[0]) != ".title")
        throw std::invalid_argument("SPICE input must start with a title");
    }
    title = true;
    ++pos;
    break;
  }
  if (!title) throw std::invalid_argument("SPICE input must include a title");

  Deck deck;
  std::set<std::string> names;
  bool ended = false, analysis = false, option = false, subckt = false;
  std::string subckt_text;
  std::size_t subckt_line = 0;
  std::string subckt_name;
  for (; pos < lines.size(); ++pos) {
    const std::size_t line_no = pos + 1;
    const auto line = lines[pos];
    if (line.empty() || line.front() == '*') continue;
    if (ended) throw std::invalid_argument("SPICE input has content after .end");
    const auto words = split(line);
    if (words.empty()) continue;
    const std::string op = lower(words[0]);
    if (subckt) {
      if (op == ".ends") {
        if (words.size() != 2 || upper(words[1]) != subckt_name)
          throw std::invalid_argument("SPICE line " + std::to_string(line_no) + ": mismatched .ends");
        subckt_text += "\n.ends " + subckt_name;
        addDefinition(deck, subckt_name, std::exchange(subckt_text, {}), subckt_line);
        subckt = false;
      } else {
        if (op.starts_with('.'))
          throw std::invalid_argument("SPICE line " + std::to_string(line_no) +
                                      ": unsupported subcircuit directive");
        if (!subckt_text.empty()) subckt_text.push_back('\n');
        subckt_text.append(line);
      }
      continue;
    }
    if (op == ".end") {
      if (words.size() != 1) throw std::invalid_argument(".end takes no arguments");
      ended = true;
    } else if (op == ".op") {
      if (words.size() != 1 || analysis)
        throw std::invalid_argument("SPICE accepts one .op or .tran directive");
      analysis = true;
    } else if (op == ".tran") {
      if ((words.size() != 3 && words.size() != 4) || analysis)
        throw std::invalid_argument(".tran requires step, stop, and optional uic");
      deck.step = number(words[1], ".tran step");
      const double stop = number(words[2], ".tran stop");
      if (deck.step <= 0 || stop <= 0) throw std::invalid_argument(".tran values must be positive");
      const double count = stop / deck.step, rounded = std::round(count);
      if (!std::isfinite(count) || rounded < 1 || rounded > static_cast<double>(max_steps) ||
          std::abs(count - rounded) > 1e-9 * std::max(1.0, std::abs(count)))
        throw std::invalid_argument(
          ".tran stop must be an integer multiple of step within 100000 steps");
      if (words.size() == 4) {
        if (lower(words[3]) != "uic")
          throw std::invalid_argument("only the .tran uic flag is supported");
        deck.uic = true;
      }
      deck.transient = true;
      deck.steps = static_cast<std::size_t>(rounded);
      analysis = true;
    } else if (op == ".option") {
      if (option || words.size() != 2 || lower(words[1]) != "filetype=ascii")
        throw std::invalid_argument("only one .option filetype=ascii is supported");
      option = true;
    } else if (op == ".model") {
      if (words.size() < 4) throw std::invalid_argument(".model definition is incomplete");
      addDefinition(deck, std::string(words[1]), std::string(line), line_no);
    } else if (op == ".subckt") {
      if (words.size() != 5 || upper(words[1]) != "OPAMP" || upper(words[2]) != "PLUS" ||
          upper(words[3]) != "MINUS" || upper(words[4]) != "OUT")
        throw std::invalid_argument("only the generated OPAMP subcircuit is supported");
      subckt = true;
      subckt_name = "OPAMP";
      subckt_line = line_no;
      subckt_text.assign(line);
    } else if (op.starts_with('.')) {
      throw std::invalid_argument("SPICE line " + std::to_string(line_no) + ": unsupported directive");
    } else {
      if (deck.components.size() >= max_parts)
        throw std::invalid_argument("SPICE input exceeds 2048 components");
      Json item = makeComponent(words, line_no);
      const std::string name = item["name"].get<std::string>();
      if (!names.insert(name).second)
        throw std::invalid_argument("SPICE line " + std::to_string(line_no) +
                                    ": duplicate component name");
      deck.components.push_back(std::move(item));
    }
  }
  if (subckt) throw std::invalid_argument("SPICE subcircuit is missing .ends");
  if (!ended) throw std::invalid_argument("SPICE input is missing .end");
  if (!analysis) throw std::invalid_argument("SPICE input requires .op or .tran");
  if (deck.components.empty())
    throw std::invalid_argument("SPICE input must include at least one component");

  std::map<std::string, std::string> expected;
  for (const Json& item : deck.components) {
    const Json info = device(item);
    if (!info.is_object() || !info.contains("definition") || !info["definition"].is_string())
      throw std::invalid_argument("device validator returned an invalid definition");
    const std::string definition = info["definition"].get<std::string>();
    if (!definition.empty()) expected.emplace(upper(item["model"].get<std::string>()), definition);
  }
  for (const auto& [name, definition] : expected) {
    const auto found = deck.definitions.find(name);
    if (found == deck.definitions.end() || found->second != definition)
      throw std::invalid_argument("SPICE definition for model '" + name +
                                  "' must exactly match the generated definition");
  }
  if (deck.definitions.size() != expected.size())
    throw std::invalid_argument("SPICE input contains an unused or unsupported model definition");

  Json result{{"components", std::move(deck.components)}};
  if (deck.transient) {
    result["step"] = deck.step;
    result["steps"] = deck.steps;
    result["uic"] = deck.uic;
  }
  (void)netlist(result);
  return result;
}

}  // namespace scadagent
