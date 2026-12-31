#include "impedance.h"
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>
#include "agent.h"
#include <utility>

namespace scadagent::eda {
namespace {
double finiteIn(const Json& args, const char *key, double low, double high)
{
  const auto& field = args.at(key);
  if (!field.is_number()) throw std::invalid_argument(std::string("Expected numeric ") + key);
  const double value = field.get<double>();
  if (!std::isfinite(value) || value < low || value > high)
    throw std::invalid_argument(std::string("Outside impedance model domain: ") + key);
  return value;
}

int layerOf(const Json& item)
{
  if (!item.at("layer").is_number_integer()) throw std::invalid_argument("Expected integer layer");
  return static_cast<int>(finiteIn(item, "layer", 1, 8));
}
}  // namespace

Json impedance(const Json& args)
{
  const auto& action = args.at("action");
  const bool solve = action == "synthesize";
  if (!solve && action != "analyze") throw std::invalid_argument("Choose analyze or synthesize");
  if (solve && args.contains("width")) throw std::invalid_argument("Omit width for synthesis");
  if (!solve && args.contains("widthStep")) throw std::invalid_argument("widthStep is for synthesis");
  const auto geometry = args.value("geometry", "microstrip");
  const bool strip = geometry == "stripline";
  if (!strip && geometry != "microstrip")
    throw std::invalid_argument("Choose microstrip or symmetric stripline");
  // TI SLLA311, fig. 11 and equations 4–7. All dimensions use the same length unit.
  // Enforce a bounded application range, not a guarantee of accuracy.
  const double h = finiteIn(args, "height", 0.001, 10);
  const double er = finiteIn(args, "er", 1, 20);
  const double t = finiteIn(args, "thickness", 0.0001, h * 0.5);
  const double b = 2 * h + t;
  const double scale = strip ? 60 / std::sqrt(er) : 88.75 / std::sqrt(er + 1.47);
  const double span = strip ? 1.9 * b : 5.97 * h;
  const bool paired = args.contains("gap");
  const double gap = paired ? finiteIn(args, "gap", 0.2 * h, 1000) : 0;
  const double coupling =
    paired ? 2 * (1 - (strip ? 0.748 : 0.48) * std::exp(-(strip ? 2.9 : 0.96) * gap / h)) : 1;
  const bool controlled = solve || args.contains("target");
  if (!controlled && args.contains("tolerance")) throw std::invalid_argument("tolerance needs a target");
  const double target = controlled ? finiteIn(args, "target", 1, 1000) : 0;
  const double tolerance = args.contains("tolerance") ? finiteIn(args, "tolerance", 0, 100) : 5;
  const double ideal = solve ? (span * std::exp(-target / (scale * coupling)) - t) / 0.8
                             : finiteIn(args, "width", 0.1 * h, 3 * h);
  if (ideal < 0.1 * h || ideal > 3 * h)
    throw std::invalid_argument("No width in the supported w/h range for this impedance target");
  double width = ideal;
  if (args.contains("widthStep")) {
    const double step = finiteIn(args, "widthStep", 1e-6, 10);
    width = step * std::round(ideal / step);
  }
  if (width < 0.1 * h || width > 3 * h) throw std::invalid_argument("Rounded width outside model range");
  const double single = scale * std::log(span / (0.8 * width + t));
  const double ohms = single * coupling;
  Json result{{"valid", true},
              {"geometry", geometry},
              {"width", width},
              {"singleOhms", single},
              {"ohms", ohms},
              {"differential", paired},
              {"er", er},
              {"height", h},
              {"thickness", t},
              {"method", "TI SLLA311 equations 4-7 (nominal estimate)"},
              {"assumptions",
               "Uniform cross section and continuous reference. No mask, bends, via discontinuities, "
               "loss or dispersion."}};
  if (solve) result["idealWidth"] = ideal;
  if (strip) result["planeSpacing"] = b;
  if (paired) result["gap"] = gap;
  if (controlled) {
    const double error = 100 * (ohms - target) / target;
    result["target"] = target;
    result["errorPercent"] = error;
    result["tolerance"] = tolerance;
    result["valid"] = std::abs(error) <= tolerance + 1e-10;
  }
  return result;
}

Json checkPairImpedance(const Json& args)
{
  std::set<int> needed{layerOf(args)};
  for (const auto& transition : args.at("transitions")) needed.insert(layerOf(transition));
  const auto& rules = args.at("impedance");
  if (!rules.is_array() || rules.size() != needed.size())
    throw std::invalid_argument("Supply one impedance rule per used layer");
  Json checks = Json::array();
  for (auto rule : rules) {
    const int layer = layerOf(rule);
    if (!needed.erase(layer) || !rule.contains("target"))
      throw std::invalid_argument("Expected a unique routed layer and impedance target");
    for (const auto& [key, value] : rule.items())
      if (key != "layer" && key != "geometry" && key != "er" && key != "height" && key != "thickness" &&
          key != "target" && key != "tolerance")
        throw std::invalid_argument("Unexpected pair impedance field: " + key);
    rule["action"] = "analyze";
    rule["width"] = args.at("width");
    rule["gap"] = args.at("gap");
    auto check = impedance(rule);
    if (!check.at("valid").get<bool>())
      throw std::invalid_argument("Differential impedance outside tolerance on layer " +
                                  std::to_string(layer) + " (" +
                                  std::to_string(check.at("ohms").get<double>()) + " ohms)");
    check["layer"] = layer;
    checks.push_back(std::move(check));
  }
  return checks;
}
}  // namespace scadagent::eda
