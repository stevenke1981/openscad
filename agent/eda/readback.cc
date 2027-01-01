#include "readback.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iomanip>
#include <ios>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <system_error>
#include <vector>
#include "agent.h"
#include "pads/pads.h"

namespace scadagent::eda {
namespace {
using Point = std::pair<std::int64_t, std::int64_t>;

double gridSteps(double value, int places, const std::string& field)
{
  std::int64_t scale = 1;
  for (int i = 0; i < places; ++i) scale *= 10;
  const double raw = value * static_cast<double>(scale);
  if (!std::isfinite(raw) || std::abs(raw) > 9.0e18)
    throw std::invalid_argument(field + " is outside the supported range");
  return raw;
}

// Nearest grid step. Only positions may lie between two steps, as those of parts at any angle do.
std::int64_t nearest(double value, int places, const std::string& field)
{
  return static_cast<std::int64_t>(std::llround(gridSteps(value, places, field)));
}

std::int64_t scaled(double value, int places, const std::string& field)
{
  const auto integral = nearest(value, places, field);
  if (std::abs(gridSteps(value, places, field) - static_cast<double>(integral)) > 1e-6)
    throw std::invalid_argument(field + " is off the supported coordinate grid");
  return integral;
}

double numeric(const Json& item, const char *key)
{
  if (!item.contains(key) || !item.at(key).is_number())
    throw std::invalid_argument(std::string("missing numeric field ") + key);
  return item.at(key).get<double>();
}

std::string stringValue(const Json& item, const char *key)
{
  if (!item.contains(key) || !item.at(key).is_string())
    throw std::invalid_argument(std::string("missing string field ") + key);
  return item.at(key).get<std::string>();
}

double fieldNumber(const Json& item, const char *key, double fallback)
{
  return item.contains(key) ? numeric(item, key) : fallback;
}

std::string fieldString(const Json& item, const char *key)
{
  return item.contains(key) ? stringValue(item, key) : std::string{};
}

std::string joinPoint(Point p)
{
  return std::to_string(p.first) + "," + std::to_string(p.second);
}

// Convex shape of a general pad in nanometres: its corners and twice the radius that widens it.
struct PadShape {
  std::vector<Point> points;
  std::int64_t width = 0;
  auto operator<=>(const PadShape&) const = default;
};

// Aperture in nanometres and microdegrees: rectangle with a corner radius, turned counterclockwise,
// or the shapes of a general pad.
struct ApertureSize {
  std::int64_t width = 0, height = 0, bend = 0, rotation = 0;  // bend is twice the corner radius
  std::vector<PadShape> shapes{};
  bool round() const { return shapes.empty() && width == height && bend == width; }
};

// One form for equal copper: a polygon starts at its smallest corner and turns one way, a line has its
// smaller end first, and the shapes are sorted and listed once.
void canonical(std::vector<PadShape>& shapes)
{
  for (auto& shape : shapes) {
    auto& points = shape.points;
    std::ranges::rotate(points, std::ranges::min_element(points));
    if (points.size() > 2 && points.back() < points[1]) std::reverse(points.begin() + 1, points.end());
  }
  std::ranges::sort(shapes);
  const auto doubled = std::ranges::unique(shapes);
  shapes.erase(doubled.begin(), doubled.end());
}

// What the Gerber aperture of a general pad has to show, from the design.
std::vector<PadShape> padShapes(const pads::Outline& outline, double grow)
{
  std::vector<PadShape> result;
  for (const auto& shape : outline.shapes) {
    PadShape item{.points = {}, .width = nearest(2 * (shape.radius + grow), 6, "pad shape radius")};
    for (const auto& p : shape.points) {
      const Point at{nearest(p[0], 6, "pad shape x"), nearest(p[1], 6, "pad shape y")};
      if (item.points.empty() || item.points.back() != at) item.points.push_back(at);
    }
    if (item.points.size() > 1 && item.points.front() == item.points.back()) item.points.pop_back();
    if (item.points.size() > 2 || item.width > 0) result.push_back(std::move(item));
  }
  canonical(result);
  return result;
}

std::string flashKey(char polarity, const ApertureSize& size, Point p)
{
  std::string key = std::string(1, polarity) + ":F:" + std::to_string(size.width);
  if (!size.shapes.empty()) {
    for (const auto& shape : size.shapes) {
      key += ";" + std::to_string(shape.width);
      for (const auto& point : shape.points) key += " " + joinPoint(point);
    }
  } else if (!size.round())
    key += "x" + std::to_string(size.height) + "r" + std::to_string(size.bend) + "a" +
           std::to_string(size.rotation);
  return key + ":" + joinPoint(p);
}

std::string flashKey(char polarity, std::int64_t diameter, Point p)
{
  return flashKey(polarity, {.width = diameter, .height = diameter, .bend = diameter}, p);
}

std::string strokeKey(char polarity, std::int64_t width, Point a, Point b)
{
  return std::string(1, polarity) + ":S:" + std::to_string(width) + ":" + joinPoint(a) + ":" +
         joinPoint(b);
}

std::vector<std::vector<std::string>> parseCsv(std::string_view input)
{
  std::vector<std::vector<std::string>> rows;
  std::vector<std::string> row;
  std::string cell;
  bool quoted = false;
  for (std::size_t i = 0; i < input.size(); ++i) {
    const char ch = input[i];
    if (quoted) {
      if (ch == '"') {
        if (i + 1 < input.size() && input[i + 1] == '"') {
          cell += '"';
          ++i;
        } else quoted = false;
      } else cell += ch;
    } else if (ch == '"') {
      if (!cell.empty()) throw std::invalid_argument("unsupported CSV quote position");
      quoted = true;
    } else if (ch == ',') {
      row.push_back(std::move(cell));
      cell.clear();
    } else if (ch == '\n') {
      if (!cell.empty() && cell.back() == '\r') cell.pop_back();
      row.push_back(std::move(cell));
      cell.clear();
      rows.push_back(std::move(row));
      row.clear();
    } else cell += ch;
  }
  if (quoted) throw std::invalid_argument("unterminated CSV quote");
  if (!cell.empty() || !row.empty()) {
    row.push_back(std::move(cell));
    rows.push_back(std::move(row));
  }
  return rows;
}

std::string csvField(std::string value, bool formulaGuard)
{
  std::string result = "\"";
  const auto first = value.find_first_not_of(" \t\r\n");
  if (formulaGuard && first != std::string::npos && std::string_view("+-=@").contains(value[first]))
    result += '\'';
  for (char const ch : value) {
    if (ch == '"') result += '"';
    result += ch;
  }
  result += '"';
  return result;
}

std::string csvNumber(double value)
{
  std::ostringstream out;
  out << std::fixed << std::setprecision(6) << value;
  return out.str();
}

struct ParsedGerber {
  std::vector<std::string> events;
  std::vector<std::string> regions;
  std::map<std::string, ApertureSize> macros;
  bool format46 = false;
  bool metric = false;
  bool ended = false;
  std::size_t apertureCount = 0;
};

std::int64_t integer(std::string_view text, const std::string& what)
{
  std::int64_t result = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), result);
  if (error != std::errc{} || end != text.data() + text.size())
    throw std::invalid_argument("unsupported Gerber " + what);
  return result;
}

