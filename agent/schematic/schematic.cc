#include "schematic.h"
#include "agent.h"
#include "models/models.h"
#include "schematic/custom.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent {
namespace {
std::string escape(const std::string& raw)
{
  std::string result;
  for (const unsigned char c : raw) {
    if (c < 32) throw std::invalid_argument("Control character in schematic label");
    if (c == '&') result += "&amp;";
    else if (c == '<') result += "&lt;";
    else if (c == '>') result += "&gt;";
    else result += static_cast<char>(c);
  }
  return result;
}

std::string label(const Json& part)
{
  if (part.contains("model")) return part.at("model").get<std::string>();
  const auto type = part.at("type").get<std::string>();
  double v = part.at("value");
  std::string prefix;
  if (v != 0) {
    constexpr std::array units{"p", "n", "u", "m", "", "k", "M", "G", "T"};
    const int i = std::clamp(static_cast<int>(std::floor(std::log10(std::abs(v)) / 3)), -4, 4);
    prefix = units.at(i + 4);
    v /= std::pow(1000.0, i);
  }
  std::ostringstream out;
  out << v << " " << prefix
      << (type == "R"   ? "Ω"
          : type == "I" ? "A"
          : type == "C" ? "F"
          : type == "L" ? "H"
                        : "V");
  if (part.contains("waveform")) out << " · " << part.at("waveform").at("type").get<std::string>();
  if (part.contains("ac")) out << " · AC " << part.at("ac").get<double>();
  return out.str();
}

void text(std::ostringstream& svg, int x, int y, const std::string& value, const char *style = "name",
          const char *anchor = "middle")
{
  svg << "<text x='" << x << "' y='" << y << "' class='" << style << "' text-anchor='" << anchor << "'>"
      << escape(value) << "</text>\n";
}

struct Pin {
  int x, y;
  const char *label;
};
struct Symbol {
  std::string name, value, path;
  std::vector<Pin> pins;
  std::vector<std::string> nets;
  int x = 0, y = 0, angle = 0;
  bool voltage = false;
};

Symbol symbol(Json part)
{
  const auto type = part.at("type").get<std::string>();
  Symbol s;
  s.name = part.at("name");
  const auto original = part;
  if (type == "V" || type == "I")
    for (const auto *k : {"ac", "phase", "waveform"}) part.erase(k);
  const auto info = device(part);
  s.value = label(original);
  s.nets = info.at("pins").get<std::vector<std::string>>();
  if (s.name.size() > 22 || s.value.size() > 30)
    throw std::invalid_argument("Shorten the schematic reference or model label");
  for (const auto& n : s.nets)
    if (n.size() > 16) throw std::invalid_argument("Limit schematic net labels to 16 characters");
  s.pins = {{.x = -80, .y = 0, .label = "a"}, {.x = 80, .y = 0, .label = "b"}};
  if (type == "R") s.path = "M-80 0H-36l6 -12 12 24 12 -24 12 24 12 -24 12 24 6 -12H80";
  else if (type == "C") s.path = "M-80 0H-6M-6 -24V24M6 -24V24M6 0H80";
  else if (type == "L")
    s.path = "M-80 0H-40a10 10 0 0 1 20 0a10 10 0 0 1 20 0a10 10 0 0 1 20 0a10 10 0 0 1 20 0H80";
  else if (type == "D") s.path = "M-80 0H-17M-17 -21V21L17 0ZM17 -21V21M17 0H80";
  else if (type == "V" || type == "I") {
    s.path = "M-80 0H-28a28 28 0 1 1 56 0a28 28 0 1 1 -56 0M28 0H80";
    s.voltage = type == "V";
    s.path += s.voltage ? "M-19 0h12M-13 -6v12" : "M-15 0H15M6 -7L15 0L6 7";
  } else if (type == "X") {
    s.path = "M-80 -20H-30M-80 20H-30M-30 -46V46L43 0ZM43 0H80M-22 -20H-10M-16 -26V-14M-22 20H-10";
    s.pins = {{.x = -80, .y = -20, .label = "+"},
              {.x = -80, .y = 20, .label = "-"},
              {.x = 80, .y = 0, .label = "out"}};
  } else if (type == "Q" || type == "M") {
    const bool mos = type == "M";
    s.path = "M-80 0H-18M-18 -30V30";
    if (mos) {
      s.path += "M-9 -32V-19M-9 -6V6M-9 19V32M-9 -26H30V-52H80M-9 26H30V52H80M-9 0H80";
      s.pins = {{.x = 80, .y = -52, .label = "D"},
                {.x = -80, .y = 0, .label = "G"},
                {.x = 80, .y = 52, .label = "S"},
                {.x = 80, .y = 0, .label = "B"}};
    } else {
      s.path += "M-18 -12L30 -40H80M-18 12L30 40H80";
      const auto& def = info.at("definition").get_ref<const std::string&>();
      s.path += def.contains(" PNP(") ? "M8 18L-5 20L0 32" : "M8 36L21 35L16 23";
      s.pins = {{.x = 80, .y = -40, .label = "C"},
                {.x = -80, .y = 0, .label = "B"},
                {.x = 80, .y = 40, .label = "E"}};
    }
  } else throw std::invalid_argument("Use uppercase schematic device types");
  return s;
}
Pin transform(Pin p, int angle)
{
  for (int i = 0; i < angle; i += 90) p = {.x = -p.y, .y = p.x, .label = p.label};
  return p;
}
void draw(std::ostringstream& svg, const Symbol& s, bool ladder)
{
  svg << "<g transform='translate(" << s.x << " " << s.y << ")'>\n"
      << "<path class='symbol' transform='rotate(" << s.angle << ")' d='" << s.path
      << (s.voltage ? (s.angle % 180 == 0 ? "M7 0h12" : "M13 -6v12") : "") << "'/>\n";
  const bool upright = s.angle % 180 == 90;
  if (ladder && upright) {
    text(svg, 48, -6, s.name, "name", "start");
    text(svg, 48, 19, s.value, "value", "start");
  } else {
    const int offset = upright || s.pins.size() > 2 ? 0 : 28;
    text(svg, 0, ladder ? -58 : -117 + offset, s.name);
    text(svg, 0, ladder ? -33 : -94 + offset, s.value, "value");
  }
  for (std::size_t i = 0; i < s.pins.size(); ++i) {
    const auto p = transform(s.pins[i], s.angle);
    svg << "<circle class='node' cx='" << p.x << "' cy='" << p.y << "' r='4'/>";
    if (ladder) continue;
    if (!upright) {
      text(svg, p.x + (p.x < 0 ? -16 : 16), p.y - 9, s.nets[i], "net", p.x < 0 ? "end" : "start");
      if (s.pins.size() > 2) text(svg, p.x + (p.x < 0 ? 19 : -19), p.y - 10, p.label, "pin");
    } else {
      const int row = static_cast<int>(i) * 19;
      const int lx = p.y < 0 ? -86 : 86;
      const int ly = p.y < 0 ? -70 + row : 24 + row;
      svg << "<path class='leader' d='M" << p.x << " " << p.y << "L" << lx << " " << ly << "'/>";
      text(svg, lx, ly - 4, std::string(p.label) + " " + s.nets[i], "pin", p.y < 0 ? "end" : "start");
    }
  }
  svg << "</g>\n";
}

int coordinate(const Json& entry, const char *field, int max)
{
  const auto& v = entry.at(field);
  if (!v.is_number_integer() || v < 0 || v > max)
    throw std::invalid_argument(std::string(field) + " must be a bounded grid integer");
  return v.get<int>();
}
}  // namespace

