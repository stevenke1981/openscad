#pragma once

#include "../agent.h"

namespace scadagent::eda {

struct MosEvaluation {
  double id = 0.0;
  double gm = 0.0;
  double gds = 0.0;
  double gmb = 0.0;
  double qd = 0.0;
  double qg = 0.0;
  double qs = 0.0;
  double qb = 0.0;
};

MosEvaluation evaluateMos(const Json& model, double w, double l, double tempC, double vd, double vg,
                          double vs, double vb);
Json mos(const Json& args);

}  // namespace scadagent::eda
