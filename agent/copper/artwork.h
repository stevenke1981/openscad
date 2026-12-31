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
Json build(const Json& args, Artwork *artwork);
}  // namespace scadagent::eda::copper_detail
