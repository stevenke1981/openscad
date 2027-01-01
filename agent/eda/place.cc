#include "eda/place.h"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include "agent.h"
#include "electrical/library.h"

namespace scadagent::eda {
namespace {

// Fields of a library entry beside its component document. The library checks their values.
constexpr std::array<const char *, 3> entryFields{"height", "model", "mesh"};

void require(bool ok, const std::string& what)
{
  if (!ok) throw std::invalid_argument(what);
}

// IDs allow letters, digits, _ and - up to 64 characters.
std::string token(const std::string& text)
{
  std::string result;
  for (const char c : text) {
    const bool plain =
      (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == '-';
    if (result.size() < 48) result += plain ? c : '_';
  }
  return result.empty() ? "item" : result;
}

const Json *find(const Json& design, const char *collection, const std::string& id)
{
  if (!design.contains(collection)) return nullptr;
  for (const auto& item : design.at(collection))
    if (item.at("id") == id) return &item;
  return nullptr;
}

// Finds or creates something on `sheet` that a wire can attach to.
class Nets
{
public:
  Nets(const Json& design, const Json& report, std::string sheet)
    : design_(design), report_(report), sheet_(std::move(sheet))
  {
  }

  std::string endpoint(const std::string& net, Json& changes)
  {
    if (const auto known = endpoints_.find(net); known != endpoints_.end()) return known->second;
    auto result = existing(net);
    if (!result) {
      for (const auto& item : report_.at("nets"))
        require(item.at("name") != net, "Net " + net + " has no point on sheet " + sheet_ +
                                          ". Add a port, or place the part on the sheet of the net");
      std::string id = "net_" + token(net);
      for (int i = 2; find(design_, "junctions", id) || !created_.insert(id).second; ++i)
        id = "net_" + token(net) + "_" + std::to_string(i);
      changes.push_back({{"collection", "junctions"},
                         {"id", id},
                         {"after", {{"id", id}, {"sheet", sheet_}, {"name", net}}}});
      result = "junction:" + id;
    }
    return endpoints_[net] = *result;
  }

private:
  std::optional<std::string> existing(const std::string& net) const
  {
    std::optional<std::string> pin;
    for (const auto& item : report_.at("nets")) {
      if (item.at("name") != net) continue;
      for (const auto& node : item.at("nodes")) {
        if (node.at("sheet") != sheet_) continue;
        auto ref = node.at("ref").get<std::string>();
        if (node.at("kind") != "pin") return ref;
        if (!pin) pin = std::move(ref);
      }
    }
    return pin;
  }

  const Json& design_;
  const Json& report_;
  std::string sheet_;
  std::map<std::string, std::string> endpoints_;
  std::set<std::string> created_;
};
}  // namespace

std::set<std::string> placeFields()
{
  return {"action", "project", "expectedRevision", "component", "library", "id", "height", "model",
          "mesh",   "part",    "connect",          "placement"};
}

Json placeChanges(const Json& design, const Json& report, const Json& request)
{
  require(request.contains("component") != request.contains("library"),
          "Give either component, a document, or library, the id of an entry in the project");
  Json changes = Json::array();
  std::string library;
  Json entry;
  if (request.contains("library")) {
    library = request.at("library").get<std::string>();
    require(std::ranges::none_of(entryFields, [&](const char *key) { return request.contains(key); }) &&
              !request.contains("id"),
            "id, height, model and mesh belong to a new component document");
    entry = electrical::libraryEntry(design, library);
  } else {
    const auto& component = request.at("component");
    require(component.is_object() && component.contains("name") && component.at("name").is_string(),
            "component must be a component document");
    library = request.contains("id") ? request.at("id").get<std::string>()
                                     : token(component.at("name").get<std::string>());
    entry = {{"id", library}, {"component", component}};
    for (const auto *key : entryFields)
      if (request.contains(key)) entry[key] = request.at(key);
    const auto *known = find(design, "library", library);
    if (known) {
      const auto same = [&](const char *key) {
        return !request.contains(key) || known->value(key, Json()) == request.at(key);
      };
      require(known->at("component") == component && std::ranges::all_of(entryFields, same),
              "Library id " + library + " already holds another component. Choose a different id");
      entry = *known;
    } else changes.push_back({{"collection", "library"}, {"id", library}, {"after", entry}});
  }

  require(request.contains("part") && request.at("part").is_object(), "place needs a part object");
  auto part = request.at("part");
  for (const auto *key : {"id", "sheet", "name"})
    require(part.contains(key) && part.at(key).is_string(), std::string("part needs text ") + key);
  const auto partId = part.at("id").get<std::string>(), name = part.at("name").get<std::string>();
  require(!find(design, "parts", partId), "Part id already exists: " + partId);
  require(!part.contains("component"), "The part takes its component from this request");
  if (!part.contains("type")) part["type"] = "U";
  part["component"] = library;
  changes.push_back({{"collection", "parts"}, {"id", partId}, {"after", part}});

  // The full document check runs with the resulting design. Here only the pins are needed.
  auto trial = design;
  if (!find(design, "library", library)) trial["library"].push_back(entry);
  trial["parts"] = Json::array({part});
  electrical::checkLibrary(trial);
  const auto pins = electrical::componentPins(entry.at("component"));

  if (request.contains("connect")) {
    const auto& connect = request.at("connect");
    require(connect.is_object(), "connect must map pin numbers to net names");
    Nets nets(design, report, part.at("sheet").get<std::string>());
    std::set<std::string> wires;
    for (const auto& [number, net] : connect.items()) {
      require(std::ranges::any_of(pins, [&](const auto& pin) { return pin.number == number; }),
              std::format("{} has no pin {}", name, number));
      require(net.is_string() && !net.get_ref<const std::string&>().empty(),
              "connect needs a net name for pin " + number);
      const auto target = nets.endpoint(net.get<std::string>(), changes);
      const std::string base = std::format("w_{:.32}_{:.20}", token(partId), token(number));
      std::string id = base;
      for (int i = 2; find(design, "wires", id) || !wires.insert(id).second; ++i)
        id = std::format("{}_{}", base, i);
      Json wire{{"id", id}, {"sheet", part.at("sheet")}, {"to", target}};
      wire["from"] = std::format("pin:{}.{}", partId, number);
      changes.push_back({{"collection", "wires"}, {"id", id}, {"after", std::move(wire)}});
    }
  }

  if (request.contains("placement")) {
    require(design.contains("board"), "The project has no board for a placement");
    auto placement = request.at("placement");
    require(placement.is_object(), "placement must be an object");
    require(!placement.contains("part") && !placement.contains("footprint"),
            "The placement takes part and footprint from this request");
    if (!placement.contains("id")) placement["id"] = "place_" + token(partId);
    const auto id = placement.at("id").get<std::string>();
    require(!find(design.at("board"), "placements", id), "Placement id already exists: " + id);
    placement["part"] = partId;
    changes.push_back({{"collection", "placements"}, {"id", id}, {"after", std::move(placement)}});
  }
  return changes;
}

}  // namespace scadagent::eda