std::vector<std::int64_t> gerberNumbers(std::string_view text, char separator)
{
  std::vector<std::int64_t> values;
  while (true) {
    const auto end = text.find(separator);
    const std::string item(text.substr(0, end));
    std::size_t used = 0;
    double value = 0;
    try {
      value = std::stod(item, &used);
    } catch (...) {
      throw std::invalid_argument("invalid Gerber aperture dimension");
    }
    if (used != item.size()) throw std::invalid_argument("invalid Gerber aperture dimension");
    values.push_back(scaled(value, 6, "Gerber aperture"));
    if (end == std::string_view::npos) return values;
    text.remove_prefix(end + 1);
  }
}

using Primitives = std::vector<std::vector<std::int64_t>>;

// Reads a rounded rectangle back from its primitives and accepts only a complete one: one or two
// centred bars (21) and the circles (1) of every distinct corner, all with one rotation.
ApertureSize roundedMacro(const Primitives& primitives)
{
  constexpr std::int64_t unit = 1'000'000;
  std::vector<std::pair<std::int64_t, std::int64_t>> bars;
  std::set<Point> corners;
  std::int64_t diameter = 0, rotation = 0;
  bool first = true;
  const auto require = [](bool ok) {
    if (!ok) throw std::invalid_argument("unsupported Gerber aperture macro");
  };
  for (const auto& values : primitives) {
    require(values.size() >= 2 && values[1] == unit);  // exposure on
    if (first) rotation = values.back();
    require(values.back() == rotation);
    first = false;
    if (values[0] == 21 * unit) {
      require(values.size() == 7 && values[2] > 0 && values[3] > 0 && values[4] == 0 && values[5] == 0);
      bars.emplace_back(values[2], values[3]);
    } else {
      require(values[0] == unit && values.size() == 6 && values[2] > 0 &&
              (diameter == 0 || diameter == values[2]) && corners.emplace(values[3], values[4]).second);
      diameter = values[2];
    }
  }
  require(!bars.empty() && bars.size() <= 2);
  ApertureSize size{.width = bars[0].first, .height = bars[0].second, .bend = 0, .rotation = rotation};
  if (corners.empty()) {
    require(bars.size() == 1);
    return size;
  }
  size.bend = diameter;
  const bool across = corners.begin()->first != corners.rbegin()->first;
  if (bars.size() == 2) {
    // (width, height-bend) and (width-bend, height)
    if (bars[0].first < bars[1].first) std::swap(bars[0], bars[1]);
    size.width = bars[0].first;
    size.height = bars[1].second;
    require(bars[0].second == size.height - diameter && bars[1].first == size.width - diameter &&
            corners.size() == 4);
  } else {
    require(corners.size() == 2 && (across ? size.height : size.width) == diameter);
    (across ? size.width : size.height) += diameter;
  }
  // Corner centres may be rounded to the nearest nanometre.
  const std::int64_t x = size.width - diameter, y = size.height - diameter;
  for (const auto& [cx, cy] : corners)
    require(std::abs(std::abs(2 * cx) - x) <= 1 && std::abs(std::abs(2 * cy) - y) <= 1);
  return size;
}

// Reads a general pad back. A polygon is an outline (4). A widened shape also has a vector line (20) of
// twice the radius along every edge and a circle (1) on every corner. A line shape has no outline and a
// point is one circle.
std::vector<PadShape> shapeMacro(const Primitives& primitives)
{
  constexpr std::int64_t unit = 1'000'000;
  const auto require = [](bool ok) {
    if (!ok) throw std::invalid_argument("unsupported Gerber aperture macro");
  };
  // Code, exposure on, values, rotation 0.
  for (const auto& item : primitives) require(item.size() >= 3 && item[1] == unit && item.back() == 0);
  const auto isEdge = [&](std::size_t at, Point from, Point to, std::int64_t width) {
    if (at >= primitives.size()) return false;
    const auto& item = primitives[at];
    return item[0] == 20 * unit && item.size() == 8 && item[2] == width &&
           Point{item[3], item[4]} == from && Point{item[5], item[6]} == to;
  };
  const auto isCorner = [&](std::size_t at, Point centre, std::int64_t width) {
    if (at >= primitives.size()) return false;
    const auto& item = primitives[at];
    return item[0] == unit && item.size() == 6 && item[2] == width && Point{item[3], item[4]} == centre;
  };
  std::vector<PadShape> result;
  for (std::size_t i = 0; i < primitives.size();) {
    const auto& item = primitives[i];
    PadShape shape;
    if (item[0] == 4 * unit) {
      require(item[2] % unit == 0 && item[2] >= 3 * unit && item[2] <= 5000 * unit);
      const auto count = static_cast<std::size_t>(item[2] / unit);
      require(item.size() == 2 * count + 6);
      for (std::size_t k = 0; k < count; ++k)
        shape.points.emplace_back(item[3 + 2 * k], item[4 + 2 * k]);
      require(Point{item[3 + 2 * count], item[4 + 2 * count]} == shape.points.front());
      ++i;
      if (i < primitives.size() && primitives[i][0] == 20 * unit && primitives[i].size() == 8) {
        const auto width = primitives[i][2];
        bool widened = width > 0;
        for (std::size_t k = 0; widened && k < count; ++k)
          widened = isEdge(i + k, shape.points[k], shape.points[(k + 1) % count], width) &&
                    isCorner(i + count + k, shape.points[k], width);
        if (widened) {
          shape.width = width;
          i += 2 * count;
        }
      }
    } else if (item[0] == 20 * unit) {
      require(item.size() == 8 && item[2] > 0);
      shape = {.points = {{item[3], item[4]}, {item[5], item[6]}}, .width = item[2]};
      require(shape.points[0] != shape.points[1] && isCorner(i + 1, shape.points[0], shape.width) &&
              isCorner(i + 2, shape.points[1], shape.width));
      i += 3;
    } else {
      require(item[0] == unit && item.size() == 6 && item[2] > 0);
      shape = {.points = {{item[3], item[4]}}, .width = item[2]};
      ++i;
    }
    result.push_back(std::move(shape));
  }
  require(!result.empty());
  canonical(result);
  return result;
}

