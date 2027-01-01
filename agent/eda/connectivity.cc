#include "connectivity.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include "agent.h"
#include "electrical/library.h"

namespace scadagent::eda {
namespace {

constexpr std::size_t kMaxItems = 2048;
constexpr std::size_t kMaxNames = 128;
constexpr std::size_t kMaxNets = 512;

bool token(const std::string& value, bool allow_dot = false)
{
  if (value.empty() || value.size() > kMaxNames) return false;
  for (const unsigned char c : value) {
    if (!(std::isalnum(c) || c == '_' || c == '-' || (allow_dot && c == '.'))) return false;
  }
  return true;
}

std::string upperAscii(std::string value)
{
  for (char& c : value)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return value;
}

bool componentToken(const std::string& value)
{
  if (value.empty() || value.size() > kMaxNames ||
      !((value[0] >= 'a' && value[0] <= 'z') || (value[0] >= 'A' && value[0] <= 'Z')))
    return false;
  for (const unsigned char c : value)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
      return false;
  return true;
}

bool netToken(const std::string& value)
{
  if (value.empty() || value.size() > kMaxNames) return false;
  for (const unsigned char c : value)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'))
      return false;
  return true;
}

std::string requiredString(const Json& object, const char *key, bool allow_dot = false)
{
  if (!object.is_object() || !object.contains(key) || !object.at(key).is_string())
    throw std::invalid_argument(std::string("missing string field: ") + key);
  const auto value = object.at(key).get<std::string>();
  if (!token(value, allow_dot))
    throw std::invalid_argument(std::string("invalid token in field: ") + key);
  return value;
}

void rejectUnknown(const Json& object, const std::set<std::string>& allowed, const std::string& context)
{
  for (const auto& [key, unused] : object.items()) {
    (void)unused;
    if (!allowed.contains(key))
      throw std::invalid_argument(std::string(context).append(" has unsupported field: ").append(key));
  }
}

double finiteNumber(const Json& object, const char *key, bool required = true)
{
  if (!object.contains(key)) {
    if (required) throw std::invalid_argument(std::string("missing numeric field: ") + key);
    return 0;
  }
  if (!object.at(key).is_number())
    throw std::invalid_argument(std::string("field must be numeric: ") + key);
  const double result = object.at(key).get<double>();
  if (!std::isfinite(result) || std::abs(result) > 1e12)
    throw std::invalid_argument(std::string("field must be finite and within +/-1e12: ") + key);
  return result;
}

void validateWaveform(const Json& waveform, const std::string& name)
{
  if (!waveform.is_object() || !waveform.contains("type") || !waveform.at("type").is_string())
    throw std::invalid_argument(name + ".waveform must be a pulse or sin object");
  const std::string type = upperAscii(waveform.at("type").get<std::string>());
  const auto exact = [&waveform, &name](const std::set<std::string>& expected) {
    if (waveform.size() != expected.size())
      throw std::invalid_argument(name + ".waveform has unsupported fields");
    for (const auto& [key, value] : waveform.items()) {
      (void)value;
      if (!expected.contains(key))
        throw std::invalid_argument(
          std::string(name).append(".waveform has unsupported field: ").append(key));
    }
  };
  if (type == "PULSE") {
    exact({"type", "low", "high", "delay", "rise", "fall", "width", "period"});
    (void)finiteNumber(waveform, "low");
    (void)finiteNumber(waveform, "high");
    const double delay = finiteNumber(waveform, "delay");
    const double rise = finiteNumber(waveform, "rise");
    const double fall = finiteNumber(waveform, "fall");
    const double width = finiteNumber(waveform, "width");
    const double period = finiteNumber(waveform, "period");
    if (delay < 0 || rise < 0 || fall < 0 || width < 0 || period <= 0 || rise + fall + width > period)
      throw std::invalid_argument(name + ".waveform pulse timing is invalid");
  } else if (type == "SIN") {
    exact({"type", "offset", "amplitude", "frequency", "delay", "damping", "phase"});
    (void)finiteNumber(waveform, "offset");
    const double amplitude = finiteNumber(waveform, "amplitude");
    const double frequency = finiteNumber(waveform, "frequency");
    const double delay = finiteNumber(waveform, "delay");
    const double damping = finiteNumber(waveform, "damping");
    (void)finiteNumber(waveform, "phase");
    if (amplitude < 0 || frequency <= 0 || delay < 0 || damping < 0)
      throw std::invalid_argument(name + ".waveform sin parameters are invalid");
  } else {
    throw std::invalid_argument(name + ".waveform type must be pulse or sin");
  }
}

struct PinPart {
  std::string id;
  std::string sheet;
  std::string name;
  std::string type;
  double value;
  Json optional = Json::object();
  std::vector<electrical::Pin> pins;  // type U only
  std::set<std::string> noConnect;
  Json custom;
};

struct Node {
  std::string ref;
  std::string sheet;
  std::string kind;
  std::string label;
};

struct Wire {
  std::string id;
  std::string sheet;
  std::string from;
  std::string to;
};

struct Port {
  std::string id;
  std::string sheet;
  std::string ref;
  std::string name;
  std::string parent_ref;
};

}  // namespace

Json connectivity(const Json& design)
{
  if (!design.is_object()) throw std::invalid_argument("design must be an object");
  const Json empty = Json::array();
  const Json& sheets_json = design.contains("sheets") ? design.at("sheets") : empty;
  const Json& parts_json = design.contains("parts") ? design.at("parts") : empty;
  const Json& junctions_json = design.contains("junctions") ? design.at("junctions") : empty;
  const Json& wires_json = design.contains("wires") ? design.at("wires") : empty;
  if (!sheets_json.is_array() || !parts_json.is_array() || !junctions_json.is_array() ||
      !wires_json.is_array())
    throw std::invalid_argument("sheets, parts, junctions and wires must be arrays");
  if (sheets_json.size() > 256 || parts_json.size() > kMaxItems || junctions_json.size() > kMaxItems ||
      wires_json.size() > kMaxItems)
    throw std::invalid_argument("design exceeds supported item limits");

  std::set<std::string> part_ids;
  std::set<std::string> junction_ids;
  std::set<std::string> wire_ids;
  std::set<std::string> port_ids;
  std::map<std::string, std::string> sheet_parents;
  std::set<std::string> sheet_ids;
  for (const auto& sheet : sheets_json) {
    if (!sheet.is_object()) throw std::invalid_argument("each sheet must be an object");
    const auto id = requiredString(sheet, "id");
    if (!sheet_ids.insert(id).second) throw std::invalid_argument("duplicate sheet ID: " + id);
    const std::string parent = sheet.contains("parent") ? requiredString(sheet, "parent") : "";
    sheet_parents.emplace(id, parent);
    if (sheet.contains("ports") && !sheet.at("ports").is_array())
      throw std::invalid_argument("sheet ports must be an array");
  }
  if (sheet_ids.empty() && (!parts_json.empty() || !junctions_json.empty() || !wires_json.empty()))
    throw std::invalid_argument("non-empty design requires at least one sheet");

  for (const auto& [id, parent] : sheet_parents) {
    if (!parent.empty() && !sheet_ids.contains(parent))
      throw std::invalid_argument("unknown parent sheet: " + parent);
    std::set<std::string> visited;
    std::string current = id;
    while (!current.empty()) {
      if (!visited.insert(current).second)
        throw std::invalid_argument("sheet hierarchy contains a cycle");
      current = sheet_parents.at(current);
    }
  }

  std::vector<Node> nodes;
  std::map<std::string, std::size_t> node_index;
  const auto addNode = [&nodes, &node_index](Node node) {
    if (node_index.contains(node.ref)) throw std::invalid_argument("duplicate endpoint: " + node.ref);
    const std::size_t index = nodes.size();
    node_index.emplace(node.ref, index);
    nodes.push_back(std::move(node));
    return index;
  };

  electrical::checkLibrary(design);
  std::vector<PinPart> parts;
  std::set<std::string> part_names;
  std::map<std::string, std::string> pin_sheet;
  std::map<std::string, std::vector<std::string>> part_pins;
  for (const auto& item : parts_json) {
    if (!item.is_object()) throw std::invalid_argument("each part must be an object");
    for (const auto& [key, unused] : item.items()) {
      (void)unused;
      if (key != "id" && key != "sheet" && key != "name" && key != "type" && key != "value" &&
          key != "ac" && key != "phase" && key != "waveform" && key != "x" && key != "y" &&
          key != "component" && key != "noConnect" && key != "excludeFromSim")
        throw std::invalid_argument("unsupported part field: " + key);
    }
    PinPart part;
    part.id = requiredString(item, "id");
    if (!part_ids.insert(part.id).second) throw std::invalid_argument("duplicate part ID: " + part.id);
    part.sheet = requiredString(item, "sheet");
    if (!sheet_ids.contains(part.sheet))
      throw std::invalid_argument("part references unknown sheet: " + part.sheet);
    part.name = requiredString(item, "name");
    if (!componentToken(part.name)) throw std::invalid_argument("invalid component name: " + part.name);
    const std::string canonical_name = upperAscii(part.name);
    if (!part_names.insert(canonical_name).second)
      throw std::invalid_argument("duplicate part name: " + part.name);
    part.type = upperAscii(requiredString(item, "type"));
    if (part.type == "U") {
      for (const char *field : {"ac", "phase", "waveform"})
        if (item.contains(field))
          throw std::invalid_argument(part.name + " source fields are only valid on V and I parts");
      const auto library = item.at("component").get<std::string>();
      const auto& component = electrical::libraryEntry(design, library).at("component");
      part.value = 0;
      part.pins = electrical::componentPins(component);
      if (item.contains("noConnect")) part.noConnect = item.at("noConnect").get<std::set<std::string>>();
      for (const auto& pin : part.pins)
        if (pin.type == "no_connect") part.noConnect.insert(pin.number);
      part.custom = {
        {"id", part.id},
        {"name", part.name},
        {"component", library},
        {"value", item.value("value", component.at("value").get<std::string>())},
        {"excludeFromSim",
         item.value("excludeFromSim", component.at("symbol").at("excludeFromSim").get<bool>())}};
      for (const auto& pin : part.pins)
        addNode(
          {.ref = "pin:" + part.id + "." + pin.number, .sheet = part.sheet, .kind = "pin", .label = ""});
      parts.push_back(std::move(part));
      continue;
    }
    if (part.type != "R" && part.type != "L" && part.type != "C" && part.type != "V" && part.type != "I")
      throw std::invalid_argument(part.name + ".type must be R, L, C, V, I, or U");
    part.value = finiteNumber(item, "value");
    if ((part.type == "R" || part.type == "L" || part.type == "C") && part.value <= 0)
      throw std::invalid_argument(part.name + " value must be greater than zero");
    for (const char *field : {"ac", "phase", "waveform"}) {
      if (!item.contains(field)) continue;
      if (part.type != "V" && part.type != "I")
        throw std::invalid_argument(part.name + " source fields are only valid on V and I parts");
      if (std::string(field) == "waveform") {
        validateWaveform(item.at(field), part.name);
      } else {
        const double value = finiteNumber(item, field);
        if (std::string(field) == "ac" && value < 0)
          throw std::invalid_argument(part.name + ".ac must be non-negative");
      }
      part.optional[field] = item.at(field);
    }
    if (item.contains("phase") && !item.contains("ac"))
      throw std::invalid_argument(part.name + ".phase requires ac");
    const std::string pin1 = "pin:" + part.id + ".1";
    const std::string pin2 = "pin:" + part.id + ".2";
    addNode({.ref = pin1, .sheet = part.sheet, .kind = "pin", .label = ""});
    addNode({.ref = pin2, .sheet = part.sheet, .kind = "pin", .label = ""});
    pin_sheet.emplace(pin1, part.sheet);
    pin_sheet.emplace(pin2, part.sheet);
    part_pins.emplace(part.id, std::vector<std::string>{pin1, pin2});
    parts.push_back(std::move(part));
  }

  std::vector<Port> ports;
  std::map<std::string, std::string> port_ref_by_local;
  for (const auto& sheet : sheets_json) {
    const std::string sheet_id = requiredString(sheet, "id");
    const Json& sheet_ports = sheet.contains("ports") ? sheet.at("ports") : empty;
    if (sheet_ports.size() > 512 || ports.size() + sheet_ports.size() > kMaxItems)
      throw std::invalid_argument("design exceeds supported port count");
    std::set<std::string> local_ids;
    for (const auto& entry : sheet_ports) {
      if (!entry.is_object()) throw std::invalid_argument("each port must be an object");
      rejectUnknown(entry, {"id", "name", "parent_port"}, "port");
      Port port;
      port.id = requiredString(entry, "id");
      if (!port_ids.insert(port.id).second) throw std::invalid_argument("duplicate port ID: " + port.id);
      if (!local_ids.insert(port.id).second)
        throw std::invalid_argument("duplicate port ID in sheet: " + port.id);
      port.sheet = sheet_id;
      port.ref = "port:" + sheet_id + "." + port.id;
      port.name = requiredString(entry, "name");
      if (!netToken(port.name) || upperAscii(port.name) == "GND")
        throw std::invalid_argument("invalid or reserved port net name: " + port.name);
      if (entry.contains("parent_port")) {
        if (!entry.at("parent_port").is_string())
          throw std::invalid_argument("parent_port must be a string");
        port.parent_ref = entry.at("parent_port").get<std::string>();
        if (!token(port.parent_ref, true)) throw std::invalid_argument("invalid parent_port reference");
      }
      addNode({.ref = port.ref, .sheet = sheet_id, .kind = "port", .label = port.name});
      port_ref_by_local.emplace(sheet_id + "." + port.id, port.ref);
      ports.push_back(std::move(port));
    }
  }

  for (const auto& sheet : sheets_json) {
    const std::string sheet_id = requiredString(sheet, "id");
    const std::string& parent = sheet_parents.at(sheet_id);
    const Json& sheet_ports = sheet.contains("ports") ? sheet.at("ports") : empty;
    for (const auto& entry : sheet_ports) {
      if (!entry.contains("parent_port")) continue;
      if (parent.empty()) throw std::invalid_argument("root sheet port cannot have parent_port");
      const std::string parent_ref = entry.at("parent_port").get<std::string>();
      const auto dot = parent_ref.find('.');
      if (dot == std::string::npos || parent_ref.substr(0, dot) != parent)
        throw std::invalid_argument("parent_port must refer to a port on the direct parent sheet");
      const std::string& qualified = parent_ref;
      if (!port_ref_by_local.contains(qualified))
        throw std::invalid_argument("unknown parent_port: " + qualified);
    }
  }

  for (const auto& value : junctions_json) {
    if (!value.is_object()) throw std::invalid_argument("each junction must be an object");
    rejectUnknown(value, {"id", "sheet", "name", "x", "y"}, "junction");
    const std::string id = requiredString(value, "id");
    if (!junction_ids.insert(id).second) throw std::invalid_argument("duplicate junction ID: " + id);
    const std::string sheet = requiredString(value, "sheet");
    if (!sheet_ids.contains(sheet))
      throw std::invalid_argument("junction references unknown sheet: " + sheet);
    const std::string name = value.contains("name") ? requiredString(value, "name") : "";
    if (!name.empty() && (!netToken(name) || upperAscii(name) == "GND"))
      throw std::invalid_argument("invalid or reserved junction net name: " + name);
    const std::string ref = "junction:" + id;
    addNode({.ref = ref, .sheet = sheet, .kind = "junction", .label = name});
  }

  std::vector<Wire> wires;
  for (const auto& value : wires_json) {
    if (!value.is_object()) throw std::invalid_argument("each wire must be an object");
    rejectUnknown(value, {"id", "sheet", "from", "to"}, "wire");
    Wire wire;
    wire.id = requiredString(value, "id");
    if (!wire_ids.insert(wire.id).second) throw std::invalid_argument("duplicate wire ID: " + wire.id);
    wire.sheet = requiredString(value, "sheet");
    if (!sheet_ids.contains(wire.sheet))
      throw std::invalid_argument("wire references unknown sheet: " + wire.sheet);
    if (!value.contains("from") || !value.at("from").is_string() || !value.contains("to") ||
        !value.at("to").is_string())
      throw std::invalid_argument("wire requires string from and to endpoints");
    wire.from = value.at("from").get<std::string>();
    wire.to = value.at("to").get<std::string>();
    if (wire.from.size() > kMaxNames * 2 || wire.to.size() > kMaxNames * 2 || wire.from == wire.to)
      throw std::invalid_argument("wire endpoint is invalid or self-connected");
    for (const auto& endpoint : {wire.from, wire.to}) {
      const auto found = node_index.find(endpoint);
      if (found == node_index.end())
        throw std::invalid_argument("wire references unknown endpoint: " + endpoint);
      if (nodes[found->second].sheet != wire.sheet)
        throw std::invalid_argument("wire endpoint belongs to another sheet: " + endpoint);
    }
    wires.push_back(std::move(wire));
  }

  std::vector<std::size_t> parent(nodes.size());
  for (std::size_t i = 0; i < parent.size(); ++i) parent[i] = i;
  const auto root = [&parent](std::size_t index) {
    while (parent[index] != index) index = parent[index];
    return index;
  };
  const auto join = [&parent, &root](std::size_t a, std::size_t b) { parent[root(a)] = root(b); };
  for (const auto& wire : wires) join(node_index.at(wire.from), node_index.at(wire.to));
  for (const auto& port : ports) {
    if (port.parent_ref.empty()) continue;
    const auto parent_port = port_ref_by_local.find(port.parent_ref);
    if (parent_port == port_ref_by_local.end())
      throw std::invalid_argument("unknown parent_port: " + port.parent_ref);
    join(node_index.at(port.ref), node_index.at(parent_port->second));
  }

  std::map<std::size_t, std::vector<std::size_t>> groups;
  for (std::size_t i = 0; i < nodes.size(); ++i) groups[root(i)].push_back(i);
  std::vector<std::vector<std::size_t>> ordered_groups;
  ordered_groups.reserve(groups.size());
  for (auto& [unused, group] : groups) {
    (void)unused;
    std::ranges::sort(group, [&](std::size_t a, std::size_t b) { return nodes[a].ref < nodes[b].ref; });
    ordered_groups.push_back(std::move(group));
  }
  std::ranges::sort(ordered_groups, [&](const auto& a, const auto& b) {
    return nodes[a.front()].ref < nodes[b.front()].ref;
  });

  if (ordered_groups.size() > kMaxNets) throw std::invalid_argument("design exceeds 512 nets");
  Json violations = Json::array();
  std::map<std::string, std::size_t> label_owners;
  std::vector<std::set<std::string>> group_labels;
  for (std::size_t i = 0; i < ordered_groups.size(); ++i) {
    std::set<std::string> labels;
    for (const auto index : ordered_groups[i])
      if (!nodes[index].label.empty()) labels.insert(nodes[index].label);
    if (labels.size() > 1)
      violations.push_back(
        {{"type", "net_label_conflict"}, {"labels", labels}, {"nodes", ordered_groups[i].size()}});
    for (const auto& label : labels) {
      const auto [found, inserted] = label_owners.emplace(upperAscii(label), i);
      if (!inserted && found->second != i)
        violations.push_back({{"type", "duplicate_net_label"}, {"name", label}});
    }
    group_labels.push_back(std::move(labels));
  }

  std::set<std::string> reserved_labels;
  for (const auto& labels : group_labels)
    if (labels.size() == 1) reserved_labels.insert(upperAscii(*labels.begin()));
  std::set<std::string> used_net_names;
  std::set<std::string> open_pins;
  for (const auto& part : parts)
    for (const auto& number : part.noConnect) open_pins.insert("pin:" + part.id + "." + number);
  std::map<std::string, std::string> endpoint_net;
  Json nets = Json::array();
  for (std::size_t i = 0; i < ordered_groups.size(); ++i) {
    const bool has_unique_label =
      group_labels[i].size() == 1 && label_owners.at(upperAscii(*group_labels[i].begin())) == i;
    std::string name;
    std::string net_id;
    if (has_unique_label) {
      name = *group_labels[i].begin();
      net_id = "net:" + name;
    } else {
      const std::string& stable_endpoint = nodes[ordered_groups[i].front()].ref;
      net_id = "auto:" + stable_endpoint;
      name = "N_";
      for (const unsigned char c : stable_endpoint)
        name.push_back((std::isalnum(c) || c == '_') ? static_cast<char>(c) : '_');
      while (reserved_labels.contains(upperAscii(name)) || used_net_names.contains(upperAscii(name)))
        name.push_back('_');
    }
    used_net_names.insert(upperAscii(name));
    Json members = Json::array();
    for (const auto index : ordered_groups[i]) {
      endpoint_net.emplace(nodes[index].ref, name);
      members.push_back(
        {{"ref", nodes[index].ref}, {"kind", nodes[index].kind}, {"sheet", nodes[index].sheet}});
    }
    if (ordered_groups[i].size() == 1 && open_pins.contains(nodes[ordered_groups[i][0]].ref)) {
      // A pin with a no-connect flag stays open on purpose.
    } else if (ordered_groups[i].size() == 1 && nodes[ordered_groups[i][0]].kind == "pin")
      violations.push_back({{"type", "unconnected_pin"}, {"pin", nodes[ordered_groups[i][0]].ref}});
    else if (ordered_groups[i].size() == 1 && nodes[ordered_groups[i][0]].kind == "junction")
      violations.push_back(
        {{"type", "dangling_junction"}, {"junction", nodes[ordered_groups[i][0]].ref}});
    nets.push_back({{"id", net_id}, {"name", name}, {"aliases", group_labels[i]}, {"nodes", members}});
  }

  Json components = Json::array();
  Json custom = Json::array();
  std::map<std::string, std::pair<std::string, std::string>> drivers;  // net, then part and endpoint
  std::map<std::string, std::size_t> net_size;
  for (const auto& net : nets) net_size[net.at("name").get<std::string>()] = net.at("nodes").size();
  for (const auto& part : parts) {
    if (part.type == "U") {
      Json pins = Json::array();
      for (const auto& pin : part.pins) {
        const std::string ref = "pin:" + part.id + "." + pin.number;
        const auto& net = endpoint_net.at(ref);
        const bool open = part.noConnect.contains(pin.number);
        if (open && net_size.at(net) > 1)
          violations.push_back({{"type", "no_connect_wired"}, {"pin", ref}, {"net", net}});
        if (pin.type == "output" || pin.type == "power_out") {
          const auto [other, first] = drivers.emplace(net, std::pair{part.id, ref});
          if (!first && other->second.first != part.id)
            violations.push_back({{"type", "output_conflict"},
                                  {"net", net},
                                  {"pins", Json::array({other->second.second, ref})}});
        }
        pins.push_back({{"number", pin.number},
                        {"name", pin.name},
                        {"type", pin.type},
                        {"net", net},
                        {"noConnect", open}});
      }
      auto item = part.custom;
      item["pins"] = std::move(pins);
      custom.push_back(std::move(item));
      continue;
    }
    const auto& pins = part_pins.at(part.id);
    const std::string& a = endpoint_net.at(pins[0]);
    const std::string& b = endpoint_net.at(pins[1]);
    if (a == b) violations.push_back({{"type", "shorted_component"}, {"name", part.name}});
    Json component{{"name", part.name}, {"type", part.type}, {"value", part.value}, {"a", a}, {"b", b}};
    for (const auto& [key, value] : part.optional.items()) component[key] = value;
    components.push_back(std::move(component));
  }

  Json report{{"valid", violations.empty()},
              {"violations", violations},
              {"components", components},
              {"nets", nets},
              {"summary",
               {{"sheets", sheets_json.size()},
                {"parts", parts.size()},
                {"junctions", junctions_json.size()},
                {"wires", wires.size()},
                {"nets", nets.size()}}}};
  if (!custom.empty()) report["custom"] = std::move(custom);
  return report;
}

}  // namespace scadagent::eda
