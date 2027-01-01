#include "rules.h"
#include "agent.h"
#include "models/models.h"
#include <cmath>
#include <exception>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent {
namespace {
std::string key(std::string text)
{
  for (auto& c : text)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return text;
}
using Graph = std::map<std::string, std::set<std::string>>;
std::set<std::string> reachable(const Graph& graph)
{
  std::vector<std::string> stack{"0"};
  std::set<std::string> seen;
  while (!stack.empty()) {
    const auto node = stack.back();
    stack.pop_back();
    if (!seen.insert(node).second || !graph.contains(node)) continue;
    for (const auto& other : graph.at(node)) stack.push_back(other);
  }
  return seen;
}
}  // namespace

Json erc(const Json& circuit)
{
  const auto& parts = circuit.at("components");
  // Parts without a model. Each connects its nets, since nothing is known about the inside.
  const Json custom = circuit.value("custom", Json::array());
  if (!parts.is_array() || parts.size() + custom.size() == 0 || parts.size() > 2048)
    throw std::invalid_argument("ERC needs 1 to 2048 components");
  Json errors = Json::array(), warnings = Json::array();
  std::set<std::string> refs, ids, driven;
  std::map<std::string, std::string> nets;
  std::map<std::string, std::vector<std::string>> pins;
  Graph connected, conducting;
  std::map<std::string, std::vector<std::pair<std::string, double>>> sources;
  const auto use = [&](const std::string& net, const std::string& ref) {
    const auto [it, added] = nets.emplace(key(net), net);
    if (!added && it->second != net)
      errors.push_back({{"type", "ambiguous_net"}, {"net", net}, {"other", it->second}});
    if (added && it->first == "GND")
      errors.push_back({{"type", "ground_alias"}, {"net", net}, {"message", "Use 0 for SPICE ground"}});
    pins[net].push_back(ref);
  };
  for (const auto& item : parts) {
    if (!item.is_object()) throw std::invalid_argument("Each component must be an object");
    const auto ref = item.value("name", std::string{});
    const auto type = key(item.value("type", std::string{}));
    if (!refs.insert(key(ref)).second) errors.push_back({{"type", "duplicate_reference"}, {"ref", ref}});
    Json info;
    try {
      auto base = item;
      if (type == "I" || type == "V")
        for (const auto *field : {"ac", "phase", "waveform"}) base.erase(field);
      info = device(base);
    } catch (const std::exception& e) {
      errors.push_back({{"type", "invalid_device"}, {"ref", ref}, {"message", e.what()}});
      continue;
    }
    if (!ids.insert(key(info.at("reference"))).second)
      errors.push_back({{"type", "duplicate_spice_id"}, {"ref", ref}});
    const auto terminals = info.at("pins").get<std::vector<std::string>>();
    const auto& first = terminals.front();
    for (const auto& net : terminals) {
      use(net, ref);
      connected[first].insert(net);
      connected[net].insert(first);
      if (type != "C" && type != "I") {
        conducting[first].insert(net);
        conducting[net].insert(first);
      }
    }
    const auto& second = terminals[1];
    if (terminals.size() == 2 && first == second)
      errors.push_back({{"type", "shorted_terminals"}, {"ref", ref}, {"net", first}});
    if (type == "X" && !driven.insert(terminals[2]).second)
      errors.push_back({{"type", "multiple_outputs"}, {"net", terminals[2]}, {"ref", ref}});
    if (type != "V" || first == second) continue;
    // Traverse the ideal source tree to distinguish contradictory DC levels from redundant cycles.
    const double volts = item.at("value");
    std::map<std::string, double> potential{{second, 0}};
    std::vector<std::string> pending{second};
    while (!pending.empty() && !potential.contains(first)) {
      const auto node = pending.back();
      pending.pop_back();
      for (const auto& [next, delta] : sources[node]) {
        if (potential.emplace(next, potential.at(node) + delta).second) pending.push_back(next);
      }
    }
    if (potential.contains(first)) {
      const bool conflict = std::abs(potential.at(first) - volts) > 1e-10 * (1 + std::abs(volts));
      errors.push_back({{"type", conflict ? "conflicting_sources" : "ideal_source_loop"}, {"ref", ref}});
    } else {
      sources[second].emplace_back(first, volts);
      sources[first].emplace_back(second, -volts);
    }
  }
  for (const auto& item : custom) {
    const auto ref = item.at("name").get<std::string>();
    if (!refs.insert(key(ref)).second) errors.push_back({{"type", "duplicate_reference"}, {"ref", ref}});
    std::string first;
    for (const auto& pin : item.at("pins")) {
      if (pin.at("noConnect") == true) continue;
      const auto net = pin.at("net").get<std::string>();
      use(net, ref);
      if (first.empty()) first = net;
      for (auto *graph : {&connected, &conducting}) {
        (*graph)[first].insert(net);
        (*graph)[net].insert(first);
      }
    }
  }
  // Without a modelled part there is no simulation that needs a reference node.
  const bool modelled = !parts.empty();
  if (modelled && !pins.contains("0")) errors.push_back({{"type", "missing_ground"}});
  const auto path = reachable(connected);
  const auto dc = reachable(conducting);
  for (const auto& [node, users] : pins) {
    if (modelled && !path.contains(node)) errors.push_back({{"type", "floating_net"}, {"net", node}});
    else if (modelled && !dc.contains(node))
      warnings.push_back({{"type", "no_dc_return"}, {"net", node}});
    if (users.size() == 1 && node != "0")
      warnings.push_back({{"type", "single_pin_net"}, {"net", node}, {"ref", users.front()}});
  }
  for (const auto& node : driven)
    if (node == "0" || (sources.contains(node) && !sources.at(node).empty()))
      errors.push_back({{"type", "output_on_voltage_source"}, {"net", node}});
  return {{"valid", errors.empty()},
          {"violations", std::move(errors)},
          {"warnings", std::move(warnings)},
          {"summary", {{"components", parts.size() + custom.size()}, {"nets", pins.size()}}}};
}
}  // namespace scadagent
