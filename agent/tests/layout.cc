#include "../agent.h"
#include "../eda/layout.h"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

template <typename Function>
void mustThrow(Function&& function, const std::string& message)
{
  try {
    function();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error(message);
}

scadagent::Json design()
{
  using scadagent::Json;
  return Json{
    {"board",
     {{"width", 60},
      {"height", 40},
      {"layers", 4},
      {"clearance", 0.3},
      {"rules", {{"minTrace", 0.15}}},
      {"placements",
       Json::array({{{"id", "pl-v1"},
                     {"part", "p-v1"},
                     {"footprint", "HEADER_2"},
                     {"x", 8},
                     {"y", 10},
                     {"rotation", 0}},
                    {{"id", "pl-r1"}, {"part", "p-r1"}, {"footprint", "AXIAL_10"}, {"x", 25}, {"y", 10}},
                    {{"id", "pl-m1"}, {"part", "p-m1"}, {"footprint", "TO_92"}, {"x", 45}, {"y", 15}}})},
      {"traces", Json::array({{{"id", "trace-vin"},
                               {"net", "vin"},
                               {"width", 0.5},
                               {"layer", 1},
                               {"points", {{6.73, 10}, {20, 10}}}}})},
      {"vias", Json::array({{{"id", "via-vin"},
                             {"net", "vin"},
                             {"x", 12},
                             {"y", 15},
                             {"diameter", 0.8},
                             {"drill", 0.3}}})},
      {"planes",
       Json::array({{{"id", "plane-ground"}, {"net", "0"}, {"layer", 2}, {"clearance", 0.4}}})}}},
    {"parts",
     Json::array(
       {{{"id", "p-v1"}, {"name", "V1"}, {"sheet", "main"}, {"type", "V"}, {"value", 5}},
        {{"id", "p-r1"}, {"name", "R1"}, {"sheet", "main"}, {"type", "R"}, {"value", 1000}},
        {{"id", "p-m1"}, {"name", "M1"}, {"sheet", "main"}, {"type", "M"}, {"value", "NMOS"}}})},
    {"netClasses", Json::array({{{"id", "power"}, {"nets", {"vin"}}, {"minWidth", 0.6}}})}};
}

scadagent::Json components()
{
  using scadagent::Json;
  return Json::array({{{"name", "V1"}, {"type", "V"}, {"a", "vin"}, {"b", "0"}, {"value", 5}},
                      {{"name", "R1"}, {"type", "R"}, {"a", "vin"}, {"b", "out"}, {"value", 1000}},
                      {{"name", "M1"},
                       {"type", "M"},
                       {"d", "out"},
                       {"g", "gate"},
                       {"s", "0"},
                       {"bulk", "0"},
                       {"model", "NMOS"},
                       {"pinMap", {1, 2, 3, 3}},
                       {"modelCard", ".model NMOS NMOS(Level=1 Vto=1 Kp=1m)"}}});
}

std::filesystem::path examplesDirectory()
{
  auto current = std::filesystem::current_path();
  while (true) {
    if (std::filesystem::exists(current / "agent" / "examples" / "assembly.json"))
      return current / "agent" / "examples";
    if (std::filesystem::exists(current / "examples" / "assembly.json")) return current / "examples";
    const auto parent = current.parent_path();
    if (parent == current) break;
    current = parent;
  }
  throw std::runtime_error("Cannot locate agent/examples test fixtures");
}

scadagent::Json loadExample(const std::string& name)
{
  std::ifstream input(examplesDirectory() / name, std::ios::binary);
  if (!input) throw std::runtime_error("Cannot open example fixture: " + name);
  return scadagent::Json::parse(input);
}

scadagent::Json adaptLegacyAssembly(const scadagent::Json& old)
{
  using scadagent::Json;
  Json design{{"board", old}, {"parts", Json::array()}};
  auto& board = design["board"];
  Json placements = Json::array();
  for (const auto& oldPlacement : old.at("placements")) {
    const auto reference = oldPlacement.at("name").get<std::string>();
    const auto found = std::find_if(old.at("components").begin(), old.at("components").end(),
                                    [&](const Json& c) { return c.at("name") == reference; });
    if (found == old.at("components").end()) throw std::runtime_error("Fixture part lacks component");
    const std::string partId = "part_" + reference;
    Json part{{"id", partId}, {"name", reference}, {"sheet", "main"}, {"type", found->at("type")}};
    if (found->contains("value")) part["value"] = found->at("value");
    else part["value"] = found->at("model");
    design["parts"].push_back(std::move(part));
    placements.push_back({{"id", "placement_" + reference},
                          {"part", partId},
                          {"footprint", oldPlacement.at("footprint")},
                          {"x", oldPlacement.at("x")},
                          {"y", oldPlacement.at("y")},
                          {"rotation", oldPlacement.value("rotation", Json(0))}});
  }
  board["placements"] = std::move(placements);
  for (const auto *field : {"traces", "vias", "planes"}) {
    if (!board.contains(field)) continue;
    std::size_t index = 0;
    for (auto& item : board[field]) {
      if (!item.contains("id")) item["id"] = std::string(field) + "_" + std::to_string(index);
      ++index;
    }
  }
  return design;
}

scadagent::Json adaptCircuit(const scadagent::Json& circuit)
{
  using scadagent::Json;
  Json result{{"board", {{"width", 80}, {"height", 50}, {"placements", Json::array()}}},
              {"parts", Json::array()}};
  const std::vector<std::string> footprints{"HEADER_2", "AXIAL_10", "AXIAL_10", "DIP_8"};
  const std::vector<std::pair<double, double>> positions{{10, 25}, {35, 10}, {35, 40}, {65, 25}};
  std::size_t physicalIndex = 0;
  for (const auto& component : circuit.at("components")) {
    const auto name = component.at("name").get<std::string>();
    const auto partId = "part_" + name;
    Json part{{"id", partId}, {"name", name}, {"sheet", "main"}, {"type", component.at("type")}};
    part["value"] = component.contains("value") ? component.at("value") : component.at("model");
    result["parts"].push_back(std::move(part));
    Json placement{{"id", "placement_" + name},
                   {"part", partId},
                   {"footprint", footprints.at(physicalIndex)},
                   {"x", positions.at(physicalIndex).first},
                   {"y", positions.at(physicalIndex).second}};
    if (component.contains("pinMap")) placement["rotation"] = 0;
    result["board"]["placements"].push_back(std::move(placement));
    ++physicalIndex;
  }
  return result;
}

}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::layout;

  const Json input = design();
  const Json circuit = components();
  const Json result = layout(input, circuit);
  assert(result.at("valid") == false);
  assert(result.at("violations").size() == 1);
  assert(result.at("violations")[0].at("type") == "net_class_min_width");
  assert(result.at("violations")[0].at("id") == "trace-vin");
  const Json& assembly = result.at("assembly");
  assert(assembly.at("components") == circuit);
  assert(assembly.at("placements").size() == 3);
  assert(assembly.at("placements")[0].at("name") == "V1");
  assert(assembly.at("placements")[0].at("nets") == Json::array({"vin", "0"}));
  assert(assembly.at("placements")[2].at("nets") == Json::array({"out", "gate", "0"}));
  assert(assembly.at("placements")[2].at("value") == "NMOS");
  assert(!assembly.at("placements")[0].contains("id"));
  assert(assembly.at("traces")[0].at("id") == "trace-vin");
  assert(assembly.at("traces")[0].at("name") == "trace-vin");
  assert(assembly.at("vias")[0].at("id") == "via-vin");
  assert(assembly.at("planes")[0].at("id") == "plane-ground");
  assert(assembly.at("layers") == 4 && assembly.at("rules").at("minTrace") == 0.15);

  auto bad = input;
  bad["board"]["placements"][0]["nets"] = Json::array({"wrong", "0"});
  mustThrow([&] { (void)layout(bad, circuit); }, "reject placement net injection");
  for (const auto *field : {"name", "value"}) {
    bad = input;
    bad["board"]["placements"][0][field] = "untrusted";
    mustThrow([&] { (void)layout(bad, circuit); }, "reject legacy placement field");
  }
  bad = input;
  bad["board"]["placements"][0]["part"] = "unknown";
  mustThrow([&] { (void)layout(bad, circuit); }, "reject missing part reference");
  bad = input;
  bad["parts"][0]["type"] = "R";
  mustThrow([&] { (void)layout(bad, circuit); }, "reject part/component type drift");
  bad = input;
  bad["parts"][1]["value"] = 2000;
  mustThrow([&] { (void)layout(bad, circuit); }, "reject numeric value drift");
  bad = input;
  bad["board"]["traces"][0]["id"] = "duplicate";
  bad["board"]["vias"][0]["id"] = "duplicate";
  // IDs are unique within each design entity collection, not across unlike collections.
  assert(layout(bad, circuit).at("assembly").at("vias")[0].at("id") == "duplicate");
  bad = input;
  bad["netClasses"][0].erase("nets");
  mustThrow([&] { (void)layout(bad, circuit); }, "reject incomplete net class");

  const Json legacyAssembly = loadExample("assembly.json");
  const Json adaptedAssembly = adaptLegacyAssembly(legacyAssembly);
  const Json assemblyResult = layout(adaptedAssembly, legacyAssembly.at("components"));
  assert(assemblyResult.at("valid") == true);
  assert(assemblyResult.at("assembly").at("placements").size() ==
         legacyAssembly.at("placements").size());

  const Json amplifier = loadExample("amplifier.json");
  const Json adaptedAmplifier = adaptCircuit(amplifier);
  Json amplifierComponents = amplifier.at("components");
  amplifierComponents[3]["pinMap"] = Json::array({1, 2, 3});
  const Json amplifierResult = layout(adaptedAmplifier, amplifierComponents);
  assert(amplifierResult.at("valid") == true);
  assert(amplifierResult.at("assembly").at("placements")[3].at("nets").size() == 8);
  assert(amplifierResult.at("assembly").at("placements")[3].at("nets")[3] == "NC_U1_4");
  return 0;
}
