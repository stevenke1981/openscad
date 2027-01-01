// Board checks and SCAD model with the expanded-board contract: pads with shapes, plated slots,
// unplated slots and unplated holes with a copper ring.
#include "agent.h"
#include "multilayer/multilayer.h"
#include "rules/rules.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace {
using scadagent::Json;

bool near(double a, double b)
{
  return std::abs(a - b) < 1e-9;
}

template <typename Call>
std::string failure(Call call)
{
  try {
    call();
  } catch (const std::invalid_argument& error) {
    return error.what();
  }
  return {};
}

std::size_t count(const Json& result, std::string_view type)
{
  return static_cast<std::size_t>(std::ranges::count_if(result.at("violations"), [&](const Json& item) {
    return item.at("type").get_ref<const std::string&>() == type;
  }));
}

Json first(const Json& result, std::string_view type)
{
  const auto& list = result.at("violations");
  const auto found = std::ranges::find_if(
    list, [&](const Json& item) { return item.at("type").get_ref<const std::string&>() == type; });
  return found == list.end() ? Json() : *found;
}

bool reason(const Json& result, std::string_view text)
{
  return std::ranges::any_of(result.at("violations"), [&](const Json& item) {
    return item.contains("reason") && item.at("reason").get_ref<const std::string&>() == text;
  });
}

Json rectangle(double left, double bottom, double right, double top)
{
  return {{"points", {{left, bottom}, {right, bottom}, {right, top}, {left, top}}}, {"radius", 0}};
}

// A pad of general copper, shapes relative to its position.
Json shaped(const char *name, const char *net, double x, double y, const Json& shapes)
{
  double reach = 0;
  for (const auto& shape : shapes)
    for (const auto& p : shape.at("points"))
      reach = std::max(
        reach, std::hypot(p[0].get<double>(), p[1].get<double>()) + shape.at("radius").get<double>());
  return {{"name", name},
          {"net", net},
          {"x", x},
          {"y", y},
          {"diameter", 2 * reach},
          {"outline", {{"shapes", shapes}}}};
}

Json circle(const char *name, const char *net, double x, double y, double diameter)
{
  return {{"name", name}, {"net", net}, {"x", x}, {"y", y}, {"diameter", diameter}};
}

Json trace(const char *net, double width, const Json& points)
{
  return {{"net", net}, {"width", width}, {"points", points}};
}

// A U open to the top: 6 mm wide, 5 mm high, arms and base 1 mm. The position is in the base.
Json horseshoe(const char *name, const char *net, double x, double y)
{
  return shaped(
    name, net, x, y,
    Json::array({rectangle(-3, -0.5, 3, 0.5), rectangle(-3, 0, -2, 4.5), rectangle(2, 0, 3, 4.5)}));
}

Json single(const Json& pads, const Json& traces = Json::array())
{
  return {{"width", 30}, {"height", 20}, {"pads", pads}, {"traces", traces}};
}

Json stacked(const Json& pads, const Json& planes = Json::array(), const Json& traces = Json::array(),
             const Json& vias = Json::array())
{
  return {{"width", 30},      {"height", 20},     {"layers", 4}, {"pads", pads},
          {"planes", planes}, {"traces", traces}, {"vias", vias}};
}

Json plane(const char *net, int layer)
{
  return {{"net", net}, {"layer", layer}};
}

