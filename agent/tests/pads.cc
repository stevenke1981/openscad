#include <cassert>
#include <cmath>
#include <stdexcept>
#include "agent.h"
#include "pads/pads.h"

namespace {
using scadagent::Json;
namespace pads = scadagent::pads;

bool near(double a, double b)
{
  return std::abs(a - b) < 1e-9;
}

template <typename Call>
bool refused(Call call)
{
  try {
    call();
  } catch (const std::invalid_argument&) {
    return true;
  }
  return false;
}

// A right triangle with a round finger, 10 mm right and 20 mm up.
Json sample()
{
  return {{"name", "U1.1"},
          {"net", "a"},
          {"x", 10},
          {"y", 20},
          {"diameter", 2 * std::hypot(3, 0) + 0.5},
          {"outline",
           {{"shapes",
             {{{"points", {{-1, -1}, {1, -1}, {-1, 1}}}, {"radius", 0}},
              {{"points", {{0, 0}, {3, 0}}}, {"radius", 0.25}}}}}}};
}

void checkShapes()
{
  const auto pad = sample();
  const auto outline = pads::outline(pad);
  assert(near(outline.enclosing(), 6.5) && !outline.round());
  const auto copper = pads::shapes(outline);
  assert(copper.size() == 2);
  const auto gap = [&](double x, double y) {
    return pads::gap(copper, {{.points = {{x, y}}, .radius = 0}});
  };
  assert(near(gap(14, 20), 0.75) && near(gap(10, 18), 1) && gap(9.5, 19.5) <= 0);
  // The open corner of the triangle is not copper.
  assert(near(gap(11, 21), 0.75));
  assert(pads::inBounds(outline, 13.25, 21) && !pads::inBounds(outline, 13.2, 21));
  // Every corner lies in a capsule.
  const auto capsules = pads::capsules(pad);
  assert(capsules.size() == 2);
  for (const auto& p : copper[0].points)
    assert(scadagent::segmentDistance(p, p, capsules[0].a, capsules[0].b) <= capsules[0].radius + 1e-9);

  auto bad = pad;
  bad["diameter"] = 2;
  assert(refused([&] { pads::outline(bad); }));
  bad = pad;
  bad["outline"]["shapes"][0]["points"] = {{-1, -1}, {1, -1}, {-0.5, -0.5}, {-1, 1}};
  assert(refused([&] { pads::outline(bad); }));  // not convex
  bad["outline"]["shapes"] = {{{"points", {{1, 0}, {3, 0}}}, {"radius", 0.25}}};
  assert(refused([&] { pads::outline(bad); }));  // no copper at the position
}

void checkHoles()
{
  Json pad{{"x", 1},
           {"y", 2},
           {"diameter", 3},
           {"drill", 0.5},
           {"oblong", {{"length", 1.5}, {"rotation", 90}}}};
  const auto hole = pads::hole(pad).value();
  assert(hole.slot() && near(hole.axis().first[1], 1.5) && near(hole.axis().second[1], 2.5));
  assert(near(pads::depth(pads::shapes(pads::outline(pad)), hole.axis()), 1));
  pad["oblong"]["length"] = 0.4;
  assert(refused([&] { pads::hole(pad); }));
  pad.erase("drill");
  assert(!pads::hole(pad));

  const auto drills = pads::unplated(
    {{"drills", {{{"name", "H1"}, {"x", 1}, {"y", 2}, {"diameter", 1}, {"net", "shield"}}}}});
  assert(drills[0].net == "shield" && !drills[0].slot() && drills[0].axis().first == drills[0].center);
}
}  // namespace

int main()
{
  checkShapes();
  checkHoles();
}
