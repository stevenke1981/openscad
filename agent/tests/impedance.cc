#include "impedance/impedance.h"
#include <cassert>
#include <cmath>
#include <stdexcept>
#include "agent.h"
using scadagent::Json;
using scadagent::eda::checkPairImpedance;
using scadagent::eda::impedance;
namespace {
void rejects(auto operation)
{
  try {
    operation();
  } catch (const std::invalid_argument&) {
    return;
  }
  assert(false);
}
}  // namespace
int main()
{
  Json spec{{"action", "analyze"}, {"er", 4.2}, {"height", 0.18}, {"thickness", 0.035}, {"width", 0.25}};
  assert(std::abs(impedance(spec).at("ohms").get<double>() - 56.657082780718284) < 1e-9);
  spec["gap"] = 0.2;
  assert(std::abs(impedance(spec).at("ohms").get<double>() - 94.59536595337447) < 1e-9);
  spec["geometry"] = "stripline";
  assert(std::abs(impedance(spec).at("ohms").get<double>() - 65.96275299138073) < 1e-9);
  spec["target"] = 65.96275299138073;
  spec["action"] = "synthesize";
  spec.erase("width");
  assert(std::abs(impedance(spec).at("width").get<double>() - 0.25) < 1e-9);
  spec["widthStep"] = 0.1;
  spec["tolerance"] = 0.2;
  assert(impedance(spec).at("valid") == false);
  spec["target"] = 900;
  rejects([&] { (void)impedance(spec); });
  spec["height"] = 0;
  rejects([&] { (void)impedance(spec); });
  Json layer{{"layer", 1},         {"height", 0.18}, {"er", 4.2},
             {"thickness", 0.035}, {"target", 95},   {"tolerance", 1}};
  auto inner = layer;
  inner["layer"] = 2;
  inner["geometry"] = "stripline";
  inner["target"] = 66;
  Json route{{"layer", 1},
             {"transitions", Json::array({{{"layer", 2}}})},
             {"width", 0.25},
             {"gap", 0.2},
             {"impedance", Json::array({layer, inner})}};
  assert(checkPairImpedance(route).size() == 2);
  route["impedance"][1]["target"] = 100;
  rejects([&] { (void)checkPairImpedance(route); });
  route["impedance"][1] = layer;
  rejects([&] { (void)checkPairImpedance(route); });
}