void checkConcave()
{
  // The trace runs down into the notch of the U, 1.7 mm from both arms and from the base.
  const auto notch = [](double x, double bottom) {
    return single(Json::array({horseshoe("U1.1", "a", 10, 5), circle("U1.2", "b", x, 15, 1)}),
                  Json::array({trace("b", 0.6, {{x, 15}, {x, bottom}})}));
  };
  for (const int layers : {1, 2}) {
    auto board = notch(10, 7.5);
    if (layers > 1) board["layers"] = layers;
    assert(scadagent::pcb(board).at("valid") == true);
  }
  // 0.1 mm from the right arm. Three shapes, one violation with the smallest gap.
  auto close = notch(11.6, 7);
  auto result = scadagent::pcb(close);
  assert(count(result, "clearance") == 1 && near(first(result, "clearance").at("actual"), 0.1));
  assert(first(result, "clearance").at("a") == "U1.1");
  close["layers"] = 2;
  result = scadagent::pcb(close);
  assert(count(result, "clearance") == 1 && near(first(result, "clearance").at("actual"), 0.1));
  // Across an arm: a short.
  result = scadagent::pcb(notch(12.5, 7.5));
  assert(first(result, "clearance").at("actual").get<double>() <= 0);

  // Items on two arms are connected by the pad, an item in the notch is not.
  const auto arms = single(Json::array(
    {horseshoe("U1.1", "a", 10, 5), circle("R1", "a", 7.5, 9.5, 1), circle("R2", "a", 12.5, 9.5, 1)}));
  assert(count(scadagent::pcb(arms), "disconnected_net") == 0);
  auto inside = arms;
  inside["pads"].push_back(circle("R3", "a", 10, 8, 1));
  assert(count(scadagent::pcb(inside), "disconnected_net") == 1);
  inside["layers"] = 2;
  assert(count(scadagent::pcb(inside), "disconnected_net") == 1);

  const auto scad = scadagent::pcb(arms).at("scad").get<std::string>();
  assert(scad.contains("translate([10.000000,5.000000]) union(){polygon("));
}

void checkEdge()
{
  // Copper from 1.5 to 7 mm, the position at 2 mm. Twice the larger reach would leave the board.
  const auto board =
    single(Json::array({shaped("J1.1", "a", 2, 10, Json::array({rectangle(-0.5, -0.5, 5, 0.5)}))}));
  const auto result = scadagent::pcb(board);
  assert(result.at("valid") == true && scadagent::designRules(board).at("valid") == true);
  auto strict = board;
  strict["rules"] = {{"minEdge", 2}};
  const auto report = scadagent::designRules(strict);
  assert(count(report, "minEdge") == 1 && near(first(report, "minEdge").at("actual"), 1.5));
  auto out = board;
  out["pads"][0]["x"] = 25.5;
  assert(count(scadagent::pcb(out), "out_of_bounds") == 1);
}

Json slotted(const char *name, const char *net, double x, double y)
{
  return {
    {"name", name},  {"net", net},
    {"x", x},        {"y", y},
    {"diameter", 3}, {"outline", {{"width", 3}, {"height", 1.6}, {"corner", 0.8}, {"rotation", 0}}},
    {"drill", 0.8},  {"oblong", {{"length", 2}, {"rotation", 0}}}};
}

