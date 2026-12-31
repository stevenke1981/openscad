#include "live/scope.h"
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace scadagent::live {
namespace {
std::uint64_t natural(const Json& n)
{
  if (!n.is_number_integer() || (!n.is_number_unsigned() && n.get<std::int64_t>() < 0))
    throw std::invalid_argument("Expected a nonnegative integer");
  return n.get<std::uint64_t>();
}
}  // namespace

Json updateScope(const Json& previous, const Json& args)
{
  const auto revision = previous.is_null() ? 0 : natural(previous.at("revision"));
  if (revision != natural(args.at("expectedRevision")) ||
      revision == std::numeric_limits<std::uint64_t>::max())
    throw std::invalid_argument("Stale scope revision. Read openscad://scope before editing");
  const bool replace = args.at("action") == "publish";
  if (!replace && (args.at("action") != "select" || previous.is_null() || args.contains("result")))
    throw std::invalid_argument("Publish a waveform before selecting a cursor");
  const auto& source = replace ? args.at("result") : previous;
  const auto& samples = source.at("samples");
  const bool dc = source.at("analysis") == "dc";
  if ((!dc && source.at("analysis") != "tran") || !samples.is_array() || samples.size() < 2)
    throw std::invalid_argument("Scope needs at least two transient or voltage sweep samples");
  const auto *axis = dc ? "sweep" : "time";
  Json state{{"analysis", source.at("analysis")}, {"samples", samples}, {"revision", revision + 1}};
  if (dc) {
    if (source.value("sweepUnit", "") != "V")
      throw std::invalid_argument("DC scope requires sweepUnit V");
    state["sweepUnit"] = "V";
  }
  const bool descending = dc && samples[1].at(axis) < samples[0].at(axis);
  const auto index = args.contains("index") ? natural(args.at("index")) : 0;
  if (index >= samples.size()) throw std::invalid_argument("Cursor index outside sample range");
  double last = -std::numeric_limits<double>::infinity();
  for (const auto& sample : samples) {
    const auto t = sample.at(axis).get<double>() * (descending ? -1 : 1);
    if (!std::isfinite(t) || t <= last)
      throw std::invalid_argument("Expected finite strictly monotonic samples");
    last = t;
    for (const auto *group : {"voltages", "currents"}) {
      const auto& fields = sample.at(group);
      const auto& first = samples.front().at(group);
      if (!fields.is_object() || fields.size() != first.size())
        throw std::invalid_argument("Inconsistent scope channels");
      for (const auto& [key, value] : fields.items())
        if (key.empty() || !first.contains(key) || !value.is_number() ||
            !std::isfinite(value.get<double>()))
          throw std::invalid_argument("Expected consistent finite scope channels");
    }
  }
  const auto signal = args.at("signal").get<std::string>();
  if (signal.size() < 4 || signal[1] != '(' || signal.back() != ')' ||
      (signal[0] != 'V' && signal[0] != 'I'))
    throw std::invalid_argument("Use V(node) or I(part)");
  const auto& row = samples.at(index);
  state["index"] = index;
  state["signal"] = signal;
  state["cursor"] = {
    {axis, row.at(axis)},
    {"value",
     row.at(signal[0] == 'V' ? "voltages" : "currents").at(signal.substr(2, signal.size() - 3))},
    {"unit", signal[0] == 'V' ? "V" : "A"}};
  if (state.dump().size() >= 1024uz * 1024)
    throw std::invalid_argument("Scope exceeds 1 MiB. Reduce output steps");
  return state;
}
}  // namespace scadagent::live