ApertureSize padMacro(std::string_view body)
{
  Primitives primitives;
  while (!body.empty()) {
    const auto end = body.find('*');
    auto item = body.substr(0, end);
    body.remove_prefix(end == std::string_view::npos ? body.size() : end + 1);
    // Line breaks may separate the primitives.
    const auto first = item.find_first_not_of(" \r\n");
    if (first == std::string_view::npos) continue;
    item = item.substr(first, item.find_last_not_of(" \r\n") - first + 1);
    primitives.push_back(gerberNumbers(item, ','));
  }
  // Only rounded rectangles have centred bars.
  if (std::ranges::any_of(primitives, [](const auto& item) { return item.front() == 21'000'000; }))
    return roundedMacro(primitives);
  return {.shapes = shapeMacro(primitives)};
}

using ApertureTable = std::map<int, ApertureSize>;

void gerberCommand(std::string_view token, ParsedGerber& parsed, ApertureTable& apertures,
                   int& activeAperture, char& polarity, Point& cursor, bool& haveCursor, bool& inRegion,
                   std::vector<Point>& region)
{
  if (token.empty()) return;
  if (parsed.ended) throw std::invalid_argument("Unexpected Gerber data after M02");
  if (inRegion && !token.starts_with('X') && token != "G37")
    throw std::invalid_argument("Unsupported command inside region");
  if (token == "FSLAX46Y46") {
    parsed.format46 = true;
    return;
  }
  if (token == "MOMM") {
    parsed.metric = true;
    return;
  }
  if (token == "LPD") {
    polarity = 'P';
    return;
  }
  if (token == "LPC") {
    if (parsed.regions.empty() || !parsed.events.empty())
      throw std::invalid_argument("Unexpected clear polarity order");
    polarity = 'N';
    return;
  }
  if (token == "G01") return;
  if (token.starts_with("AM")) {
    const auto end = token.find('*');
    if (end == std::string_view::npos || end == 2 ||
        !parsed.macros.emplace(token.substr(2, end - 2), padMacro(token.substr(end + 1))).second)
      throw std::invalid_argument("unsupported Gerber aperture macro");
    return;
  }
  if (token.starts_with("ADD")) {
    const auto shapeAt = token.find_first_not_of("0123456789", 3);
    if (shapeAt == std::string_view::npos || shapeAt == 3)
      throw std::invalid_argument("unsupported Gerber aperture definition");
    const int code = static_cast<int>(integer(token.substr(3, shapeAt - 3), "aperture code"));
    if (code < 10 || apertures.contains(code))
      throw std::invalid_argument("invalid Gerber aperture code");
    const auto comma = token.find(',', shapeAt);
    const auto shape = token.substr(shapeAt, comma == std::string_view::npos ? comma : comma - shapeAt);
    ApertureSize size;
    if (comma == std::string_view::npos) {
      const auto macro = parsed.macros.find(std::string(shape));
      if (macro == parsed.macros.end()) throw std::invalid_argument("undefined Gerber aperture macro");
      size = macro->second;
    } else {
      const auto values = gerberNumbers(token.substr(comma + 1), 'X');
      if ((shape != "C" && shape != "R" && shape != "O") || values.size() != (shape == "C" ? 1u : 2u) ||
          std::ranges::min(values) <= 0)
        throw std::invalid_argument("unsupported Gerber aperture shape");
      size = {.width = values.front(),
              .height = values.back(),
              .bend = shape == "R" ? 0 : std::ranges::min(values),
              .rotation = 0};
    }
    apertures.emplace(code, size);
    ++parsed.apertureCount;
    return;
  }
  if (token == "G36") {
    if (inRegion || !parsed.regions.empty() || !parsed.events.empty())
      throw std::invalid_argument("unsupported Gerber region start");
    inRegion = true;
    region.clear();
    haveCursor = false;
    return;
  }
  if (token == "G37") {
    if (!inRegion || region.size() < 4) throw std::invalid_argument("invalid Gerber region end");
    std::string key = std::string(1, polarity) + ":R";
    for (Point point : region) key += ":" + joinPoint(point);
    parsed.regions.push_back(std::move(key));
    inRegion = false;
    region.clear();
    return;
  }
  if (token == "M02") {
    parsed.ended = true;
    return;
  }
  if (token[0] == 'D' && token.find('X') == std::string_view::npos) {
    const auto code = integer(token.substr(1), "D code");
    if (code < 10 || code > std::numeric_limits<int>::max())
      throw std::invalid_argument("unsupported Gerber D command");
    activeAperture = static_cast<int>(code);
    if (!apertures.contains(activeAperture)) throw std::invalid_argument("undefined Gerber aperture");
    return;
  }
  if (token[0] == 'X') {
    const auto yPos = token.find('Y');
    const auto dPos = token.find('D', yPos == std::string_view::npos ? 0 : yPos);
    if (yPos == std::string_view::npos || dPos == std::string_view::npos)
      throw std::invalid_argument("unsupported Gerber coordinate command");
    const Point point{integer(token.substr(1, yPos - 1), "X coordinate"),
                      integer(token.substr(yPos + 1, dPos - yPos - 1), "Y coordinate")};
    const auto operation = integer(token.substr(dPos + 1), "operation code");
    if (operation == 2) {
      if (inRegion) {
        if (!region.empty()) throw std::invalid_argument("Multiple contours not supported");
        region.push_back(point);
      }
      cursor = point;
      haveCursor = true;
    } else if (operation == 1) {
      if (!haveCursor || (!inRegion && activeAperture == 0))
        throw std::invalid_argument("Gerber stroke lacks aperture or start");
      if (inRegion) region.push_back(point);
      else {
        const auto& pen = apertures.at(activeAperture);
        if (!pen.round()) throw std::invalid_argument("Gerber strokes need a round aperture");
        parsed.events.push_back(strokeKey(polarity, pen.width, cursor, point));
      }
      cursor = point;
    } else if (operation == 3) {
      if (inRegion || activeAperture == 0) throw std::invalid_argument("Gerber flash lacks aperture");
      parsed.events.push_back(flashKey(polarity, apertures.at(activeAperture), point));
      cursor = point;
      haveCursor = true;
    } else throw std::invalid_argument("unsupported Gerber operation");
    return;
  }
  throw std::invalid_argument("unsupported Gerber command: " + std::string(token));
}

