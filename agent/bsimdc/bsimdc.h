#pragma once

#include "../agent.h"

namespace scadagent::eda {

struct BsimDcTerminalEvaluation {
  double drain = 0.0;
  double gate = 0.0;
  double source = 0.0;
  double bulk = 0.0;
};

BsimDcTerminalEvaluation evaluateBsimDcTerminals(const Json& model, double w, double l, double tempC,
                                                 double vd, double vg, double vs, double vb);
double evaluateBsimDc(const Json& model, double w, double l, double tempC, double vd, double vg,
                      double vs, double vb);
Json bsimdc(const Json& args);

}  // namespace scadagent::eda