void checkSlots()
{
  auto board = single(Json::array({slotted("J1.1", "a", 10, 10)}));
  assert(scadagent::pcb(board).at("valid") == true);
  board["rules"] = {{"minAnnular", 0.5}, {"minDrill", 1}};
  auto report = scadagent::designRules(board);
  // The slot ends lie 0.8 mm inside the oval, the width is 0.8.
  assert(near(first(report, "minAnnular").at("actual"), 0.4));
  assert(near(first(report, "minDrill").at("actual"), 0.8));

  // Across the oval the ends of a short slot come nearer to the edge than half of the shorter side.
  auto across = single(Json::array({slotted("J1.1", "a", 10, 10)}));
  across["pads"][0]["oblong"] = {{"length", 1.2}, {"rotation", 90}};
  across["rules"] = {{"minAnnular", 0.5}};
  assert(near(first(scadagent::designRules(across), "minAnnular").at("actual"), 0.2));

  // Two slots side by side with axes 1.9 mm apart.
  board = single(Json::array(
    {slotted("J1.1", "a", 10, 10), slotted("J1.2", "a", 10, 11.9), circle("R1", "a", 25, 10, 1)}));
  board["rules"] = {{"minHoleGap", 1.2}};
  report = scadagent::designRules(board);
  assert(count(report, "minHoleGap") == 1 && near(first(report, "minHoleGap").at("actual"), 1.1));
  // End to end the axes are 3.5 - 1.2 = 2.3 mm apart, the centres 3.5 mm.
  board["pads"][1]["x"] = 13.5;
  board["pads"][1]["y"] = 10;
  board["rules"] = {{"minHoleGap", 1.6}};
  report = scadagent::designRules(board);
  assert(near(first(report, "minHoleGap").at("actual"), 1.5));

  // A slot reaches further to the edge than its width.
  board = single(Json::array());
  board["drills"] = {{{"name", "H1"},
                      {"x", 1.5},
                      {"y", 10},
                      {"diameter", 1},
                      {"oblong", {{"length", 3}, {"rotation", 0}}}}};
  report = scadagent::designRules(board);
  assert(near(first(report, "minEdge").at("actual"), 0));
  board["drills"][0]["x"] = 28.5;
  assert(near(first(scadagent::designRules(board), "minEdge").at("actual"), 0));
  board["drills"][0]["x"] = 1.2;
  assert(count(scadagent::pcb(board), "out_of_bounds") == 1);
  board["layers"] = 2;
  assert(count(scadagent::pcb(board), "out_of_bounds") == 1);

  for (const int layers : {1, 2}) {
    auto bad = single(Json::array({slotted("J1.1", "a", 10, 10)}));
    if (layers > 1) bad["layers"] = layers;
    bad["pads"][0]["oblong"]["length"] = 3.2;
    assert(failure([&] { scadagent::pcb(bad); }).contains("J1.1: the plated hole breaks out"));
    bad["pads"][0]["oblong"] = {{"length", 2}, {"rotation", 90}};
    assert(failure([&] { scadagent::pcb(bad); }).contains("J1.1: the plated hole breaks out"));
    bad["pads"][0].erase("drill");
    assert(failure([&] { scadagent::pcb(bad); }).contains("J1.1 has oblong but no drill"));
    // A hole of general copper must lie inside one of its shapes.
    bad["pads"][0] = horseshoe("U1.1", "a", 10, 5);
    bad["pads"][0]["drill"] = 0.6;
    assert(scadagent::pcb(bad).at("valid") == true);
    auto thin = bad;
    thin["rules"] = {{"minAnnular", 0.3}};
    assert(near(first(scadagent::designRules(thin), "minAnnular").at("actual"), 0.2));
    bad["pads"][0]["drill"] = 1.2;
    assert(failure([&] { scadagent::pcb(bad); }).contains("U1.1: the plated hole breaks out"));
  }
  auto via = stacked(Json::array());
  via["vias"] = {{{"net", "a"},
                  {"x", 5},
                  {"y", 5},
                  {"diameter", 1},
                  {"drill", 0.5},
                  {"oblong", {{"length", 0.8}, {"rotation", 0}}}}};
  assert(failure([&] { scadagent::multilayer(via); }).contains("a via hole is round"));

  // A plated slot keeps its whole length away from foreign copper of other layers.
  auto inner = stacked(Json::array({slotted("J1.1", "a", 10, 10)}));
  inner["traces"] = {{{"net", "b"}, {"layer", 2}, {"width", 0.4}, {"points", {{11.4, 8}, {11.4, 12}}}}};
  const auto result = scadagent::multilayer(inner);
  // The slot ends at 11 mm, the trace starts at 11.2 mm.
  assert(count(result, "drill_clearance") == 0);
  inner["traces"][0]["points"] = {{11.3, 8}, {11.3, 12}};
  assert(near(first(scadagent::multilayer(inner), "drill_clearance").at("actual"), 0.1));

  const auto scad = scadagent::pcb(single(Json::array({slotted("J1.1", "a", 10, 10)}))).at("scad");
  assert(scad.get<std::string>().contains(
    "hull() for(p=[[9.400000,10.000000],[10.600000,10.000000]]) translate([p[0],p[1],-0.1]) "
    "cylinder(h=board_thickness+copper_thickness+0.2,d=0.800000);"));
}

// An unplated hole of 3 mm with a copper ring of 6 mm on both sides, on one NC net.
Json mounted(int layers, const char *net = "NC_H1_1")
{
  auto top = circle("H1.1", net, 10, 10, 6), bottom = circle("H1.1@2", net, 10, 10, 6);
  bottom["layer"] = layers;
  Json board = layers > 1 ? stacked(Json::array({top, bottom})) : single(Json::array({top}));
  if (layers > 1) board["layers"] = layers;
  board["drills"] = {{{"name", "H1.hole1"}, {"x", 10}, {"y", 10}, {"diameter", 3}, {"net", net}}};
  return board;
}