ParsedGerber parseGerber(std::string_view text)
{
  ParsedGerber parsed;
  ApertureTable apertures;
  int activeAperture = 0;
  char polarity = 'P';
  Point cursor{};
  bool haveCursor = false;
  bool inRegion = false;
  std::vector<Point> region;
  for (std::size_t at = 0; at < text.size();) {
    while (at < text.size() && std::isspace(static_cast<unsigned char>(text[at]))) ++at;
    if (at == text.size()) break;
    std::string_view token;
    if (text[at] == '%') {
      const auto end = text.find('%', at + 1);
      if (end == std::string_view::npos)
        throw std::invalid_argument("unterminated Gerber parameter block");
      auto block = text.substr(at + 1, end - at - 1);
      if (!block.empty() && block.back() == '*') block.remove_suffix(1);
      token = block;
      at = end + 1;
    } else {
      const auto end = text.find('*', at);
      if (end == std::string_view::npos) throw std::invalid_argument("unterminated Gerber command");
      token = text.substr(at, end - at);
      at = end + 1;
    }
    gerberCommand(token, parsed, apertures, activeAperture, polarity, cursor, haveCursor, inRegion,
                  region);
  }
  if (!parsed.format46 || !parsed.metric || !parsed.ended || inRegion)
    throw std::invalid_argument("incomplete Gerber 4.6 metric file");
  return parsed;
}

std::vector<std::string> boardLayerEvents(const Json& board, int layer)
{
  std::vector<std::string> expected;
  const Json empty = Json::array();
  const auto& pads = board.value("pads", empty);
  const auto& vias = board.value("vias", empty);
  const auto& traces = board.value("traces", empty);
  const auto& planes = board.value("planes", empty);
  const int scalePlaces = 6;
  const auto point = [](const Json& item, const char *xKey, const char *yKey, const std::string& name) {
    return Point{scaled(numeric(item, xKey), 6, name + ".x"),
                 scaled(numeric(item, yKey), 6, name + ".y")};
  };
  const auto position = [](const scadagent::Point& p, const std::string& name) {
    return Point{nearest(p[0], 6, name + ".x"), nearest(p[1], 6, name + ".y")};
  };
  const auto addFlash = [&](char polarity, double diameter, Point pos) {
    expected.push_back(flashKey(polarity, scaled(diameter, scalePlaces, "pad diameter"), pos));
  };
  const auto addTrace = [&](char polarity, double lineWidth, const Json& points) {
    const auto width = scaled(lineWidth, scalePlaces, "trace width");
    const auto corner = [&](std::size_t i) {
      return position({points[i][0].get<double>(), points[i][1].get<double>()}, "trace");
    };
    Point from = corner(0);
    for (std::size_t i = 1; i < points.size(); ++i) {
      const Point to = corner(i);
      expected.push_back(strokeKey(polarity, width, from, to));
      from = to;
    }
  };

  const Json *plane = nullptr;
  for (const auto& item : planes)
    if (item.at("layer").get<int>() == layer) plane = &item;
  const auto addPad = [&](char polarity, const pads::Outline& outline, double grow, Point pos) {
    if (!outline.shapes.empty()) {
      expected.push_back(flashKey(polarity, {.shapes = padShapes(outline, grow)}, pos));
      return;
    }
    const auto shape = pads::aperture(outline, grow);
    expected.push_back(flashKey(polarity,
                                {.width = scaled(shape.width, 6, "pad width"),
                                 .height = scaled(shape.height, 6, "pad height"),
                                 .bend = std::llround(2 * shape.corner * 1e6),
                                 .rotation = std::llround(shape.rotation * 1e6)},
                                pos));
  };
  const double inset =
    plane ? fieldNumber(*plane, "clearance", fieldNumber(board, "clearance", 0.2)) : 0.0;
  if (plane)
    for (const auto& hole : pads::unplated(board)) {
      // A plane reaches the holes of its own net.
      if (hole.net == fieldString(*plane, "net")) continue;
      const double size = hole.diameter + 2.0 * inset;
      if (hole.slot()) {
        const auto [from, to] = hole.axis();
        expected.push_back(strokeKey('N', scaled(size, scalePlaces, "hole clearance"),
                                     position(from, hole.name), position(to, hole.name)));
      } else addFlash('N', size, position(hole.center, hole.name));
    }
  for (const auto& pad : pads) {
    const int padLayer = pad.value("layer", 1);
    const bool through = fieldString(pad, "net").size() > 0 && fieldNumber(pad, "drill", 0.0) > 0.0;
    if (through || padLayer == layer) {
      const Point pos = position({numeric(pad, "x"), numeric(pad, "y")}, "pad");
      const auto shape = pads::outline(pad);
      addPad('P', shape, 0, pos);
      if (plane && fieldString(pad, "net") != fieldString(*plane, "net")) addPad('N', shape, inset, pos);
    }
  }
  for (const auto& via : vias) {
    const int layerCount = board.value("layers", 1);
    const int fromLayer = via.value("fromLayer", 1), toLayer = via.value("toLayer", layerCount);
    if (layer < fromLayer || layer > toLayer) continue;
    const Point pos = point(via, "x", "y", "via");
    const double diameter = numeric(via, "diameter");
    addFlash('P', diameter, pos);
    if (plane && fieldString(via, "net") != fieldString(*plane, "net"))
      addFlash('N',
               diameter + 2.0 * fieldNumber(*plane, "clearance", fieldNumber(board, "clearance", 0.2)),
               pos);
  }
  for (const auto& trace : traces) {
    if (trace.value("layer", 1) != layer) continue;
    const double width = numeric(trace, "width");
    addTrace('P', width, trace.at("points"));
    if (plane && fieldString(trace, "net") != fieldString(*plane, "net"))
      addTrace('N', width + 2.0 * fieldNumber(*plane, "clearance", fieldNumber(board, "clearance", 0.2)),
               trace.at("points"));
  }
  std::ranges::sort(expected);
  return expected;
}