Json schematic(const Json& args)
{
  const auto& parts = args.at("components");
  const Json custom = args.value("custom", Json::array());
  const auto total = parts.size() + custom.size();
  if (!parts.is_array() || total == 0 || total > 128)
    throw std::invalid_argument("Provide 1 to 128 schematic components");
  std::vector<Symbol> items;
  std::map<std::string, std::size_t> refs;
  Json nets = Json::object();
  for (const auto& part : parts) {
    if (!refs.emplace(part.at("name").get<std::string>(), items.size()).second)
      throw std::invalid_argument("Duplicate schematic reference");
    auto& item = items.emplace_back(symbol(part));
    for (std::size_t i = 0; i < item.pins.size(); ++i)
      nets[item.nets[i]].push_back(
        {{"ref", item.name},
         {"terminal", item.pins[i].label},
         {"pad", part.contains("pinMap") ? part.at("pinMap")[i].get<std::size_t>() : i + 1}});
  }
  for (const auto& part : custom) {
    const auto name = part.at("name").get<std::string>();
    if (!refs.emplace(name, refs.size()).second)
      throw std::invalid_argument("Duplicate schematic reference");
    for (const auto& pin : part.at("pins"))
      if (pin.at("noConnect") != true)
        nets[pin.at("net").get<std::string>()].push_back(
          {{"ref", name}, {"terminal", pin.at("name")}, {"pad", pin.at("number")}});
  }
  const bool ladder =
    custom.empty() &&
    std::ranges::all_of(
      items, [](const Symbol& item) { return item.name.size() <= 14 && item.value.size() <= 20; }) &&
    !args.contains("symbols") && items.size() == 3 && items[0].nets.size() == 2 &&
    items[1].nets.size() == 2 && items[2].nets.size() == 2 && items[0].nets[0] == items[1].nets[0] &&
    items[1].nets[1] == items[2].nets[0] && items[0].nets[1] == "0" && items[2].nets[1] == "0";
  int width = 1000, height = 520;
  if (ladder) {
    for (int i = 0; i < 3; ++i) {
      items[i].x = 194 + 260 * i;
      items[i].y = i == 1 ? 214 : 316;
      items[i].angle = i == 1 ? 0 : 90;
    }
  } else {
    Json positions = Json::array();
    if (args.contains("symbols")) positions = args.at("symbols");
    else {
      const std::size_t across = items.size() == 4 ? 2 : 3;
      for (std::size_t i = 0; i < items.size(); ++i)
        positions.push_back({{"name", items[i].name}, {"x", i % across}, {"y", i / across}});
    }
    if (!positions.is_array() || positions.size() != items.size())
      throw std::invalid_argument("Provide one grid position for every symbol");
    std::set<std::string> placed;
    std::set<std::pair<int, int>> grid;
    int columns = 1, rows = 1;
    for (const auto& entry : positions) {
      const auto ref = entry.at("name").get<std::string>();
      if (!refs.contains(ref) || refs.at(ref) >= items.size() || !placed.insert(ref).second)
        throw std::invalid_argument("Unknown or duplicate symbol " + ref);
      const int x = coordinate(entry, "x", 15), y = coordinate(entry, "y", 63);
      if (!grid.emplace(x, y).second) throw std::invalid_argument("Schematic symbols overlap");
      auto& item = items.at(refs.at(ref));
      item.x = 272 + 500 * x;
      item.y = 258 + 252 * y;
      item.angle = entry.contains("rotation") ? coordinate(entry, "rotation", 270) : 0;
      if (item.angle % 90 != 0) throw std::invalid_argument("Use a multiple of 90 degrees");
      columns = std::max(columns, x + 1);
      rows = std::max(rows, y + 1);
    }
    width = std::max(720, 44 + 500 * columns);
    if (columns == 1)
      for (auto& item : items) item.x = width / 2;
    height = items.empty() ? 150 : 176 + 252 * rows;
  }
  // Symbols of the component editor have any size and pin count. Stack them below the grid.
  std::string extra;
  for (const auto& part : custom) {
    const auto drawing = custom_symbol::draw(part, height - 50);
    extra += drawing.svg;
    width = std::max(width, drawing.width);
    height += drawing.height + 20;
  }
  const auto title = args.value("title", std::string("Circuit schematic"));
  if (title.size() > 48) throw std::invalid_argument("Schematic title exceeds 48 UTF-8 bytes");
  width = std::max(width, static_cast<int>(title.size()) * 26 + 76);
  std::ostringstream svg;
  svg << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 " << width << " " << height
      << "' role='img'>\n<title>" << escape(title) << "</title>\n";
  svg << R"SVG(<style>
text{font-family:Arial,sans-serif;fill:#172c45;font-size:18px}
.name{font-weight:700;font-size:20px}.value{fill:#465e78}
.net,.pin{fill:#06766d;font-family:monospace;font-weight:bold;font-size:16px}
.pin{font-size:13px;fill:#425c76}.symbol,.wire,.leader{fill:none;stroke-linejoin:round;stroke-linecap:round;stroke-width:3;stroke:#172c45}
.wire,.leader{stroke:#078879}.leader{stroke-width:1.5}.node{fill:#078879}
.head{fill:#fff;font-size:26px;font-weight:bold}.caption{font-size:14px;fill:#4e6677}
.kicker{font-size:11px;letter-spacing:2px;font-weight:bold;fill:#72dfce}
</style>
<defs><pattern id='grid' width='20' height='20' patternUnits='userSpaceOnUse'><circle cx='4' cy='4' r='1.1' fill='#d9e4e6'/></pattern></defs>
<rect width='100%' height='100%' fill='#f8fbfb'/>
<rect width='100%' height='100%' fill='url(#grid)'/>
<rect width='100%' height='94' fill='#172c45'/>
)SVG";
  text(svg, 38, 30, "OPENSCAD   /   ELECTRONICS", "kicker", "start");
  text(svg, 38, 68, title, "head", "start");
  if (ladder) {
    svg << "<path class='wire' d='M194 236V214H374M534 214H714V236M194 396V418H714V396M454 418V436m-15 "
           "0h30m-25 6h20m-15 6h10'/><circle class='node' cx='454' cy='418' r='4'/>";
    text(svg, 194, 196, items[0].nets[0], "net");
    text(svg, 714, 196, items[2].nets[0], "net");
    text(svg, 485, 442, "0", "net");
  }
  for (const auto& item : items) draw(svg, item, ladder);
  svg << extra;
  text(svg, 34, height - 23,
       ladder ? "0   /   Ground" : "Matching net labels are connected.   0 = ground", "caption",
       "start");
  text(svg, width - 34, height - 23,
       std::to_string(total) + " devices   /   " + std::to_string(nets.size()) + " nets", "caption",
       "end");
  svg << "</svg>\n";
  Json result{{"svg", svg.str()},
              {"components", parts},
              {"nets", nets},
              {"layout", ladder ? "wired" : "named_ports"}};
  if (!custom.empty()) {
    Json list = Json::array();
    for (auto part : custom) {
      part.erase("symbol");
      list.push_back(std::move(part));
    }
    result["custom"] = std::move(list);
  }
  return result;
}
}  // namespace scadagent