void checkRings()
{
  for (const int layers : {1, 2, 4}) {
    const auto board = mounted(layers);
    const auto result = scadagent::pcb(board);
    assert(result.at("valid") == true);

    // A ring of another net and a ring of a hole without a net are shorts into the drill.
    auto other = board;
    other["drills"][0]["net"] = "x";
    assert(count(scadagent::pcb(other), "drill_clearance") == (layers > 1 ? 2 : 1));
    other["drills"][0].erase("net");
    assert(count(scadagent::pcb(other), "drill_clearance") == (layers > 1 ? 2 : 1));

    // A trace of the same net may reach the ring but not the hole.
    auto wired = board;
    wired["traces"] = Json::array({trace("NC_H1_1", 0.6, {{15, 10}, {12.1, 10}})});
    assert(count(scadagent::pcb(wired), "drill_clearance") == 0);
    wired["traces"][0]["points"] = {{15, 10}, {11.9, 10}};
    assert(near(first(scadagent::pcb(wired), "drill_clearance").at("actual"), 0.1));

    // And so must a via of the same net, on every layer.
    if (layers > 1) {
      auto stitched = board;
      stitched["vias"] = {{{"net", "NC_H1_1"}, {"x", 12}, {"y", 10}, {"diameter", 1}, {"drill", 0.5}}};
      assert(count(scadagent::pcb(stitched), "drill_clearance") == static_cast<std::size_t>(layers));
    }

    // So does a pad of the same net which is not a ring of the hole.
    auto beside = board;
    beside["pads"].push_back(circle("H1.2", "NC_H1_1", 12, 10, 0.8));
    assert(count(scadagent::pcb(beside), "drill_clearance") == 1);
  }

  // The rings of one pad number are mechanical, whatever their count.
  auto several = mounted(1);
  several["pads"].push_back(circle("H1.1@2", "NC_H1_1", 20, 10, 6));
  several["drills"].push_back(
    {{"name", "H1.hole2"}, {"x", 20}, {"y", 10}, {"diameter", 3}, {"net", "NC_H1_1"}});
  assert(scadagent::pcb(several).at("valid") == true);
  // Two parts on one net must be connected.
  several["pads"][1]["name"] = "H2.1";
  assert(count(scadagent::pcb(several), "disconnected_net") == 1);
  // Rings of one hole are mechanical under any name.
  auto named = mounted(2);
  named["pads"][0]["name"] = "top";
  named["pads"][1]["name"] = "bottom";
  assert(scadagent::pcb(named).at("valid") == true);

  // With anything else on the net, the top and bottom ring must be connected: the hole does not do it.
  for (const int layers : {2, 4}) {
    const auto board = mounted(layers, "0");
    auto used = board;
    used["pads"].push_back(circle("R1.2", "0", 20, 10, 1));
    used["traces"] = Json::array({trace("0", 0.6, {{20, 10}, {12.5, 10}})});
    assert(count(scadagent::pcb(used), "disconnected_net") == 1);
    used["vias"] = {{{"net", "0"}, {"x", 15}, {"y", 10}, {"diameter", 1}, {"drill", 0.5}}};
    used["traces"].push_back(
      {{"net", "0"}, {"layer", layers}, {"width", 0.6}, {"points", {{15, 10}, {12.5, 10}}}});
    assert(scadagent::pcb(used).at("valid") == true);
    // Only a via on the net: it belongs to the net and reaches no ring.
    auto loose = board;
    loose["vias"] = {{{"net", "0"}, {"x", 20}, {"y", 5}, {"diameter", 1}, {"drill", 0.5}}};
    assert(count(scadagent::pcb(loose), "disconnected_net") == 1);
  }
  // Plated pads around unplated holes are terminals: two of one number must be connected.
  auto plated = single(Json::array());
  for (const double x : {8.0, 20.0}) {
    auto pad = circle(x < 10 ? "H1.1" : "H1.1@2", "NC_H1_1", x, 10, 8);
    pad["drill"] = 1;
    plated["pads"].push_back(pad);
    plated["drills"].push_back(
      {{"name", "H1.hole"}, {"x", x + 2}, {"y", 10}, {"diameter", 2}, {"net", "NC_H1_1"}});
  }
  const auto terminals = scadagent::pcb(plated);
  assert(count(terminals, "drill_clearance") == 0 && count(terminals, "disconnected_net") == 1);

  // An unplated slot with an oval ring.
  auto slot = mounted(2);
  for (auto& pad : slot["pads"]) {
    pad["outline"] = {{"width", 8}, {"height", 5}, {"corner", 2.5}, {"rotation", 0}};
    pad["diameter"] = 8;
  }
  slot["drills"][0]["oblong"] = {{"length", 6}, {"rotation", 0}};
  assert(scadagent::pcb(slot).at("valid") == true);
  slot["drills"][0]["oblong"] = {{"length", 6}, {"rotation", 90}};
  assert(count(scadagent::pcb(slot), "drill_clearance") == 2);
}