std::vector<std::string> expectedPlaneRegions(const Json& board, int layer)
{
  std::vector<std::string> result;
  const Json empty = Json::array();
  for (const auto& plane : board.value("planes", empty)) {
    if (plane.at("layer").get<int>() != layer) continue;
    const double inset = fieldNumber(plane, "clearance", fieldNumber(board, "clearance", 0.2));
    const double width = numeric(board, "width"), height = numeric(board, "height");
    const std::vector<Point> points{
      {scaled(inset, 6, "plane"), scaled(inset, 6, "plane")},
      {scaled(width - inset, 6, "plane"), scaled(inset, 6, "plane")},
      {scaled(width - inset, 6, "plane"), scaled(height - inset, 6, "plane")},
      {scaled(inset, 6, "plane"), scaled(height - inset, 6, "plane")},
      {scaled(inset, 6, "plane"), scaled(inset, 6, "plane")}};
    std::string key = "P:R";
    for (const auto& point : points) key += ":" + joinPoint(point);
    result.push_back(std::move(key));
  }
  std::ranges::sort(result);
  return result;
}

std::string readTextNumber(std::string_view text, const std::string& field)
{
  if (text.empty()) throw std::invalid_argument("missing Excellon " + field);
  return std::string(text);
}

double decimalValue(std::string_view text, const std::string& field)
{
  std::size_t used = 0;
  double value = 0.0;
  const std::string owned(text);
  try {
    value = std::stod(owned, &used);
  } catch (...) {
    throw std::invalid_argument("invalid Excellon " + field);
  }
  if (used != owned.size() || !std::isfinite(value))
    throw std::invalid_argument("invalid Excellon " + field);
  return value;
}

// One drilled position in 0.0001 mm. A round hole has both ends at one place.
struct Hit {
  std::int64_t size = 0;
  Point a, b;
};

std::vector<Hit> parseExcellon(std::string_view text)
{
  std::map<int, std::int64_t> tools;
  int activeTool = 0;
  bool header = false, metric = false, tableEnded = false, ended = false;
  std::vector<Hit> hits;
  std::size_t begin = 0;
  while (begin < text.size()) {
    const auto end = text.find('\n', begin);
    std::string_view line =
      text.substr(begin, end == std::string_view::npos ? text.size() - begin : end - begin);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    begin = end == std::string_view::npos ? text.size() : end + 1;
    if (line.empty()) continue;
    if (line == "M48") {
      if (header) throw std::invalid_argument("duplicate Excellon header");
      header = true;
      continue;
    }
    if (line == "METRIC,TZ") {
      metric = true;
      continue;
    }
    if (line == "%") {
      tableEnded = true;
      continue;
    }
    if (line == "G90" || line == "G05") continue;
    if (line == "M30") {
      ended = true;
      continue;
    }
    if (line[0] == 'T') {
      const auto c = line.find('C');
      if (c != std::string_view::npos) {
        const int id = static_cast<int>(integer(line.substr(1, c - 1), "tool id"));
        const auto size =
          scaled(decimalValue(readTextNumber(line.substr(c + 1), "tool diameter"), "tool diameter"), 4,
                 "Excellon tool diameter");
        if (tableEnded || id <= 0 || tools.contains(id) || size <= 0)
          throw std::invalid_argument("invalid Excellon tool definition");
        tools.emplace(id, size);
      } else {
        activeTool = static_cast<int>(integer(line.substr(1), "tool selection"));
        if (!tableEnded || !tools.contains(activeTool))
          throw std::invalid_argument("undefined Excellon tool selection");
      }
      continue;
    }
    if (line[0] == 'X') {
      if (activeTool == 0) throw std::invalid_argument("unsupported Excellon drill coordinate");
      const auto place = [](std::string_view item) {
        const auto yAt = item.find('Y');
        if (!item.starts_with('X') || yAt == std::string_view::npos)
          throw std::invalid_argument("unsupported Excellon drill coordinate");
        return Point{scaled(decimalValue(item.substr(1, yAt - 1), "X coordinate"), 4, "Excellon X"),
                     scaled(decimalValue(item.substr(yAt + 1), "Y coordinate"), 4, "Excellon Y")};
      };
      // G85 drills a slot from the first position to the second.
      const auto slot = line.find("G85");
      const auto from = place(line.substr(0, slot));
      hits.push_back({.size = tools.at(activeTool),
                      .a = from,
                      .b = slot == std::string_view::npos ? from : place(line.substr(slot + 3))});
      continue;
    }
    throw std::invalid_argument("unsupported Excellon command: " + std::string(line));
  }
  if (!header || !metric || !tableEnded || !ended)
    throw std::invalid_argument("incomplete metric Excellon file");
  return hits;
}

