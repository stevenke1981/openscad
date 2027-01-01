#include "agent.h"
#include "multilayer/factory.h"
#include "pads/pads.h"
#include <cstddef>

#include <cmath>
#include <cstdint>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace scadagent {
namespace {

constexpr std::int64_t gerber_scale = 1'000'000;

std::int64_t gerber_coordinate(double value)
{
  if (std::abs(value) >= 10000.0 || std::abs(std::round(value * gerber_scale)) >= 1e10)
    throw std::invalid_argument("Coordinate exceeds Gerber 4.6 range");
  return static_cast<std::int64_t>(std::llround(value * gerber_scale));
}

std::string xy(double x, double y)
{
  return "X" + std::to_string(gerber_coordinate(x)) + "Y" + std::to_string(gerber_coordinate(y));
}

double number(const Json& object, const char *key)
{
  if (!object.contains(key) || !object.at(key).is_number())
    throw std::invalid_argument(std::string("missing numeric field: ") + key);
  const double value = object.at(key).get<double>();
  if (!std::isfinite(value)) throw std::invalid_argument(std::string("non-finite field: ") + key);
  return value;
}

}  // namespace

Json fabricate(const Json& input)
{
  const auto board = pcb(input);
  if (!board.at("valid").get<bool>())
    throw std::invalid_argument("PCB validation failed: " + board.at("violations").front().dump());
  const auto& args = board.contains("expanded") ? board.at("expanded") : input;
  if (args.contains("layers")) return multilayerFiles(args);
  const double width = number(args, "width");
  const double height = number(args, "height");
  if (width <= 0.0 || height <= 0.0) throw std::invalid_argument("board dimensions must be positive");

  const Json empty = Json::array();
  const Json& pads = args.contains("pads") ? args.at("pads") : empty;
  const Json& traces = args.contains("traces") ? args.at("traces") : empty;
  if (!pads.is_array() || !traces.is_array())
    throw std::invalid_argument("pads and traces must be arrays");

  std::ostringstream copper;
  copper << "%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\n";
  std::map<pads::Aperture, int> apertures;
  const auto useAperture = [&](const pads::Aperture& shape) {
    apertures.emplace(shape, static_cast<int>(apertures.size()) + 10);
  };
  for (const auto& pad : pads) useAperture(pads::aperture(pads::outline(pad)));
  for (const auto& trace : traces) {
    const double line_width = number(trace, "width");
    if (line_width <= 0.0) throw std::invalid_argument("trace width must be positive");
    useAperture(pads::roundAperture(line_width));
  }
  for (const auto& [shape, code] : apertures) copper << pads::apertureText(code, shape);

  for (const auto& pad : pads) {
    const double x = number(pad, "x");
    const double y = number(pad, "y");
    copper << 'D' << apertures.at(pads::aperture(pads::outline(pad))) << "*\n" << xy(x, y) << "D03*\n";
  }
  for (const auto& trace : traces) {
    const double line_width = number(trace, "width");
    if (!trace.contains("points") || !trace.at("points").is_array() || trace.at("points").size() < 2)
      throw std::invalid_argument("trace requires at least two points");
    const auto& points = trace.at("points");
    copper << 'D' << apertures.at(pads::roundAperture(line_width)) << "*\n";
    for (std::size_t i = 0; i < points.size(); ++i) {
      if (!points[i].is_array() || points[i].size() != 2 || !points[i][0].is_number() ||
          !points[i][1].is_number())
        throw std::invalid_argument("trace point must be [x,y]");
      const double x = points[i][0].get<double>();
      const double y = points[i][1].get<double>();
      if (!std::isfinite(x) || !std::isfinite(y))
        throw std::invalid_argument("trace point must be finite");
      copper << xy(x, y) << (i == 0 ? "D02*\n" : "D01*\n");
    }
  }
  copper << "M02*\n";

  std::ostringstream outline;
  outline << "%FSLAX46Y46*%\n%MOMM*%\n%LPD*%\n%ADD10C,0.100000*%\nD10*\n";
  outline << xy(0, 0) << "D02*\n"
          << xy(width, 0) << "D01*\n"
          << xy(width, height) << "D01*\n"
          << xy(0, height) << "D01*\n"
          << xy(0, 0) << "D01*\nM02*\n";

  std::vector<pads::Hole> drills;
  for (const auto& pad : pads) {
    if (!pad.contains("drill") || pad.at("drill").is_null()) continue;
    if (!pad.at("drill").is_number()) throw std::invalid_argument("drill must be numeric");
    const double drill = pad.at("drill").get<double>();
    if (!std::isfinite(drill) || drill <= 0.0) throw std::invalid_argument("drill must be positive");
    const auto hole = pads::hole(pad).value();
    requireRing(pads::outline(pad), hole, hole.name);
    drills.push_back(hole);
  }
  const auto unplated = pads::unplated(args);

  Json files{{"copper", copper.str()}, {"outline", outline.str()}, {"drill", excellon(drills)}};
  if (!unplated.empty()) files["drillUnplated"] = excellon(unplated);
  return files;
}

}  // namespace scadagent