// Copper up to the edge of an unplated hole of its net.
void checkAbutting()
{
  const auto check = [](double x, const char *net, bool stack) {
    Json board =
      stack ? stacked(Json::array({shaped("U1.1", "a", x, 10, Json::array({rectangle(0, -1, 2, 1)}))}))
            : single(Json::array({shaped("U1.1", "a", x, 10, Json::array({rectangle(0, -1, 2, 1)}))}));
    board["drills"] = {{{"name", "H1"}, {"x", 10}, {"y", 10}, {"diameter", 3}, {"net", net}}};
    return count(stack ? scadagent::multilayer(board) : scadagent::pcb(board), "drill_clearance");
  };
  for (const bool stack : {false, true}) {
    assert(check(11.5, "a", stack) == 0 && check(11.495, "a", stack) == 0);
    assert(check(11.5, "b", stack) > 0);   // another net
    assert(check(11.4, "a", stack) > 0);   // into the hole
    assert(check(11.55, "a", stack) > 0);  // neither abutting nor clear
  }
}

// Positions of turned parts are rounded to 0.0001 mm.
void checkGridGap()
{
  const auto apart = [](double gap, const char *second) {
    const auto pads =
      Json::array({circle("U1.1", "a", 5, 10, 2), circle("U1.1@2", second, 7 + gap, 10, 2)});
    return std::pair(scadagent::pcb(single(pads)), scadagent::multilayer(stacked(pads)));
  };
  const auto [flat, stack] = apart(1.4e-4, "a");
  assert(flat.at("valid") == true && stack.at("valid") == true);
  const auto [flatOpen, stackOpen] = apart(3e-4, "a");
  assert(count(flatOpen, "disconnected_net") == 1 && count(stackOpen, "disconnected_net") == 1);
  const auto [flatShort, stackShort] = apart(1.4e-4, "b");
  assert(count(flatShort, "clearance") == 1 && count(stackShort, "clearance") > 0);
}