// A hole of the design: size in 0.0001 mm and the exact ends in the same unit.
struct Wanted {
  std::int64_t size = 0;
  std::array<double, 2> a{}, b{};
};

Wanted wantedHole(const pads::Hole& hole)
{
  const auto [from, to] = hole.axis();
  const auto steps = [&](const scadagent::Point& p) {
    return std::array{gridSteps(p[0], 4, hole.name + ".x"), gridSteps(p[1], 4, hole.name + ".y")};
  };
  return {.size = scaled(hole.diameter, 4, hole.name + ".diameter"), .a = steps(from), .b = steps(to)};
}

std::vector<Wanted> expectedDrills(const Json& board, int fromLayer, int toLayer)
{
  const Json empty = Json::array();
  std::vector<Wanted> hits;
  const int layerCount = board.value("layers", 1);
  const bool through = fromLayer == 1 && toLayer == layerCount;
  if (through)
    for (const auto& pad : board.value("pads", empty))
      if (const auto hole = pads::hole(pad)) hits.push_back(wantedHole(*hole));
  for (const auto& via : board.value("vias", empty)) {
    const int first = via.value("fromLayer", 1), last = via.value("toLayer", layerCount);
    if (first != fromLayer || last != toLayer) continue;
    const double x = numeric(via, "x"), y = numeric(via, "y"), drill = numeric(via, "drill");
    // Vias stay on the drill grid.
    (void)scaled(x, 4, "via drill.x");
    (void)scaled(y, 4, "via drill.y");
    hits.push_back(
      wantedHole({.name = "via drill", .center = {x, y}, .diameter = drill, .length = drill}));
  }
  return hits;
}

// Every hole has one hit of its size within half a grid step of both ends, which may be drilled in
// either order, and no hit is left over.
std::vector<std::string> compareHits(std::vector<Hit> actual, const std::vector<Wanted>& expected,
                                     const std::string& label)
{
  const auto near = [](const Point& file, const std::array<double, 2>& design) {
    return std::abs(static_cast<double>(file.first) - design[0]) <= 0.5 + 1e-6 &&
           std::abs(static_cast<double>(file.second) - design[1]) <= 0.5 + 1e-6;
  };
  const auto read = actual.size();
  bool same = read == expected.size();
  for (const auto& hole : expected) {
    const auto found = std::ranges::find_if(actual, [&](const Hit& hit) {
      // A round hole is one position, never a short slot.
      return hit.size == hole.size && (hole.a != hole.b || hit.a == hit.b) &&
             ((near(hit.a, hole.a) && near(hit.b, hole.b)) ||
              (near(hit.a, hole.b) && near(hit.b, hole.a)));
    });
    if (found == actual.end()) {
      same = false;
      break;
    }
    actual.erase(found);
  }
  if (same) return {};
  return {label + " geometry does not match board input (expected " + std::to_string(expected.size()) +
          " operations, read " + std::to_string(read) + ")"};
}

std::string guarded(std::string value)
{
  const auto first = value.find_first_not_of(" \t\r\n");
  if (first != std::string::npos && std::string_view("+-=@").contains(value[first]))
    value.insert(0, 1, '\'');
  return value;
}

std::vector<std::string> csvHeader(const std::vector<std::vector<std::string>>& rows,
                                   const std::vector<std::string>& expected, const std::string& label)
{
  std::vector<std::string> errors;
  if (rows.empty() || rows.front() != expected)
    errors.push_back(label + " has an unexpected CSV header");
  return errors;
}

Json check(std::string artifact, std::vector<std::string> errors, Json summary = Json::object())
{
  const bool valid = errors.empty();
  return {{"artifact", std::move(artifact)}, {"valid", valid}, {"errors", errors}, {"summary", summary}};
}

std::vector<std::string> bomErrors(std::string_view actual, const Json& expected)
{
  if (!expected.is_array()) throw std::invalid_argument("expected.bom must be an array");
  const auto rows = parseCsv(actual);
  auto errors = csvHeader(rows, {"Reference", "Footprint", "Value"}, "BOM");
  if (rows.size() != expected.size() + 1)
    errors.emplace_back("BOM row count differs from placement list");
  const auto count = std::min(rows.size() > 0 ? rows.size() - 1 : 0, expected.size());
  for (std::size_t i = 0; i < count; ++i) {
    const auto& part = expected[i];
    if (rows[i + 1].size() != 3) {
      errors.emplace_back("BOM row has unsupported column count");
      continue;
    }
    if (rows[i + 1][0] != guarded(stringValue(part, "name")) ||
        rows[i + 1][1] != guarded(stringValue(part, "footprint")) ||
        rows[i + 1][2] != guarded(stringValue(part, "value")))
      errors.push_back("BOM row " + std::to_string(i + 1) + " does not match placement");
  }
  return errors;
}

// "top" or "bottom". A placement without a side is on top.
std::string placementSide(const Json& placement)
{
  if (!placement.contains("side")) return "top";
  const auto& side = placement.at("side");
  if (side != "top" && side != "bottom")
    throw std::invalid_argument("placement " + placement.value("name", std::string("?")) +
                                ": side must be \"top\" or \"bottom\"");
  return side.get<std::string>();
}

// The PnP file has a Side column once a part is on the bottom, so that files of boards with all parts
// on top keep their six columns.
bool sidedPlacements(const Json& placements)
{
  return std::ranges::any_of(placements,
                             [](const Json& item) { return placementSide(item) == "bottom"; });
}

