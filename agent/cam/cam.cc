#include "cam.h"
#include "agent.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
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
void attr(Text s)
{
  check(!s.empty() && s.size() <= 127, "empty or long attribute");
  for (const unsigned char c : s)
    check(c >= 32 && c <= 126 && c != ',' && c != '%' && c != '*' && c != '\\',
          "invalid attribute character");
}
struct Aperture {
  double diameter = 0;
  std::string function;
};
struct Reader {
  std::map<std::int64_t, Aperture> apertures;
  std::string file, polarity, role, net, pin;
  Json flashes = Json::array(), strokes = Json::array(), regions = Json::array(), points = Json::array(),
       attributes = Json::array();
  std::int64_t selected = 0;
  bool format = false, mm = false, dark = false, linear = false, region = false, ended = false;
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
      check(!net.empty() &&
              (flash ? (function == "ViaPad" || function == "ComponentPad" || function == "SMDPad,CuDef")
                     : function == "Conductor"),
            "copper function/net mismatch");
    else check(net.empty() && pin.empty(), "unexpected net or pin on non-copper artwork");
    check(pin.empty() || (flash && function != "ViaPad"), "unexpected pin on non-pad");
    if (file == "Profile,NP") check(function == "Profile" && !flash, "profile must be a path");
    attributes.push_back({{"net", net}, {"pin", pin}, {"role", function}});
    check(attributes.size() <= 32768, "object limit exceeded");
  }
  void flush()
  {
    if (points.empty()) return;
    check(!region && points.size() >= 2, "incomplete draw path");
    const auto& a = apertures.at(selected);
    if (file == "Profile,NP")
      check(points.size() >= 4 && points.front() == points.back(), "open board profile");
    record(a.function, false);
    strokes.push_back({{"points", std::move(points)}, {"width", a.diameter}});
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
      return;
    }
    if (s.starts_with("TF.GenerationSoftware,")) {
      check(!linear, "late software attribute");
      return;
    }
    if (s.starts_with("TF.FileFunction,")) {
      check(file.empty() && !linear, "duplicate/late FileFunction");
      file = s.substr(16);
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
    } else if (s == "FSLAX46Y46") {
      check(!format && !linear, "duplicate/late format");
      format = true;
    } else if (s == "MOMM") {
      check(!mm && !linear, "duplicate/late units");
      mm = true;
    } else if (s == "LPD") {
      check(!dark && !linear, "unexpected layer polarity");
      dark = true;
    } else if (s.starts_with("TA.AperFunction,")) {
      check(role.empty(), "aperture function already active");
      role = s.substr(16);
      check(!role.empty(), "missing aperture function");
    } else if (s.starts_with("ADD")) {
      check(mm && format && !linear, "unexpected aperture declaration");
      const auto pos = s.find("C,");
      check(pos != Text::npos && pos > 3, "only circular apertures supported");
      const auto code = integer(s.substr(3, pos - 3));
      const auto diameter = s.substr(pos + 2);
      check(diameter.find_first_not_of("0123456789.") == Text::npos, "bad diameter");
      double d = 0;
      const auto r =
        std::from_chars(diameter.data(), diameter.data() + diameter.size(), d, std::chars_format::fixed);
      check(r.ec == std::errc{} && r.ptr == diameter.data() + diameter.size() && d > 0 && d < 10000,
            "invalid diameter");
      check(code >= 10 && code <= 999999 && apertures.size() < 4096 &&
              apertures.emplace(code, Aperture{.diameter = d, .function = role}).second,
            "invalid or repeated aperture");
    } else if (s.starts_with("TO.N,")) {
      check(linear && net.empty(), "invalid net scope");
      net = s.substr(5);
      attr(net);
    } else if (s.starts_with("TO.P,")) {
      check(linear && pin.empty() && !net.empty(), "invalid pin scope");
      pin = s.substr(5);
      const auto comma = pin.find(',');
      check(comma != Text::npos, "pin lacks component");
      attr(Text(pin).substr(0, comma));
      attr(Text(pin).substr(comma + 1));
    } else check(false, "unsupported extended command");
  }
  void command(Text s)
  {
    if (s == "G01") {
      check(!linear && dark && format && mm && !file.empty() &&
              polarity == (file.starts_with("Soldermask,") ? "Negative" : "Positive"),
            "incomplete or conflicting X2 header");
      linear = true;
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
    if (s == "G36") {
      flush();
      check(!region && role == "Conductor", "unexpected region");
      region = true;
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
    if (s.starts_with('D')) {
      check(!region, "aperture change inside region");
      flush();
      selected = integer(s.substr(1));
      check(apertures.contains(selected), "undefined aperture");
      return;
    }
    const auto y = s.find('Y');
    check(s.starts_with('X') && y != Text::npos && y + 4 < s.size() && (region || selected > 0),
          "invalid XY operation");
    const Point p{coord(s.substr(1, y - 1)), coord(s.substr(y + 1, s.size() - y - 4))};
    const auto op = s.substr(s.size() - 3);
    bounds(p, region ? 0 : apertures.at(selected).diameter / 2);
    if (op == "D02") {
      flush();
      points.push_back(p);
    } else if (op == "D01") {
      check(!points.empty(), "draw without move");
      points.push_back(p);
    } else if (op == "D03" && !region) {
      flush();
      const auto& a = apertures.at(selected);
      record(a.function, true);
      flashes.push_back({{"x", p[0]}, {"y", p[1]}, {"diameter", a.diameter}});
    } else check(false, "unsupported D operation");
  }
  void read(Text input)
  {
    check(input.size() <= 1024uz * 1024, "CAM input exceeds 1 MiB");
    while (!input.empty()) {
      const auto pos = input.find_first_not_of(" \r\n\t");
      if (pos == Text::npos) break;
      input.remove_prefix(pos);
      ++index;
      check(!ended, "unexpected command after M02");
      const bool extended = input.starts_with('%');
      if (extended) input.remove_prefix(1);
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
      check(ref.attributes == r.attributes, "attribute mismatch");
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