void checkPlanes()
{
  // Only the drill cuts a plane of the net of an unplated hole. The hole still joins no layers.
  auto board = mounted(4, "0");
  board["planes"] = {plane("0", 2), plane("0", 3)};
  auto result = scadagent::multilayer(board);
  assert(count(result, "plane_split") == 0);
  // Top ring, bottom ring and the two planes stay apart.
  assert(first(result, "disconnected_net").at("components") == 4);
  assert(!result.at("scad").get<std::string>().contains("circle(d=3.400000)"));
  // A plane of another net keeps its clearance.
  auto foreign = board;
  foreign["planes"] = Json::array({plane("p", 2)});
  assert(scadagent::multilayer(foreign).at("scad").get<std::string>().contains(
    "translate([9.800000,9.800000]) circle(d=3.400000);"));
  // So a ring narrower than that clearance still meets the plane of its net on its layer.
  for (auto& pad : board["pads"]) pad["diameter"] = 3.4;
  board["planes"] = {plane("0", 1), plane("0", 4)};
  assert(first(scadagent::multilayer(board), "disconnected_net").at("components") == 2);
  board["vias"] = {{{"net", "0"}, {"x", 20}, {"y", 10}, {"diameter", 1}, {"drill", 0.5}}};
  assert(scadagent::multilayer(board).at("valid") == true);

  // The clearance of other planes follows the axis of a slot.
  auto slot = stacked(Json::array(), Json::array({plane("p", 2), plane("n", 3)}));
  slot["drills"] = {{{"name", "H1"},
                     {"x", 10},
                     {"y", 10},
                     {"diameter", 1},
                     {"net", "n"},
                     {"oblong", {{"length", 4}, {"rotation", 0}}}}};
  const auto cuts = scadagent::multilayer(slot).at("scad").get<std::string>();
  const std::string antipad =
    "hull() for(p=[[8.300000,9.800000],[11.300000,9.800000]]) translate(p) circle(d=1.400000);";
  assert(cuts.contains(antipad) && cuts.find(antipad) == cuts.rfind(antipad));

  // Near the edge the antipad of a hole cuts into the plane border. A plane of its net has none.
  auto rim = stacked(Json::array(), Json::array({plane("p", 2)}));
  rim["drills"] = {{{"name", "H1"}, {"x", 1.8}, {"y", 10}, {"diameter", 3}, {"net", "0"}}};
  assert(reason(scadagent::multilayer(rim), "antipad reaches plane edge"));
  rim["planes"][0]["net"] = "0";
  assert(count(scadagent::multilayer(rim), "plane_split") == 0);
  rim["planes"][0]["net"] = "p";
  rim["drills"][0] = {{"name", "H1"},
                      {"x", 2.4},
                      {"y", 10},
                      {"diameter", 1},
                      {"oblong", {{"length", 4}, {"rotation", 0}}}};
  assert(reason(scadagent::multilayer(rim), "antipad reaches plane edge"));

  // Ring, hole and a via beside them on a foreign plane layer are no loop of antipads.
  auto crowded = mounted(4);
  crowded["planes"] = {{{"net", "p"}, {"layer", 1}, {"clearance", 1}}};
  crowded["vias"] = {{{"net", "q"}, {"x", 13.8}, {"y", 10}, {"diameter", 1}, {"drill", 0.5}}};
  result = scadagent::multilayer(crowded);
  assert(count(result, "clearance") == 0 && count(result, "plane_split") == 0);

  // A closed frame keeps an island of the plane, although it is one obstacle.
  const auto frame = shaped("S1.1", "a", 10, 5,
                            Json::array({rectangle(-4, -0.5, 4, 0.5), rectangle(-4, 0, -3, 8),
                                         rectangle(3, 0, 4, 8), rectangle(-4, 7, 4, 8)}));
  const auto framed = stacked(Json::array({frame}), Json::array({plane("p", 1)}));
  result = scadagent::multilayer(framed);
  assert(count(result, "plane_split") == 1 && reason(result, "antipad encloses plane copper"));
  // The same shape open at one side does not, also not as a net of the plane.
  const auto open = stacked(Json::array({horseshoe("U1.1", "a", 10, 5)}), Json::array({plane("p", 1)}));
  result = scadagent::multilayer(open);
  assert(result.at("valid") == true);
  auto same = framed;
  same["planes"][0]["net"] = "a";
  assert(scadagent::multilayer(same).at("valid") == true);
  // A via closes the mouth of the U: one pair of obstacles which touch twice.
  auto closed = open;
  closed["vias"] = {{{"net", "q"}, {"x", 10}, {"y", 9}, {"diameter", 3.6}, {"drill", 0.5}}};
  result = scadagent::multilayer(closed);
  assert(count(result, "clearance") == 0 && reason(result, "antipad encloses plane copper"));

  // The antipad is the grown copper, and a plated slot of the plane net cuts its whole length.
  const auto cut = stacked(Json::array({horseshoe("U1.1", "a", 10, 5), slotted("J1.1", "p", 22, 10)}),
                           Json::array({plane("p", 2), plane("p", 1)}));
  const auto scad = scadagent::multilayer(cut).at("scad").get<std::string>();
  assert(scad.contains("translate([9.800000,4.800000]) union(){hull() for(p=[[-3.000000,-0.500000],"));
  assert(scad.contains("circle(r=0.200000)"));
  assert(scad.contains(
    "hull() for(p=[[21.200000,9.800000],[22.400000,9.800000]]) translate(p) circle(d=0.800000);"));
  assert(scad.contains(
    "hull() for(p=[[21.400000,10.000000],[22.600000,10.000000]]) translate([p[0],p[1],min("));
}
}  // namespace

int main()
{
  checkConcave();
  checkEdge();
  checkSlots();
  checkRings();
  checkAbutting();
  checkGridGap();
  checkPlanes();
}