std::vector<std::string> pnpErrors(std::string_view actual, const Json& placements)
{
  if (!placements.is_array()) throw std::invalid_argument("expected.pnp must be an array");
  const auto rows = parseCsv(actual);
  const bool sided = sidedPlacements(placements);
  std::vector<std::string> header{"Reference", "Footprint", "Value", "X_mm", "Y_mm", "Rotation_deg"};
  if (sided) header.emplace_back("Side");
  auto errors = csvHeader(rows, header, "PnP");
  if (rows.size() != placements.size() + 1)
    errors.emplace_back("PnP row count differs from placement list");
  const auto count = std::min(rows.size() > 0 ? rows.size() - 1 : 0, placements.size());
  for (std::size_t i = 0; i < count; ++i) {
    const auto& placement = placements[i];
    if (rows[i + 1].size() != header.size()) {
      errors.emplace_back("PnP row has unsupported column count");
      continue;
    }
    const auto rotation = fieldNumber(placement, "rotation", 0.0);
    if (rows[i + 1][0] != guarded(stringValue(placement, "name")) ||
        rows[i + 1][1] != guarded(stringValue(placement, "footprint")) ||
        rows[i + 1][2] != guarded(placement.value("value", std::string{}))) {
      errors.push_back("PnP row " + std::to_string(i + 1) + " has mismatched identity fields");
      continue;
    }
    try {
      // The file has six decimals, the design may have more.
      const auto differs = [&](std::size_t column, double design, const std::string& what) {
        const auto file = scaled(decimalValue(rows[i + 1][column], what), 6, what);
        return std::abs(static_cast<double>(file) - gridSteps(design, 6, what)) > 0.5 + 1e-3;
      };
      if (differs(3, numeric(placement, "x"), "PnP X") || differs(4, numeric(placement, "y"), "PnP Y") ||
          differs(5, rotation, "PnP rotation"))
        errors.push_back("PnP row " + std::to_string(i + 1) + " has mismatched placement coordinates");
      if (sided && rows[i + 1][6] != placementSide(placement))
        errors.push_back("PnP row " + std::to_string(i + 1) + " has the wrong side");
    } catch (const std::exception& e) {
      errors.emplace_back(e.what());
    }
  }
  return errors;
}

std::vector<std::string> compareEvents(std::vector<std::string> actual,
                                       std::vector<std::string> expected, const std::string& label)
{
  std::ranges::sort(actual);
  std::ranges::sort(expected);
  if (actual == expected) return {};
  return {label + " geometry does not match board input (expected " + std::to_string(expected.size()) +
          " operations, read " + std::to_string(actual.size()) + ")"};
}
}  // namespace

std::string pnpCsv(const Json& placements)
{
  if (!placements.is_array()) throw std::invalid_argument("placements must be an array");
  // X_mm, Y_mm and Rotation_deg are those of the placement: board coordinates in the top view and
  // degrees counterclockwise seen from the top. A bottom part is mirrored (x to -x) and then turned.
  // For a bottom part KiCad's position file has this rotation plus 180.
  const bool sided = sidedPlacements(placements);
  std::string csv = "Reference,Footprint,Value,X_mm,Y_mm,Rotation_deg";
  csv += sided ? ",Side\r\n" : "\r\n";
  for (const auto& placement : placements) {
    if (!placement.is_object()) throw std::invalid_argument("each placement must be an object");
    csv += csvField(stringValue(placement, "name"), true) + "," +
           csvField(stringValue(placement, "footprint"), true) + "," +
           csvField(placement.value("value", std::string{}), true) + "," +
           csvNumber(numeric(placement, "x")) + "," + csvNumber(numeric(placement, "y")) + "," +
           csvNumber(fieldNumber(placement, "rotation", 0.0));
    if (sided) csv += "," + placementSide(placement);
    csv += "\r\n";
  }
  return csv;
}

