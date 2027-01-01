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
  // Parts with a subcircuit model, flattened by electrical::flattenModels. Their internal nodes have
  // names with a dot, which no net of a design has.
  const Json modelled = circuit.value("modelled", Json::array());
  if (!parts.is_array() || parts.size() + custom.size() + modelled.size() == 0 || parts.size() > 2048)
    throw std::invalid_argument("ERC needs 1 to 2048 components");
  Json errors = Json::array(), warnings = Json::array();
  std::set<std::string> refs, ids, driven;
  std::map<std::string, std::string> nets;
  std::map<std::string, std::vector<std::string>> pins;
  Graph connected, conducting;
  std::map<std::string, std::vector<std::pair<std::string, double>>> sources;
  // An ideal voltage source. Traverses the source tree to distinguish contradictory DC levels from
  // redundant cycles.
  const auto ideal = [&](const std::string& first, const std::string& second, double volts,
                         const std::string& ref) {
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
  };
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
    ideal(first, second, item.at("value").get<double>(), ref);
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
  std::map<std::string, Json> open;                       // net of a no-connect pin that a model uses
  std::map<std::string, std::set<std::string>> touching;  // modelled parts on a net
  std::map<std::string, std::string> owners;              // internal node to part
  std::set<std::string> idle;  // nets of pins through which a model draws no current
  for (const auto& part : modelled) {
    const auto ref = part.at("name").get<std::string>();
    if (!refs.insert(key(ref)).second) errors.push_back({{"type", "duplicate_reference"}, {"ref", ref}});
    for (const auto& net : part.at("idle")) idle.insert(net.get<std::string>());
    for (const auto& item : part.value("ignored", Json::array())) {
      std::string message = ref + ": .MODEL " + item.at("model").get<std::string>();
      for (const auto& [field, label] : {std::pair{"parameters", ". Not used: "},
                                         std::pair{"fixedCapacitance", ". Taken at zero bias: "}}) {
        if (!item.contains(field)) continue;
        std::string separator = label;
        for (const auto& name : item.at(field)) {
          message += separator + name.get<std::string>();
          separator = ", ";
        }
      }
      Json warning = item;
      warning.erase("part");
      warning["type"] = "ignored_model_parameters";
      warning["ref"] = ref;
      warning["message"] = message;
      warnings.push_back(std::move(warning));
    }
    for (const auto& pin : part.at("pins")) {
      if (pin.at("used") != true) continue;  // the model draws no current through it
      const auto net = pin.at("net").get<std::string>();
      use(net, ref);
      touching[net].insert(ref);
      if (pin.at("noConnect") == true) open[net] = pin, open[net]["ref"] = ref;
    }
    for (const auto& element : part.at("elements")) {
      for (const auto& node : element.at("nodes")) {
        const auto name = node.get<std::string>();
        pins.try_emplace(name);
        if (name.contains('.')) owners.emplace(name, ref);
      }
      for (const auto& [field, graph] :
           {std::pair{"connect", &connected}, std::pair{"dc", &conducting}}) {
        for (const auto& edge : element.at(field)) {
          const auto a = edge.at(0).get<std::string>(), b = edge.at(1).get<std::string>();
          (*graph)[a].insert(b);
          (*graph)[b].insert(a);
        }
      }
      if (element.contains("shorted")) {
        const auto net = element.at("shorted").get<std::string>();
        errors.push_back({{"type", "shorted_source"},
                          {"ref", ref},
                          {"message", ref + ": " + element.at("name").get<std::string>() +
                                        " of its model is a voltage source with both ends on net " +
                                        net + ". Wire those pins to different nets"}});
      }
      if (element.contains("voltage")) {
        const auto& nodes = element.at("nodes");
        ideal(nodes.at(0), nodes.at(1), element.at("voltage").get<double>(), ref);
      }
    }
  }
  // Without a modelled part there is no simulation that needs a reference node.
  const bool simulated = !parts.empty() || !modelled.empty();
  const bool grounded = pins.contains("0");
  if (simulated && !grounded) errors.push_back({{"type", "missing_ground"}});
  const auto path = reachable(connected);
  const auto dc = reachable(conducting);
  std::set<std::string> reported;  // parts with a floating net that the user can wire
  for (const auto& [node, users] : pins) {
    if (owners.contains(node)) continue;
    if (const auto pin = open.find(node); pin != open.end()) {
      if (dc.contains(node)) continue;
      const auto ref = pin->second.at("ref").get<std::string>();
      const auto number = pin->second.at("number").get<std::string>();
      const auto port = pin->second.at("port").get<std::string>();
      reported.insert(ref);
      errors.push_back({{"type", "floating_model_pin"},
                        {"ref", ref},
                        {"pin", number},
                        {"message", ref + ": pin " + number + " (port " + port +
                                      ") is marked no-connect, but the model gives it no DC path to "
                                      "ground. Wire the pin and remove it from noConnect"}});
      continue;
    }
    const auto noted = [&](Json finding) {
      if (const auto found = touching.find(node); found != touching.end())
        finding["parts"] = found->second;
      return finding;
    };
    if (simulated && !path.contains(node)) {
      errors.push_back(noted({{"type", "floating_net"}, {"net", node}}));
      if (touching.contains(node)) reported.insert(touching.at(node).begin(), touching.at(node).end());
    } else if (simulated && !dc.contains(node))
      warnings.push_back(noted({{"type", "no_dc_return"}, {"net", node}}));
    if (users.size() == 1 && node != "0" && !idle.contains(node))
      warnings.push_back({{"type", "single_pin_net"}, {"net", node}, {"ref", users.front()}});
  }
  // An internal node matters only if no wiring of the part explains it.
  for (const auto& [node, ref] : owners)
    if (grounded && !path.contains(node) && reported.insert(ref).second)
      errors.push_back({{"type", "floating_model"},
                        {"ref", ref},
                        {"message", ref + ": its model leaves node " + node +
                                      " without a path to ground 0. Correct the subcircuit or wire "
                                      "the pins that lead to ground"}});
  for (const auto& node : driven)
    if (node == "0" || (sources.contains(node) && !sources.at(node).empty()))
      errors.push_back({{"type", "output_on_voltage_source"}, {"net", node}});
  return {{"valid", errors.empty()},
          {"violations", std::move(errors)},
          {"warnings", std::move(warnings)},
          {"summary",
           {{"components", parts.size() + custom.size() + modelled.size()},
            {"nets", pins.size() - owners.size()}}}};
}
}  // namespace scadagent
