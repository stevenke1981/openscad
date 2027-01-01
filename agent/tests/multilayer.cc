#include "multilayer/multilayer.h"

#include <cassert>
#include <cstdint>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {

void mustThrow(const auto& call)
{
  bool thrown = false;
  try {
    call();
  } catch (const std::invalid_argument&) {
    thrown = true;
  }
  assert(thrown);
}

bool hasType(const scadagent::Json& result, const char *type)
{
  for (const auto& violation : result.at("violations"))
    if (violation.at("type") == type) return true;
  return false;
}

}  // namespace

int main()
{
  using scadagent::Json;
  const Json board = {
    {"width", 40},
    {"height", 30},
    {"thickness", 1.6},
    {"clearance", 0.2},
    {"layers", 4},
    {"pads",
     Json::array(
       {{{"name", "A"}, {"net", "SIG"}, {"x", 5}, {"y", 5}, {"diameter", 1.4}, {"layer", 1}},
        {{"name", "B"}, {"net", "SIG"}, {"x", 15}, {"y", 5}, {"diameter", 1.4}, {"layer", 4}},
        {{"name", "GND1"}, {"net", "GND"}, {"x", 20}, {"y", 20}, {"diameter", 1.8}, {"drill", 0.8}}})},
    {"traces",
     Json::array({{{"net", "SIG"}, {"layer", 1}, {"width", 0.5}, {"points", {{5, 5}, {10, 10}}}},
                  {{"net", "SIG"}, {"layer", 4}, {"width", 0.5}, {"points", {{10, 10}, {15, 5}}}}})},
    {"vias",
     Json::array(
       {{{"net", "SIG"}, {"name", "VIA1"}, {"x", 10}, {"y", 10}, {"diameter", 1.4}, {"drill", 0.6}}})},
    {"planes", Json::array({{{"net", "GND"}, {"layer", 2}, {"clearance", 0.4}}})}};
  const Json result = scadagent::multilayer(board);
  assert(result.at("valid").get<bool>());
  assert(result.at("layers") == 4);
  assert(result.at("layer_info").size() == 4);
  assert(result.at("summary").at("vias") == 1);
  const std::string scad = result.at("scad").get<std::string>();
  assert(scad.contains("layers=4;"));
  assert(scad.contains("1.600000+(4)*explode_layers"));
  assert(scad.find("explode_layers=0") != std::string::npos);
  assert(scad.find("linear_extrude(height=copper_thickness) union()") != std::string::npos);
  assert(scad.find("square([board_width-2*0.400000,board_height-2*0.400000])") != std::string::npos);
  assert(scad.find("cylinder(h=abs((1.600000+4*explode_layers)-(-0.035000+1*explode_layers))") !=
         std::string::npos);

  auto tight = board;
  tight["planes"][0]["clearance"] = 0.15;
  assert(hasType(scadagent::multilayer(tight), "plane_clearance"));
  Json disconnected = board;
  disconnected["vias"] = Json::array();
  const Json disconnected_result = scadagent::multilayer(disconnected);
  assert(!disconnected_result.at("valid").get<bool>());
  assert(hasType(disconnected_result, "disconnected_net"));

  const Json bad_clearance = scadagent::multilayer(
    {{"width", 20},
     {"height", 20},
     {"layers", 2},
     {"pads", Json::array(
                {{{"name", "A"}, {"net", "A"}, {"x", 5}, {"y", 5}, {"diameter", 2}, {"layer", 1}},
                 {{"name", "B"}, {"net", "B"}, {"x", 6.5}, {"y", 5}, {"diameter", 2}, {"layer", 1}}})}});
  assert(hasType(bad_clearance, "clearance"));

  const Json split_plane = scadagent::multilayer(
    {{"width", 10},
     {"height", 10},
     {"layers", 2},
     {"traces",
      Json::array({{{"net", "OTHER"}, {"layer", 2}, {"width", 1}, {"points", {{1, 5}, {9, 5}}}}})},
     {"planes", Json::array({{{"net", "GND"}, {"layer", 2}, {"clearance", 0.2}}})}});
  assert(hasType(split_plane, "plane_split"));

  const Json safe_antipads = scadagent::multilayer(
    {{"width", 10},
     {"height", 10},
     {"layers", 2},
     {"vias",
      Json::array(
        {{{"name", "V1"}, {"net", "A"}, {"x", 3}, {"y", 5}, {"diameter", 0.8}, {"drill", 0.3}},
         {{"name", "V2"}, {"net", "B"}, {"x", 4.1}, {"y", 5}, {"diameter", 0.8}, {"drill", 0.3}}})},
     {"planes", Json::array({{{"net", "GND"}, {"layer", 2}, {"clearance", 0.2}}})}});
  assert(safe_antipads.at("valid").get<bool>());

  const Json closed_antipads = scadagent::multilayer(
    {{"width", 10},
     {"height", 10},
     {"layers", 2},
     {"vias",
      Json::array(
        {{{"name", "V1"}, {"net", "A"}, {"x", 4}, {"y", 5}, {"diameter", 0.8}, {"drill", 0.3}},
         {{"name", "V2"}, {"net", "B"}, {"x", 5.1}, {"y", 5}, {"diameter", 0.8}, {"drill", 0.3}},
         {{"name", "V3"}, {"net", "C"}, {"x", 4.55}, {"y", 5.95}, {"diameter", 0.8}, {"drill", 0.3}}})},
     {"planes", Json::array({{{"net", "GND"}, {"layer", 2}, {"clearance", 0.2}}})}});
  assert(hasType(closed_antipads, "plane_split"));

  // Closer together, the three antipads also cover the middle, so no copper is cut off.
  const Json covered_antipads = scadagent::multilayer(
    {{"width", 10},
     {"height", 10},
     {"layers", 2},
     {"vias",
      Json::array(
        {{{"name", "V1"}, {"net", "A"}, {"x", 4}, {"y", 5}, {"diameter", 0.8}, {"drill", 0.3}},
         {{"name", "V2"}, {"net", "B"}, {"x", 5}, {"y", 5}, {"diameter", 0.8}, {"drill", 0.3}},
         {{"name", "V3"}, {"net", "C"}, {"x", 4.5}, {"y", 5.87}, {"diameter", 0.8}, {"drill", 0.3}}})},
     {"planes", Json::array({{{"net", "GND"}, {"layer", 2}, {"clearance", 0.2}}})}});
  assert(!hasType(covered_antipads, "plane_split"));

  mustThrow([] { (void)scadagent::multilayer({{"width", 10}, {"height", 10}, {"layers", 3}}); });
  {
    Json board{{"width", 1000}, {"height", 20}, {"layers", 8}, {"pads", Json::array()}};
    for (int i = 0; i < 129; ++i)
      board["pads"].push_back({{"name", "OLD" + std::to_string(i)},
                               {"net", "N"},
                               {"x", i * 4 + 2},
                               {"y", 10},
                               {"diameter", 0.5},
                               {"drill", 0.2}});
    const Json result = scadagent::multilayer(board);
    assert(!result.at("violations").empty());
  }
  mustThrow([] {
    (void)scadagent::multilayer({{"width", 10},
                                 {"height", 10},
                                 {"layers", 2},
                                 {"traces", Json::array({{{"net", "N"},
                                                          {"layer", std::uint64_t{1} << 40u},
                                                          {"width", 0.5},
                                                          {"points", {{1, 1}, {2, 2}}}}})}});
  });
  mustThrow([] {
    (void)scadagent::multilayer(
      {{"width", 10},
       {"height", 10},
       {"layers", 2},
       {"vias",
        Json::array(
          {{{"name", "P1"}, {"net", "A"}, {"x", 4}, {"y", 4}, {"diameter", 1.2}, {"drill", 0.6}}})},
       {"pads",
        Json::array(
          {{{"name", "P1"}, {"net", "A"}, {"x", 7}, {"y", 7}, {"diameter", 1.2}, {"drill", 0.6}}})}});
  });

  mustThrow([] {
    Json board{{"width", 4100}, {"height", 20}, {"layers", 8}, {"pads", Json::array()}};
    for (int i = 0; i < 1025; ++i)
      board["pads"].push_back({{"name", "P" + std::to_string(i)},
                               {"net", "N"},
                               {"x", i * 4 + 2},
                               {"y", 10},
                               {"diameter", 0.5},
                               {"drill", 0.2}});
    (void)scadagent::multilayer(board);
  });
  mustThrow([] {
    (void)scadagent::multilayer(
      {{"width", 20}, {"height", 20}, {"layers", 2}, {"placements", Json::array()}});
  });
}