Json readback(const Json& args)
{
  if (!args.is_object() || !args.contains("board") || !args.at("board").is_object() ||
      !args.contains("artifacts") || !args.at("artifacts").is_object())
    throw std::invalid_argument("readback requires board and artifacts objects");
  const Json& board = args.at("board");
  const Json& artifacts = args.at("artifacts");
  const Json expected = args.value("expected", Json::object());
  if (!expected.is_object()) throw std::invalid_argument("expected must be an object");
  Json checks = Json::array();

  int layers = 1;
  if (board.contains("layers")) {
    if (!board.at("layers").is_number_integer()) {
      checks.push_back(check("copperLayers", {"board.layers must be an integer"}));
      layers = 0;
    } else layers = board.at("layers").get<int>();
  }
  Json singleCopper = Json::array();
  const Json *copper = nullptr;
  if (artifacts.contains("copperLayers") && artifacts.at("copperLayers").is_array())
    copper = &artifacts.at("copperLayers");
  else if (layers == 1 && artifacts.contains("copper") && artifacts.at("copper").is_string()) {
    singleCopper.push_back(artifacts.at("copper"));
    copper = &singleCopper;
  }
  if (layers > 0 && !copper) {
    checks.push_back(
      check("copperLayers", {"missing copperLayers array or single-layer copper string"}));
  } else if (layers > 0 && copper->size() != static_cast<std::size_t>(layers)) {
    checks.push_back(check("copperLayers", {"copper layer count differs from board stackup"}));
  } else if (layers > 0) {
    for (int layer = 1; layer <= layers; ++layer) {
      const std::string label = "copperLayer" + std::to_string(layer);
      try {
        const auto& value = (*copper)[static_cast<std::size_t>(layer - 1)];
        if (!value.is_string()) throw std::invalid_argument("Gerber artifact must be a string");
        const ParsedGerber parsed = parseGerber(value.get_ref<const std::string&>());
        const auto eventErrors = compareEvents(parsed.events, boardLayerEvents(board, layer), label);
        auto errors = eventErrors;
        auto const expectedRegions = expectedPlaneRegions(board, layer);
        auto actualRegions = parsed.regions;
        std::ranges::sort(actualRegions);
        if (actualRegions != expectedRegions)
          errors.push_back(label + " plane region does not match board input");
        checks.push_back(check(label, std::move(errors),
                               {{"operations", parsed.events.size()},
                                {"regions", parsed.regions.size()},
                                {"apertures", parsed.apertureCount}}));
      } catch (const std::exception& e) {
        checks.push_back(check(label, {e.what()}));
      }
    }
  }

  if (!artifacts.contains("outline") || !artifacts.at("outline").is_string()) {
    checks.push_back(check("outline", {"missing Gerber outline string"}));
  } else {
    try {
      const auto parsed = parseGerber(artifacts.at("outline").get_ref<const std::string&>());
      const double width = numeric(board, "width"), height = numeric(board, "height");
      const std::vector<std::pair<double, double>> points{
        {0, 0}, {width, 0}, {width, height}, {0, height}, {0, 0}};
      std::vector<std::string> wanted;
      for (std::size_t i = 1; i < points.size(); ++i)
        wanted.push_back(strokeKey(
          'P', scaled(0.1, 6, "outline width"),
          {scaled(points[i - 1].first, 6, "outline x"), scaled(points[i - 1].second, 6, "outline y")},
          {scaled(points[i].first, 6, "outline x"), scaled(points[i].second, 6, "outline y")}));
      auto errors = compareEvents(parsed.events, wanted, "outline");
      if (!parsed.regions.empty()) errors.emplace_back("outline must not contain copper regions");
      checks.push_back(check("outline", std::move(errors), {{"segments", parsed.events.size()}}));
    } catch (const std::exception& e) {
      checks.push_back(check("outline", {e.what()}));
    }
  }

  if (!artifacts.contains("drill") || !artifacts.at("drill").is_string()) {
    checks.push_back(check("drill", {"missing Excellon string"}));
  } else {
    try {
      const int layerCount = board.value("layers", 1);
      const auto expected = expectedDrills(board, 1, layerCount);
      auto errors = compareHits(parseExcellon(artifacts.at("drill").get_ref<const std::string&>()),
                                expected, "drill");
      checks.push_back(check("drill", std::move(errors), {{"holes", expected.size()}}));
    } catch (const std::exception& e) {
      checks.push_back(check("drill", {e.what()}));
    }
  }
  const auto unplated = pads::unplated(board);
  if (!unplated.empty() || artifacts.contains("drillUnplated")) {
    try {
      if (!artifacts.contains("drillUnplated") || !artifacts.at("drillUnplated").is_string())
        throw std::invalid_argument("missing Excellon string for unplated holes");
      std::vector<Wanted> wanted;
      wanted.reserve(unplated.size());
      for (const auto& hole : unplated) wanted.push_back(wantedHole(hole));
      auto errors =
        compareHits(parseExcellon(artifacts.at("drillUnplated").get_ref<const std::string&>()), wanted,
                    "unplated drill");
      checks.push_back(check("drillUnplated", std::move(errors), {{"holes", wanted.size()}}));
    } catch (const std::exception& e) {
      checks.push_back(check("drillUnplated", {e.what()}));
    }
  }
  const Json emptyDrillLayers = Json::array();
  const auto& drillLayers = artifacts.value("drillLayers", emptyDrillLayers);
  if (!drillLayers.is_array()) {
    checks.push_back(check("drillLayers", {"drillLayers must be an array"}));
  } else {
    const int layerCount = board.value("layers", 1);
    std::set<std::pair<int, int>> spans;
    for (const auto& via : board.value("vias", Json::array())) {
      const int from = via.value("fromLayer", 1), to = via.value("toLayer", layerCount);
      if (from != 1 || to != layerCount) spans.emplace(from, to);
    }
    std::set<std::pair<int, int>> seen;
    for (const auto& entry : drillLayers) {
      try {
        if (!entry.is_object() || !entry.contains("fromLayer") || !entry.contains("toLayer") ||
            !entry.contains("data") || !entry.at("fromLayer").is_number_integer() ||
            !entry.at("toLayer").is_number_integer() || !entry.at("data").is_string())
          throw std::invalid_argument("drill layer entry must contain integer span and Excellon data");
        const int from = entry.at("fromLayer").get<int>(), to = entry.at("toLayer").get<int>();
        const auto span = std::pair{from, to};
        if (!spans.contains(span)) throw std::invalid_argument("unexpected drill layer span");
        if (!seen.insert(span).second) throw std::invalid_argument("duplicate drill layer span");
        const auto expected = expectedDrills(board, from, to);
        auto errors = compareHits(parseExcellon(entry.at("data").get_ref<const std::string&>()),
                                  expected, "drill layer span");
        checks.push_back(check("drillLayers", std::move(errors),
                               {{"fromLayer", from}, {"toLayer", to}, {"holes", expected.size()}}));
      } catch (const std::exception& e) {
        checks.push_back(check("drillLayers", {e.what()}));
      }
    }
    for (const auto& span : spans)
      if (!seen.contains(span))
        checks.push_back(
          check("drillLayers", {"missing Excellon file for layer span " + std::to_string(span.first) +
                                ".." + std::to_string(span.second)}));
  }

  for (const auto *field : {"bom", "pnp"}) {
    const bool hasArtifact = artifacts.contains(field);
    const bool hasExpected = expected.contains(field);
    if (!hasArtifact && !hasExpected) continue;
    const std::string label = field;
    if (!hasArtifact || !artifacts.at(field).is_string() || !hasExpected) {
      checks.push_back(check(label, {label + " artifact and expected data must be provided together"}));
      continue;
    }
    try {
      auto errors = std::string_view(field) == "bom"
                      ? bomErrors(artifacts.at(field).get_ref<const std::string&>(), expected.at(field))
                      : pnpErrors(artifacts.at(field).get_ref<const std::string&>(), expected.at(field));
      checks.push_back(check(label, std::move(errors), {{"rows", expected.at(field).size()}}));
    } catch (const std::exception& e) {
      checks.push_back(check(label, {e.what()}));
    }
  }

  bool valid = true;
  for (const auto& item : checks) valid = valid && item.at("valid").get<bool>();
  return {{"valid", valid}, {"checks", checks}};
}
}  // namespace scadagent::eda
