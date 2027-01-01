#include "agent.h"
#include "footprints/footprints.h"

#include <cassert>
#include <stdexcept>
#include <string>

namespace {

void mustThrow(const auto& function)
{
  bool thrown = false;
  try {
    function();
  } catch (const std::invalid_argument&) {
    thrown = true;
  }
  assert(thrown);
}

}  // namespace

int main()
{
  using scadagent::Json;
  const Json all = scadagent::footprints(Json::object());
  assert(all.at("footprints").size() == 6);
  const Json axial = scadagent::footprints({{"id", "AXIAL_10"}});
  assert(axial.at("footprints").size() == 1);
  assert(axial.at("footprints")[0].at("pins")[0].at("x") == -5);
  const Json header = scadagent::footprints({{"id", "HEADER_2"}}).at("footprints")[0];
  assert(header.at("body").at("width") == 5.08);
  assert(header.at("pins")[0].at("x") == -1.27 && header.at("pins")[1].at("x") == 1.27);
  assert(header.at("pad_diameter") == 2.0);
  const Json transistor = scadagent::footprints({{"id", "TO_92"}}).at("footprints")[0];
  assert(transistor.at("pad_diameter") == 1.0);
  assert(transistor.at("drill") == 0.7);
  assert(transistor.at("pins")[0].at("x") == -1.27 && transistor.at("pins")[2].at("x") == 1.27);

  const Json original = {
    {"width", 50},
    {"height", 30},
    {"thickness", 1.6},
    {"clearance", 0.2},
    {"components",
     Json::array({{{"name", "R1"}, {"type", "R"}, {"a", "vin"}, {"b", "mid"}, {"value", 1000}}})},
    {"traces", Json::array({{{"net", "GND"}, {"width", 0.5}, {"points", {{45, 20}, {48, 20}}}}})},
    {"pads", Json::array({{{"name", "J1"}, {"net", "GND"}, {"x", 48}, {"y", 22}, {"diameter", 1.5}}})},
    {"placements", Json::array({{{"name", "R2"},
                                 {"footprint", "AXIAL_10"},
                                 {"x", 8},
                                 {"y", 10},
                                 {"rotation", 90},
                                 {"nets", {"VIN", "MID"}},
                                 {"value", "1k"}},
                                {{"name", "C1"},
                                 {"footprint", "CHIP_0805"},
                                 {"x", 20},
                                 {"y", 10},
                                 {"rotation", 90},
                                 {"nets", {"MID", "GND"}},
                                 {"value", "100nF"}},
                                {{"name", "U1"},
                                 {"footprint", "DIP_8"},
                                 {"x", 35},
                                 {"y", 15},
                                 {"nets", {"1", "2", "3", "4", "5", "6", "7", "8"}},
                                 {"value", "IC"}}})}};
  const Json result = scadagent::place(original);
  assert(result.at("valid").get<bool>());
  assert(!result.at("board").contains("placements"));
  assert(result.at("board").at("pads").size() == 13);
  assert(result.at("board").at("pads")[1].at("name") == "R2.1");
  assert(result.at("board").at("pads")[1].at("x") == 8);
  assert(result.at("board").at("pads")[1].at("y") == 5);
  assert(result.at("board").at("pads")[1].at("drill") == 0.8);
  assert(result.at("board").at("pads")[3].at("x") == 20);
  assert(result.at("board").at("pads")[3].at("y") == 9);
  assert(result.at("board").at("components") == original.at("components"));
  assert(result.at("board").at("traces") == original.at("traces"));
  assert(result.at("bom").size() == 3);
  assert(result.at("bom")[0].at("name") == "R2");
  assert(result.at("bodies").get<std::string>().find("color([0.82,0.68,0.28])") != std::string::npos);
  assert(result.at("bodies").get<std::string>().find("color([0.78,0.80,0.82])") != std::string::npos);
  assert(result.at("bodies").get<std::string>().find("cylinder(h=2.900000,d=0.45,center=true)") !=
         std::string::npos);

  const Json collisions = scadagent::place(
    {{"width", 20},
     {"height", 12},
     {"placements",
      Json::array(
        {{{"name", "R1"}, {"footprint", "AXIAL_10"}, {"x", 7}, {"y", 6}, {"nets", {"A", "B"}}},
         {{"name", "R2"}, {"footprint", "AXIAL_10"}, {"x", 10}, {"y", 6}, {"nets", {"C", "D"}}}})}});
  assert(!collisions.at("valid").get<bool>());
  bool found_collision = false;
  for (const auto& violation : collisions.at("violations"))
    found_collision |= violation.at("type") == "body_collision";
  assert(found_collision);

  const Json outside = scadagent::place(
    {{"width", 12},
     {"height", 12},
     {"placements",
      Json::array(
        {{{"name", "R1"}, {"footprint", "AXIAL_10"}, {"x", 2}, {"y", 6}, {"nets", {"A", "B"}}}})}});
  assert(!outside.at("valid").get<bool>());
  assert(outside.at("violations")[0].at("type") == "body_out_of_bounds");

  mustThrow([] { (void)scadagent::footprints({{"id", "UNKNOWN"}}); });
  mustThrow([] {
    (void)scadagent::place({{"width", 20},
                            {"height", 20},
                            {"placements", Json::array({{{"name", "R1"},
                                                         {"footprint", "AXIAL_10"},
                                                         {"x", 10},
                                                         {"y", 10},
                                                         {"rotation", 360},
                                                         {"nets", {"A", "B"}}}})}});
  });
  mustThrow([] {
    (void)scadagent::place(
      {{"width", 20},
       {"height", 20},
       {"placements",
        Json::array(
          {{{"name", "R1"}, {"footprint", "DIP_8"}, {"x", 10}, {"y", 10}, {"nets", {"A", "B"}}}})}});
  });
  mustThrow([] {
    (void)scadagent::place(
      {{"width", 20},
       {"height", 20},
       {"placements",
        Json::array(
          {{{"name", "R1"}, {"footprint", "AXIAL_10"}, {"x", 10}, {"y", 10}, {"nets", {"A", "B"}}},
           {{"name", "R1"}, {"footprint", "AXIAL_10"}, {"x", 10}, {"y", 12}, {"nets", {"C", "D"}}}})}});
  });
}
