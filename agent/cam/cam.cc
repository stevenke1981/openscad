#include "cam.h"
#include "agent.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <numbers>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>
namespace scadagent::eda {
namespace {
using Text = std::string_view;
void check(bool ok, const char *why)
{
  if (!ok) throw std::invalid_argument(why);
}
std::int64_t integer(Text s)
{
  std::int64_t v = 0;
  check(!s.empty() && s.size() <= 11, "invalid integer length");
  const auto r = std::from_chars(s.data(), s.data() + s.size(), v);
  check(r.ec == std::errc{} && r.ptr == s.data() + s.size(), "invalid integer field");
  return v;
}
double coord(Text s)
{
  check(s.size() <= 10 + static_cast<std::size_t>(s.starts_with('-')), "coordinate exceeds FS 4.6");
  return static_cast<double>(integer(s)) / 1e6;
}
double number(Text s, const char *why)
{
  double value = 0;
  const auto parsed = std::from_chars(s.data(), s.data() + s.size(), value, std::chars_format::fixed);
  check(!s.empty() && s.size() <= 32 && parsed.ec == std::errc{} && parsed.ptr == s.data() + s.size() &&
          std::abs(value) < 10000,
        why);
  return value;
}
void attr(Text s)
{
  check(!s.empty() && s.size() <= 127, "empty or long attribute");
  for (const unsigned char c : s)
    check(c >= 32 && c <= 126 && c != ',' && c != '%' && c != '*' && c != '\\',
          "invalid attribute character");
}
struct Aperture {
  std::string shape;
  double width = 0, height = 0, hole = 0;
  std::string function;
  Json attributes = Json::object();
  Json macro = nullptr;  // primitives of an aperture macro
};
struct Reader {
  std::map<std::int64_t, Aperture> apertures;
  std::map<std::string, Aperture> macros;
  std::string file, polarity, role, net, pin;
  std::string interpolation = "linear", layerPolarity = "dark";
  Json fileAttributes = Json::object(), apertureAttributes = Json::object(),
       objectAttributes = Json::object();
  Json flashes = Json::array(), strokes = Json::array(), regions = Json::array(), points = Json::array(),
       attributes = Json::array();
  std::int64_t selected = 0;
  bool format = false, mm = false, dark = false, linear = false, region = false, ended = false,
       multiQuadrant = false;
  std::size_t index = 0;
  double xmin = 10000, ymin = 10000, xmax = -10000, ymax = -10000;
  void bounds(const Point& p, double r)
  {
    xmin = std::min(xmin, p[0] - r);
    xmax = std::max(xmax, p[0] + r);
    ymin = std::min(ymin, p[1] - r);
    ymax = std::max(ymax, p[1] + r);
  }
  void record(const std::string& function, bool flash)
  {
    if (file.starts_with("Copper,"))
      check(!net.empty() && (flash ? (function == "ViaPad" || function == "ComponentPad" ||
                                      function == "SMDPad,CuDef" || function == "WasherPad")
                                   : function == "Conductor"),
            "copper function/net mismatch");
    else check(net.empty() && pin.empty(), "unexpected net or pin on non-copper artwork");
    check(pin.empty() || (flash && function != "ViaPad"), "unexpected pin on non-pad");
    if (file == "Profile,NP") check(function == "Profile" && !flash, "profile must be a path");
    attributes.push_back({{"net", net},
                          {"pin", pin},
                          {"role", function},
                          {"polarity", layerPolarity},
                          {"apertureAttributes", apertureAttributes},
                          {"objectAttributes", objectAttributes}});
    check(attributes.size() <= 32768, "object limit exceeded");
  }
  void flush()
  {
    if (points.empty()) return;
    check(!region && points.size() >= 2, "incomplete draw path");
    const auto& a = apertures.at(selected);
    check(a.macro.is_null(), "draws need a standard aperture");
    if (file == "Profile,NP")
      check(points.size() >= 4 && points.front() == points.back(), "open board profile");
    record(a.function, false);
    strokes.push_back({{"points", std::move(points)},
                       {"width", a.width},
                       {"aperture",
                        {{"code", selected},
                         {"shape", a.shape},
                         {"width", a.width},
                         {"height", a.height},
                         {"hole", a.hole},
                         {"attributes", a.attributes}}},
                       {"polarity", layerPolarity}});
    points = Json::array();
  }
  void parameter(Text s)
  {
    check(!region, "attribute inside region");
    flush();
    if (s == "TD") {
      net.clear();
      pin.clear();
      role.clear();
      apertureAttributes = Json::object();
      objectAttributes = Json::object();
      return;
    }
    if (s.starts_with("TF.GenerationSoftware,")) {
      check(!linear, "late software attribute");
      const auto value = s.substr(22);
      Text fields(value);
      while (!fields.empty()) {
        const auto comma = fields.find(',');
        attr(fields.substr(0, comma));
        if (comma == Text::npos) break;
        fields.remove_prefix(comma + 1);
      }
      fileAttributes["GenerationSoftware"] = value;
      return;
    }
    if (s.starts_with("TF.FileFunction,")) {
      check(file.empty() && !linear, "duplicate/late FileFunction");
      file = s.substr(16);
      fileAttributes["FileFunction"] = file;
      if (file.starts_with("Copper,L")) {
        const auto sep = file.find(',', 8);
        check(sep != std::string::npos, "missing layer side");
        const auto l = integer(Text(file).substr(8, sep - 8));
        const auto side = Text(file).substr(sep + 1);
        check(l >= 1 && l <= 128 && (l == 1 ? side == "Top" : side == "Bot" || side == "Inr"),
              "invalid copper layer");
      } else
        check(file == "Profile,NP" || file == "Legend,Top" || file == "Legend,Bot" ||
                file == "Paste,Top" || file == "Paste,Bot" || file == "Soldermask,Top" ||
                file == "Soldermask,Bot",
              "unsupported X2 file function");
    } else if (s.starts_with("TF.FilePolarity,")) {
      check(polarity.empty() && !linear, "duplicate/late polarity");
      polarity = s.substr(16);
      fileAttributes["FilePolarity"] = polarity;
    } else if (s == "FSLAX46Y46") {
      check(!format && !linear, "duplicate/late format");
      format = true;
    } else if (s == "MOMM") {
      check(!mm && !linear, "duplicate/late units");
      mm = true;
    } else if (s == "LPD" || s == "LPC") {
      if (linear && !region) flush();
      layerPolarity = s == "LPD" ? "dark" : "clear";
      dark = true;
    } else if (s.starts_with("TA.AperFunction,")) {
      check(role.empty(), "aperture function already active");
      role = s.substr(16);
      check(!role.empty(), "missing aperture function");
      apertureAttributes["AperFunction"] = role;
    } else if (s.starts_with("ADD")) {
      check(mm && format && !linear, "unexpected aperture declaration");
      const auto comma = s.find(',');
      std::int64_t code = 0;
      Aperture aperture;
      if (comma == Text::npos) {  // a macro without parameters
        const auto name = s.find_first_not_of("0123456789", 3);
        check(name != Text::npos && name > 3, "invalid aperture declaration");
        const auto found = macros.find(std::string(s.substr(name)));
        check(found != macros.end(), "undefined aperture macro");
        code = integer(s.substr(3, name - 3));
        aperture = found->second;
      } else {
        check(comma >= 5, "invalid aperture declaration");
        code = integer(s.substr(3, comma - 4));
        const std::string shape(s.substr(comma - 1, 1));
        check(shape == "C" || shape == "R" || shape == "O", "unsupported aperture shape");
        Text rest = s.substr(comma + 1);
        std::vector<double> dimensions;
        while (!rest.empty()) {
          const auto sep = rest.find('X');
          const double value = number(rest.substr(0, sep), "invalid aperture dimension");
          check(value > 0, "invalid aperture dimension");
          dimensions.push_back(value);
          if (sep == Text::npos) break;
          rest.remove_prefix(sep + 1);
        }
        check((shape == "C" && (dimensions.size() == 1 || dimensions.size() == 2)) ||
                (shape != "C" && dimensions.size() == 2),
              "unsupported aperture hole or dimension count");
        aperture.shape = shape;
        aperture.width = dimensions[0];
        aperture.height = shape == "C" ? dimensions[0] : dimensions[1];
        if (dimensions.size() == 2 && shape == "C") aperture.hole = dimensions[1];
      }
      aperture.function = role;
      aperture.attributes = apertureAttributes;
      check(code >= 10 && code <= 999999 && apertures.size() < 4096 &&
              apertures.emplace(code, std::move(aperture)).second,
            "invalid or repeated aperture");
    } else if (s.starts_with("TO.N,")) {
      check(linear && net.empty(), "invalid net scope");
      net = s.substr(5);
      attr(net);
      objectAttributes["N"] = net;
    } else if (s.starts_with("TO.P,")) {
      check(linear && pin.empty() && !net.empty(), "invalid pin scope");
      pin = s.substr(5);
      const auto comma = pin.find(',');
      check(comma != Text::npos, "pin lacks component");
      attr(Text(pin).substr(0, comma));
      attr(Text(pin).substr(comma + 1));
      objectAttributes["P"] = pin;
    } else if (s.starts_with("TF.") || s.starts_with("TA.") || s.starts_with("TO.")) {
      const auto comma = s.find(',');
      check(comma != Text::npos && comma > 3, "incomplete extended attribute");
      const std::string key(s.substr(3, comma - 3));
      check(key.size() <= 64 &&
              key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_") ==
                std::string::npos,
            "invalid extended attribute name");
      Text fields = s.substr(comma + 1);
      check(!fields.empty(), "empty extended attribute value");
      Json values = Json::array();
      while (!fields.empty()) {
        const auto sep = fields.find(',');
        const auto value = fields.substr(0, sep);
        attr(value);
        values.push_back(std::string(value));
        if (sep == Text::npos) break;
        fields.remove_prefix(sep + 1);
      }
      if (s.starts_with("TF.")) {
        check(!linear, "late file attribute");
        fileAttributes[key] = std::move(values);
      } else if (s.starts_with("TA.")) apertureAttributes[key] = std::move(values);
      else objectAttributes[key] = std::move(values);
    } else check(false, "unsupported extended command");
  }
  // A macro of the primitives that pads::apertureText writes: circle (1), outline (4), vector line
  // (20) and centre line (21), exposed and without variables. Its size covers them around the flash.
  void macro(Text block)
  {
    check(!file.empty(),
          "the CAM audit does not read aperture macros of files without X2 attributes, which pads with "
          "shapes and turned pads use. Check these files with eda verify");
    check(mm && format && !linear, "unexpected aperture declaration");
    const auto star = block.find('*');
    check(star != Text::npos && star > 2, "invalid aperture macro");
    const std::string name(block.substr(2, star - 2));
    attr(name);
    block.remove_prefix(star + 1);
    Aperture result;
    result.shape = "macro";
    result.macro = Json::array();
    double reachX = 0, reachY = 0;
    for (auto begin = block.find_first_not_of(" \r\n\t"); begin != Text::npos;
         begin = block.find_first_not_of(" \r\n\t")) {
      block.remove_prefix(begin);
      const auto end = block.find('*');
      check(end != Text::npos, "unterminated aperture macro");
      Text fields = block.substr(0, end);
      block.remove_prefix(end + 1);
      std::vector<double> values;
      while (true) {
        const auto comma = fields.find(',');
        values.push_back(number(fields.substr(0, comma), "unsupported aperture macro value"));
        check(values.size() <= 10006, "aperture macro exceeds limit");
        if (comma == Text::npos) break;
        fields.remove_prefix(comma + 1);
      }
      const std::size_t size = values.size();
      check(size >= 5 && values[1] == 1, "unsupported aperture macro primitive");
      std::vector<Point> corners;
      double widen = 0, turn = 0;
      if (values[0] == 1 && (size == 5 || size == 6)) {
        widen = values[2] / 2;
        corners = {{values[3], values[4]}};
        if (size == 6) turn = values[5];
        check(widen > 0, "unsupported aperture macro primitive");
      } else if (values[0] == 20 && size == 8) {
        widen = values[2] / 2;
        corners = {{values[3], values[4]}, {values[5], values[6]}};
        turn = values[7];
        check(widen > 0, "unsupported aperture macro primitive");
      } else if (values[0] == 21 && size == 7) {
        check(values[2] > 0 && values[3] > 0, "unsupported aperture macro primitive");
        for (const double sx : {-0.5, 0.5})
          for (const double sy : {-0.5, 0.5})
            corners.push_back({values[4] + sx * values[2], values[5] + sy * values[3]});
        turn = values[6];
      } else {
        // The outline repeats its first corner.
        check(values[0] == 4 && values[2] == std::floor(values[2]) && values[2] >= 3 &&
                static_cast<double>(size) == 2 * values[2] + 6 && values[3] == values[size - 3] &&
                values[4] == values[size - 2],
              "unsupported aperture macro primitive");
        for (std::size_t i = 3; i + 1 < size - 1; i += 2) corners.push_back({values[i], values[i + 1]});
        turn = values.back();
      }
      const double angle = turn * std::numbers::pi / 180, c = std::cos(angle), s = std::sin(angle);
      for (const Point& p : corners) {
        reachX = std::max(reachX, std::abs(p[0] * c - p[1] * s) + widen);
        reachY = std::max(reachY, std::abs(p[0] * s + p[1] * c) + widen);
      }
      result.macro.push_back(values);
    }
    check(!result.macro.empty(), "empty aperture macro");
    result.width = 2 * reachX;
    result.height = 2 * reachY;
    check(macros.size() < 4096 && macros.emplace(name, std::move(result)).second,
          "invalid or repeated aperture macro");
  }
  void arc(const Point& end, double i, double j)
  {
    check(points.size() >= 1, "arc draw without start point");
    const Point start = points.back().get<Point>();
    const double cx = start[0] + i, cy = start[1] + j;
    const double r0 = std::hypot(start[0] - cx, start[1] - cy);
    const double r1 = std::hypot(end[0] - cx, end[1] - cy);
    check(r0 > 1e-9 && std::abs(r0 - r1) <= std::max(2e-5, r0 * 1e-4), "arc radii disagree");
    constexpr double pi = std::numbers::pi;
    const double a0 = std::atan2(start[1] - cy, start[0] - cx);
    const double a1 = std::atan2(end[1] - cy, end[0] - cx);
    double sweep = a1 - a0;
    if (interpolation == "cw") {
      while (sweep >= 0) sweep -= 2 * pi;
    } else {
      while (sweep <= 0) sweep += 2 * pi;
    }
    const double maxAngle = std::min(pi / 12, 2 * std::acos(std::max(-1., 1. - 0.005 / r0)));
    check(maxAngle > 0 && std::isfinite(maxAngle), "arc tessellation failed");
    const auto count = static_cast<std::size_t>(std::ceil(std::abs(sweep) / maxAngle));
    check(count > 0 && count <= 4096, "arc exceeds tessellation limit");
    for (std::size_t n = 1; n < count; ++n) {
      const double angle = a0 + sweep * static_cast<double>(n) / static_cast<double>(count);
      const Point p{cx + r0 * std::cos(angle), cy + r0 * std::sin(angle)};
      points.push_back(p);
      if (!region) {
        const auto& aperture = apertures.at(selected);
        bounds(p, std::max(aperture.width, aperture.height) / 2);
      }
    }
    points.push_back(end);
    if (!region) {
      const auto& aperture = apertures.at(selected);
      bounds(end, std::max(aperture.width, aperture.height) / 2);
    }
  }

