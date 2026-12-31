#pragma once

#include "../agent.h"

namespace scadagent::eda {

struct BsimJunctionResult {
  double currentIntoDiffusion = 0.0;
  double chargeOnDiffusion = 0.0;
  double capacitance = 0.0;
};

double bsimThresholdCorrection(const Json& model, double w, double l, double vd, double vs, double vb);
BsimJunctionResult bsimJunction(const Json& model, double tempC, bool pmos, bool source, double area,
                                double perimeter, double gatePerimeter, double anodeCathodeVoltage);
double bsimGateBodyLeakage(const Json& model, double w, double l, double tox, double vgate, double vbulk,
                           bool pmos);
struct BsimGidlResult {
  double drain = 0.0;
  double source = 0.0;
};
BsimGidlResult bsimGidl(const Json& model, double w, double tox, bool pmos, double vd, double vg,
                        double vs, double vb);

}  // namespace scadagent::eda
