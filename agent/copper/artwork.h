#pragma once
#include "agent.h"
#ifdef SCADAGENT_OCCT_AVAILABLE
#include <TopoDS_Shape.hxx>
#include <vector>
#endif
namespace scadagent::eda::copper_detail {
// Private bridge between the optional OCCT adapters. No topology in EDA Core.
struct Artwork {
#ifdef SCADAGENT_OCCT_AVAILABLE
  struct Foil {
    int layer;
    double bottom;
    TopoDS_Shape shape;
  };
  std::vector<Foil> foils;
#endif
};
// The builders take the board from args["project"]. With `assembly`, an assembled board (placements,
// pads, drills, traces) is checked instead and args carry no project.
Json build(const Json& args, Artwork *artwork, const Json *assembly = nullptr);
Json buildStackup(const Json& args, const Json *assembly);
Json buildFinish(const Json& args, const Json *assembly);
}  // namespace scadagent::eda::copper_detail