  void command(Text s)
  {
    if (s.starts_with("G04")) {
      check(s.size() <= 1024, "comment too long");
      for (const unsigned char c : s) check(c >= 32 && c <= 126, "invalid comment character");
      return;
    }
    if (s == "G75") {
      multiQuadrant = true;
      return;
    }
    if (s.size() > 3 && (s.starts_with("G01") || s.starts_with("G02") || s.starts_with("G03"))) {
      check(s[3] == 'X' || s[3] == 'Y', "expected coordinates after interpolation code");
      command(s.substr(0, 3));
      s.remove_prefix(3);
    }
    if (s == "G01" || s == "G02" || s == "G03") {
      if (s == "G01" && !linear) {
        check(dark && format && mm && !file.empty() &&
                polarity == (file.starts_with("Soldermask,") ? "Negative" : "Positive"),
              "incomplete or conflicting X2 header");
        linear = true;
      }
      interpolation = s == "G01" ? "linear" : (s == "G02" ? "cw" : "ccw");
      return;
    }
    if (s == "G36") {
      check(linear, "missing linear interpolation");
      flush();
      check(!region && role == "Conductor", "unexpected region");
      region = true;
      return;
    }
    check(linear, "missing linear interpolation");
    if (s == "M02") {
      flush();
      check(!region && !attributes.empty() && role.empty() && net.empty() && pin.empty(),
            "unfinished or empty layer");
      ended = true;
      return;
    }
    if (s == "G37") {
      check(region && points.size() >= 4 && points.front() == points.back(), "open region");
      double area = 0;
      for (std::size_t i = 1; i < points.size(); ++i) {
        const Point a = points[i - 1], b = points[i];
        area += a[0] * b[1] - a[1] * b[0];
      }
      check(std::abs(area) > 1e-13, "degenerate region");
      points.erase(points.size() - 1);
      regions.push_back(std::move(points));
      points = Json::array();
      region = false;
      record(role, false);
      return;
    }
    if (s.starts_with('D') && s.find_first_not_of("D0123456789") == Text::npos) {
      check(!region, "aperture change inside region");
      flush();
      selected = integer(s.substr(1));
      check(apertures.contains(selected), "undefined aperture");
      return;
    }
    std::map<char, std::string> fields;
    for (std::size_t p = 0; p < s.size();) {
      const char key = s[p++];
      check(key == 'X' || key == 'Y' || key == 'I' || key == 'J' || key == 'D',
            "unsupported interpolation field");
      const auto begin = p;
      while (p < s.size() && ((s[p] >= '0' && s[p] <= '9') || s[p] == '-')) ++p;
      check(p > begin && fields.emplace(key, std::string(s.substr(begin, p - begin))).second,
            "missing or repeated interpolation field");
    }
    check(
      fields.contains('X') && fields.contains('Y') && fields.contains('D') && (region || selected > 0),
      "invalid XY operation");
    const Point p{coord(fields.at('X')), coord(fields.at('Y'))};
    const auto op = integer(fields.at('D'));
    if (op == 2) {
      check(!fields.contains('I') && !fields.contains('J'), "offset on move operation");
      flush();
      points.push_back(p);
    } else if (op == 1) {
      check(!points.empty(), "draw without move");
      if (!region) {
        const auto& aperture = apertures.at(selected);
        bounds(p, std::max(aperture.width, aperture.height) / 2);
      }
      if (interpolation == "linear") {
        check(!fields.contains('I') && !fields.contains('J'), "offset on linear draw");
        points.push_back(p);
      } else {
        check(multiQuadrant && (fields.contains('I') || fields.contains('J')),
              "arc requires G75 and I/J center offset");
        const double i = fields.contains('I') ? coord(fields.at('I')) : 0;
        const double j = fields.contains('J') ? coord(fields.at('J')) : 0;
        arc(p, i, j);
      }
    } else if (op == 3 && !region) {
      check(!fields.contains('I') && !fields.contains('J'), "invalid flash interpolation");
      flush();
      const auto& a = apertures.at(selected);
      bounds(p, std::max(a.width, a.height) / 2);
      record(a.function, true);
      flashes.push_back({{"x", p[0]},
                         {"y", p[1]},
                         {"shape", a.shape},
                         {"width", a.width},
                         {"height", a.height},
                         {"hole", a.hole},
                         {"diameter", a.shape == "C" ? a.width : 0.0},
                         {"polarity", layerPolarity},
                         {"apertureAttributes", a.attributes}});
      if (!a.macro.is_null()) flashes.back()["macro"] = a.macro;
    } else check(false, "unsupported D operation");
  }
  void read(Text input)
  {
    check(input.size() <= 1024uz * 1024, "CAM input exceeds 1 MiB");
    check(
      !input.starts_with("M48"),
      "this is an Excellon drill file. The CAM audit reads Gerber artwork only, check holes and slots "
      "with eda verify");
    while (!input.empty()) {
      const auto pos = input.find_first_not_of(" \r\n\t");
      if (pos == Text::npos) break;
      input.remove_prefix(pos);
      ++index;
      check(!ended, "unexpected command after M02");
      const bool extended = input.starts_with('%');
      if (extended) input.remove_prefix(1);
      // A macro holds several blocks up to the closing '%'.
      if (extended && input.starts_with("AM")) {
        const auto close = input.find('%');
        check(close != Text::npos, "missing attribute terminator");
        macro(input.substr(0, close));
        input.remove_prefix(close + 1);
        continue;
      }
      const auto end = input.find('*');
      check(end <= 1024 && end > 0, "missing terminator or long command");
      const auto token = input.substr(0, end);
      input.remove_prefix(end + 1);
      if (extended) {
        check(input.starts_with('%'), "missing attribute terminator");
        input.remove_prefix(1);
        parameter(token);
      } else command(token);
    }
    check(ended, "missing M02");
  }
};
}  // namespace
Json cam(const Json& args)
{
  Reader r;
  try {
    r.read(args.at("gerber").get_ref<const std::string&>());
    if (args.contains("reference")) {
      Reader ref;
      ref.read(args.at("reference").get_ref<const std::string&>());
      check(ref.file == r.file && ref.polarity == r.polarity, "layer identity mismatch");
      check(ref.fileAttributes == r.fileAttributes && ref.attributes == r.attributes,
            "attribute mismatch");
      check(ref.strokes == r.strokes && ref.regions == r.regions && ref.flashes == r.flashes,
            "geometry mismatch");
    }
    if (args.contains("fileFunction")) check(args.at("fileFunction") == r.file, "unexpected layer");
    const double w = std::max(0., r.xmax) - std::min(0., r.xmin),
                 h = std::max(0., r.ymax) - std::min(0., r.ymin);
    return {{"valid", true},
            {"compared", args.contains("reference")},
            {"fileFunction", r.file},
            {"filePolarity", r.polarity},
            {"fileAttributes", std::move(r.fileAttributes)},
            {"objectCount", r.attributes.size()},
            {"attributes", std::move(r.attributes)},
            {"regions", std::move(r.regions)},
            {"boundsMm", {{r.xmin, r.ymin}, {r.xmax, r.ymax}}},
            {"artwork",
             {{"width", w},
              {"height", h},
              {"flashes", std::move(r.flashes)},
              {"strokes", std::move(r.strokes)}}}};
  } catch (const std::invalid_argument& e) {
    return {{"valid", false}, {"command", r.index}, {"reason", e.what()}};
  }
}
}  // namespace scadagent::eda
