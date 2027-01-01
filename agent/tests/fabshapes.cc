// Manufacturing files and their readback for general pads, slots, netted unplated holes and bottom
// parts.
#include "agent.h"
#include "cam/cam.h"
#include "eda/readback.h"
#include "multilayer/factory.h"
#include "pads/pads.h"
#include "x2/x2.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <functional>
#include <numbers>
#include <stdexcept>
#include <string>

namespace {
using scadagent::Json;
namespace eda = scadagent::eda;
namespace pads = scadagent::pads;

std::string failure(const std::function<void()>& action)
{
  try {
    action();
  } catch (const std::invalid_argument& error) {
    return error.what();
  }
  return {};
}

std::size_t occurrences(const std::string& text, const std::string& part)
{
  std::size_t count = 0;
  for (auto at = text.find(part); at != std::string::npos; at = text.find(part, at + part.size()))
    ++count;
  return count;
}

std::string replaced(std::string text, const std::string& before, const std::string& after)
{
  const auto position = text.find(before);
  assert(position != std::string::npos);
  return text.replace(position, before.size(), after);
}

Json shape(const Json& points, double radius)
{
  return {{"points", points}, {"radius", radius}};
}

Json shaped(const char *name, const char *net, double x, double y, const Json& shapes)
{
  double reach = 0;
  for (const auto& item : shapes)
    for (const auto& p : item.at("points"))
      reach = std::max(
        reach, std::hypot(p[0].get<double>(), p[1].get<double>()) + item.at("radius").get<double>());
  return {{"name", name},
          {"net", net},
          {"x", x},
          {"y", y},
          {"diameter", 2 * reach},
          {"outline", {{"shapes", shapes}}}};
}

// Mirrored, then turned, as a part on the bottom side.
Json bottomShapes(const Json& shapes, double degrees)
{
  const double angle = degrees * std::numbers::pi / 180;
  Json result = shapes;
  for (auto& item : result)
    for (auto& p : item.at("points")) {
      const double x = -p[0].get<double>(), y = p[1].get<double>();
      p = {x * std::cos(angle) - y * std::sin(angle), x * std::sin(angle) + y * std::cos(angle)};
    }
  return result;
}

const Json bar = shape({{-0.5, -0.5}, {1.5, -0.5}, {1.5, 0.5}, {-0.5, 0.5}}, 0);
const Json finger = shape({{0, 0}, {0, 2}}, 0.25);

Json makeBoard()
{
  // The same copper, listed in another order and starting at other points.
  const Json again = {shape({{0, 2}, {0, 0}}, 0.25),
                      shape({{1.5, 0.5}, {-0.5, 0.5}, {-0.5, -0.5}, {1.5, -0.5}}, 0)};
  auto low = shaped("U2.1", "low", 30.123456789, 10.000000321, bottomShapes({bar, finger}, 33.7));
  low["layer"] = 4;
  Json oval{
    {"name", "J1.1"}, {"net", "gnd"},
    {"x", 30},        {"y", 20},
    {"diameter", 3},  {"outline", {{"width", 1.4}, {"height", 3}, {"corner", 0.7}, {"rotation", 33.3}}},
    {"drill", 0.8},   {"oblong", {{"length", 2.2}, {"rotation", 123.3}}}};
  auto contact = shaped("J2.1", "sig3", 40, 10,
                        Json::array({shape({{-1.2, -0.6}, {2, -0.6}, {2, 0.6}, {-1.2, 0.6}}, 0.1)}));
  contact["drill"] = 0.6;
  contact["oblong"] = {{"length", 1.6}, {"rotation", 0}};
  // The position a part at an arbitrary angle gives.
  const Json turned{{"name", "T1.1"},   {"net", "x"},      {"x", 50.00001234},
                    {"y", 10.00004999}, {"diameter", 1.6}, {"drill", 0.8}};
  const Json ring{{"name", "M1.1"}, {"net", "gnd"}, {"x", 10}, {"y", 30}, {"diameter", 6}};
  auto under = ring;
  under["name"] = "M1.1b";
  under["layer"] = 4;
  return {
    {"width", 60},
    {"height", 40},
    {"layers", 4},
    {"pads",
     {shaped("U1.1", "sig", 10, 10, {bar, finger}), shaped("U1.2", "sig2", 20, 10, again), low, oval,
      contact, turned, ring, under}},
    {"drills",
     {{{"name", "M1"}, {"x", 10}, {"y", 30}, {"diameter", 3.2}, {"net", "gnd"}},
      {{"name", "H2"}, {"x", 20}, {"y", 30}, {"diameter", 2}},
      {{"name", "H3"},
       {"x", 30},
       {"y", 30},
       {"diameter", 1},
       {"oblong", {{"length", 3}, {"rotation", 45}}}},
      {{"name", "H4"},
       {"x", 40},
       {"y", 30},
       {"diameter", 1},
       {"oblong", {{"length", 2}, {"rotation", 0}}},
       {"net", "gnd"}}}},
    {"traces", {{{"net", "sig"}, {"width", 0.3}, {"points", {{10, 10}, {15.3333333333, 12.00000001}}}}}},
    {"vias", {{{"net", "gnd"}, {"x", 50}, {"y", 30}, {"diameter", 1}, {"drill", 0.5}}}},
    {"planes",
     {{{"net", "sig"}, {"layer", 1}, {"clearance", 0.25}},
      {{"net", "gnd"}, {"layer", 2}, {"clearance", 0.3}}}}};
}

bool valid(const Json& result, const std::string& name)
{
  bool found = false, good = true;
  for (const auto& item : result.at("checks"))
    if (item.at("artifact") == name) {
      found = true;
      good = good && item.at("valid").get<bool>();
    }
  assert(found);
  return good;
}

void checkApertures()
{
  const auto outline = pads::outline(shaped("A", "a", 1, 2, {bar, finger}));
  const auto moved =
    pads::outline(shaped("B", "b", 7.5, 9,
                         {shape({{0, 2}, {0, 0}}, 0.25),
                          shape({{-0.5, 0.5}, {-0.5, -0.5}, {1.5, -0.5}, {1.5, 0.5}}, 0), finger}));
  const auto one = pads::aperture(outline);
  assert(one == pads::aperture(moved));
  assert(one != pads::aperture(pads::outline(shaped("C", "c", 1, 2, Json::array({bar})))));
  const auto grown = pads::aperture(outline, 0.1);
  assert(grown != one && grown.shapes.size() == 2);
  assert(std::abs(grown.shapes[0].radius - 0.1) < 1e-12 &&
         std::abs(grown.shapes[1].radius - 0.35) < 1e-12);
  const auto triangle = pads::aperture(
    pads::outline(shaped("D", "d", 0, 0, Json::array({shape({{-1, -1}, {1, -1}, {0, 1}}, 0)}))));
  assert(pads::apertureText(12, triangle) ==
         "%AMPAD12*\n4,1,3,-1.000000,-1.000000,1.000000,-1.000000,0.000000,1.000000,"
         "-1.000000,-1.000000,0*%\n%ADD12PAD12*%\n");
}

void checkFiles(const Json& board, const Json& files)
{
  const auto top = files.at("copperLayers")[0].get<std::string>();
  const auto inner = files.at("copperLayers")[1].get<std::string>();
  // Plain and widened: the L pad once, the turned oval and the offset contact.
  assert(occurrences(top, "%AM") == 6);
  assert(
    top.contains("4,1,4,-0.500000,-0.500000,1.500000,-0.500000,1.500000,0.500000,"
                 "-0.500000,0.500000,-0.500000,-0.500000,0*"));
  assert(top.contains("20,1,0.500000,0.000000,0.000000,0.000000,2.000000,0*"));
  assert(top.contains("1,1,0.500000,0.000000,2.000000,0*"));
  assert(top.contains("X15333333Y12000000D01*"));
  // Unplated slots are cleared along their whole length.
  assert(top.contains("X29292893Y29292893D02*\nX30707107Y30707107D01*\n"));
  assert(top.contains("X39500000Y30000000D02*\nX40500000Y30000000D01*\n"));
  assert(top.contains("C,3.700000*%"));
  // The plane of net gnd reaches the holes of its own net.
  assert(inner.contains("X29292893Y29292893D02*") && inner.contains("X20000000Y30000000D03*"));
  assert(!inner.contains("X39500000Y30000000D02*") && !inner.contains("X10000000Y30000000D03*"));
  assert(!inner.contains("C,3.800000"));

  const auto drill = files.at("drill").get<std::string>();
  assert(drill.contains("T01C0.5000\nT02C0.6000\nT03C0.8000\n"));
  assert(drill.contains("T03\nX30.3843Y19.4149G85X29.6157Y20.5851\n"));
  assert(drill.contains("T02\nX39.5000Y10.0000G85X40.5000Y10.0000\n"));
  assert(drill.contains("T03\nX50.0000Y10.0000\n"));
  const auto unplated = files.at("drillUnplated").get<std::string>();
  assert(unplated.contains("T01C1.0000\nT02C2.0000\nT03C3.2000\n"));
  assert(unplated.contains("T01\nX29.2929Y29.2929G85X30.7071Y30.7071\n"));
  assert(unplated.contains("T01\nX39.5000Y30.0000G85X40.5000Y30.0000\n"));
  assert(unplated.contains("T03\nX10.0000Y30.0000\n"));
  assert(board.at("pads").size() == 8);
}

void checkReadback(const Json& board, const Json& files)
{
  const auto read = [&](const Json& artifacts) {
    return eda::readback({{"board", board}, {"artifacts", artifacts}});
  };
  const auto good = read(files);
  assert(good.at("valid").get<bool>());

  const auto drill = files.at("drill").get<std::string>();
  const auto unplated = files.at("drillUnplated").get<std::string>();
  const auto drillAccepted = [&](const std::string& name, const std::string& text) {
    auto changed = files;
    changed[name] = text;
    return valid(read(changed), name);
  };
  // Wrong point, missing slot, slot length changed, slot drilled as a hole.
  assert(!drillAccepted("drill", replaced(drill, "X30.3843Y19.4149G85", "X30.3853Y19.4149G85")));
  assert(!drillAccepted("drill", replaced(drill, "T02\nX39.5000Y10.0000G85X40.5000Y10.0000\n", "")));
  assert(!drillAccepted("drill", replaced(drill, "G85X40.5000", "G85X40.6000")));
  assert(
    !drillAccepted("drill", replaced(drill, "X39.5000Y10.0000G85X40.5000Y10.0000", "X40.0000Y10.0000")));
  assert(!drillAccepted("drillUnplated", replaced(unplated, "G85X40.5000", "G85X40.4999")));
  // Either end may be drilled first.
  assert(drillAccepted("drill", replaced(drill, "X39.5000Y10.0000G85X40.5000Y10.0000",
                                         "X40.5000Y10.0000G85X39.5000Y10.0000")));
  // Off-grid design positions allow half a grid step, no more.
  assert(!drillAccepted("drill", replaced(drill, "X50.0000Y10.0000", "X50.0001Y10.0000")));
  assert(!drillAccepted("drill", replaced(drill, "X50.0000Y10.0000", "X50.0000Y10.0001")));
  // Plated and unplated swapped, as whole files and as one hole.
  auto changed = files;
  changed["drill"] = unplated;
  changed["drillUnplated"] = drill;
  assert(!valid(read(changed), "drill") && !valid(read(changed), "drillUnplated"));
  changed = files;
  changed["drillUnplated"] = replaced(unplated, "T02\nX20.0000Y30.0000\n", "");
  changed["drill"] =
    replaced(replaced(drill, "%\n", "T04C2.0000\n%\n"), "M30", "T04\nX20.0000Y30.0000\nM30");
  assert(!valid(read(changed), "drill") && !valid(read(changed), "drillUnplated"));

  const auto accepted = [&](std::size_t layer, const std::string& before, const std::string& after) {
    auto tampered = files;
    tampered["copperLayers"][layer] =
      replaced(files.at("copperLayers")[layer].get<std::string>(), before, after);
    return valid(read(tampered), "copperLayer" + std::to_string(layer + 1));
  };
  // A vertex, a corner circle, an edge width, one more shape, a flash and a slot clearance.
  assert(!accepted(0, "1.500000,0.500000,-0.500000,0.500000", "1.500000,0.600000,-0.500000,0.500000"));
  assert(!accepted(0, "\n1,1,0.500000,0.000000,2.000000,0*", "\n"));
  assert(!accepted(0, "20,1,0.500000,0.000000,0.000000,0.000000,2.000000",
                   "20,1,0.400000,0.000000,0.000000,0.000000,2.000000"));
  assert(!accepted(0, "*\n1,1,0.500000,0.000000,2.000000,0",
                   "*\n1,1,0.500000,0.000000,2.000000,0*\n1,1,0.300000,2.000000,2.000000,0"));
  assert(!accepted(3, "X30123457Y10000000D03*", "X30123458Y10000000D03*"));
  assert(!accepted(0, "X29292893Y29292893D02*\nX30707107Y30707107D01*\n", ""));
}

void checkPlacements(const Json& board, Json files)
{
  const Json top{{"name", "R1"}, {"footprint", "AXIAL_10"}, {"value", "1k"}, {"x", 5},
                 {"y", 5},       {"rotation", 90}};
  const Json bottom{
    {"name", "U1"}, {"footprint", "LQFP"},         {"value", "x"},    {"x", 10.1234567891},
    {"y", 20},      {"rotation", 33.333333333333}, {"side", "bottom"}};
  const std::string plain = "Reference,Footprint,Value,X_mm,Y_mm,Rotation_deg";
  assert(eda::pnpCsv(Json::array({top})) ==
         plain + "\r\n\"R1\",\"AXIAL_10\",\"1k\",5.000000,5.000000,90.000000\r\n");
  const auto placements = Json::array({bottom, top});
  const auto csv = eda::pnpCsv(placements);
  assert(csv == plain + ",Side\r\n\"U1\",\"LQFP\",\"x\",10.123457,20.000000,33.333333,bottom\r\n" +
                  "\"R1\",\"AXIAL_10\",\"1k\",5.000000,5.000000,90.000000,top\r\n");
  const auto accepted = [&](const std::string& text, const Json& expected) {
    files["pnp"] = text;
    return valid(
      eda::readback({{"board", board}, {"artifacts", files}, {"expected", {{"pnp", expected}}}}), "pnp");
  };
  assert(accepted(csv, placements));
  assert(!accepted(replaced(csv, ",bottom", ",top"), placements));
  assert(!accepted(replaced(csv, "10.123457", "10.123458"), placements));
  assert(!accepted(replaced(csv, "33.333333", "33.333334"), placements));
  assert(!accepted(eda::pnpCsv(Json::array({top})), Json::array({bottom})));
  assert(!accepted(plain + ",Side\r\n\"R1\",\"AXIAL_10\",\"1k\",5.000000,5.000000,90.000000,top\r\n",
                   Json::array({top})));
  auto wrong = bottom;
  wrong["side"] = "left";
  assert(failure([&] { (void)eda::pnpCsv(Json::array({wrong})); }).contains("side"));
}

void checkSingleLayer()
{
  auto pad = shaped("U1.1", "a", 8, 8,
                    Json::array({shape({{-1.5, -0.8}, {1.5, -0.8}, {1.5, 0.8}, {-1.5, 0.8}}, 0.2)}));
  pad["drill"] = 0.8;
  pad["oblong"] = {{"length", 1.4}, {"rotation", 17}};
  const Json round{{"name", "J1.1"}, {"net", "b"},      {"x", 15.0000212345},
                   {"y", 8},         {"diameter", 1.8}, {"drill", 0.8}};
  const Json hole{{"name", "H1"}, {"x", 24.123456}, {"y", 10.5}, {"diameter", 2}};
  const Json slot{
    {"name", "H2"}, {"x", 5}, {"y", 15}, {"diameter", 1}, {"oblong", {{"length", 3}, {"rotation", 17}}}};
  // Halfway between two drill positions: either may be written, a slot between them may not.
  const Json halfway{{"name", "H3"}, {"x", 20.00005}, {"y", 5}, {"diameter", 1}};
  const Json board{
    {"width", 30}, {"height", 20}, {"pads", {pad, round}}, {"drills", {hole, slot, halfway}}};
  const auto files = scadagent::fabricate(board);
  assert(files.at("copper").get<std::string>().contains("%AMPAD"));
  assert(files.at("drill").get<std::string>().contains("X7.7131Y7.9123G85X8.2869Y8.0877\n"));
  assert(files.at("drill").get<std::string>().contains("X15.0000Y8.0000\n"));
  assert(files.at("drillUnplated").get<std::string>().contains("X24.1235Y10.5000\n"));
  assert(files.at("drillUnplated").get<std::string>().contains("X4.0437Y14.7076G85X5.9563Y15.2924\n"));
  Json artifacts = files;
  artifacts["copperLayers"] = Json::array({files.at("copper")});
  assert(eda::readback({{"board", board}, {"artifacts", artifacts}}).at("valid").get<bool>());
  auto drill = files.at("drillUnplated").get<std::string>();
  auto at = drill.find("X20.0000Y5.0000\n");
  if (at == std::string::npos) at = drill.find("X20.0001Y5.0000\n");
  assert(at != std::string::npos);
  drill.replace(at, 15, "X20.0000Y5.0000G85X20.0001Y5.0000");
  artifacts["drillUnplated"] = drill;
  assert(!eda::readback({{"board", board}, {"artifacts", artifacts}}).at("valid").get<bool>());
}

void checkBreakout()
{
  // The copper is large, but the hole sits at its rim.
  auto offset =
    shaped("U1.1", "a", 10, 10, Json::array({shape({{-0.2, -0.2}, {3, -0.2}, {3, 3}, {-0.2, 3}}, 0)}));
  offset["drill"] = 1.0;
  // The slot is narrower than the pad and longer than it.
  const Json longer{{"name", "U1.2"},
                    {"net", "a"},
                    {"x", 10},
                    {"y", 10},
                    {"diameter", 2},
                    {"drill", 0.8},
                    {"oblong", {{"length", 2.5}, {"rotation", 0}}}};
  for (const auto& pad : {offset, longer}) {
    const Json board{{"width", 20}, {"height", 20}, {"pads", Json::array({pad})}};
    assert(failure([&] { (void)scadagent::fabricate(board); }).contains("breaks out"));
    auto stacked = board;
    stacked["layers"] = 2;
    assert(failure([&] { (void)scadagent::multilayerFiles(stacked); }).contains("breaks out"));
  }
}

void checkOtherReaders(const Json& board, const Json& files)
{
  const auto layer = eda::cam({{"gerber", files.at("copperLayers")[0]}});
  assert(!layer.at("valid").get<bool>());
  assert(layer.at("reason").get<std::string>().contains("aperture macros"));
  const auto drill = eda::cam({{"gerber", files.at("drill")}});
  assert(drill.at("reason").get<std::string>().contains("Excellon"));
  auto unfilled = board;
  unfilled.erase("planes");
  // x2 takes these pads. Without the planes, what is left to report is the net they joined.
  const auto x2 = eda::x2({{"board", unfilled}});
  assert(x2.at("issues").size() == 1 && x2.at("issues")[0].at("code") == "drc.disconnected_net");
}
}  // namespace

int main()
{
  checkApertures();
  const auto board = makeBoard();
  const auto files = scadagent::multilayerFiles(board);
  checkFiles(board, files);
  checkReadback(board, files);
  checkPlacements(board, files);
  checkSingleLayer();
  checkBreakout();
  checkOtherReaders(board, files);
}
