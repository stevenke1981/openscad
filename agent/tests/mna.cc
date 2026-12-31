#include "../eda/mna.h"

#include <cassert>
#include <cmath>
#include <exception>
#include <stdexcept>
#include "agent.h"

namespace {

void near(double actual, double expected, double tolerance, const char *message)
{
  if (std::abs(actual - expected) > tolerance) throw std::runtime_error(message);
}

template <typename Fn>
void must_throw(Fn&& fn, const char *message)
{
  try {
    fn();
  } catch (const std::exception&) {
    return;
  }
  throw std::runtime_error(message);
}

}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::mna;

  const Json op = mna(Json{
    {"components",
     Json::array({Json{{"name", "V1"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", 10}},
                  Json{{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "MID"}, {"value", 1000}},
                  Json{{"name", "R2"}, {"type", "R"}, {"a", "MID"}, {"b", "0"}, {"value", 1000}}})}});
  assert(op.at("analysis") == "dc" && op.at("backend") == "mna" && op.at("samples").size() == 1);
  near(op.at("samples")[0].at("voltages").at("mid").get<double>(), 5, 1e-10, "OP divider");
  near(op.at("samples")[0].at("currents").at("v1").get<double>(), -0.005, 1e-10, "OP source current");
  assert(op.at("residuals").at("maxKcl").get<double>() < 1e-10);

  const Json rl_dc = mna(Json{
    {"components",
     Json::array({Json{{"name", "Vs"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", 5}},
                  Json{{"name", "Rload"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 100}},
                  Json{{"name", "L1"}, {"type", "L"}, {"a", "OUT"}, {"b", "0"}, {"value", 0.01}}})}});
  near(rl_dc.at("samples")[0].at("voltages").at("out").get<double>(), 0, 1e-12,
       "DC inductor short voltage");
  near(rl_dc.at("samples")[0].at("currents").at("l1").get<double>(), 0.05, 1e-10, "DC inductor current");

  const Json ac = mna(Json{
    {"components",
     Json::array(
       {Json{
          {"name", "V1"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", 0}, {"ac", 1}, {"phase", 0}},
        Json{{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 1000}},
        Json{{"name", "C1"}, {"type", "C"}, {"a", "OUT"}, {"b", "0"}, {"value", 1e-6}}})},
    {"sweep", {{"type", "ac"}, {"scale", "lin"}, {"points", 2}, {"start", 0}, {"stop", 100}}}});
  assert(ac.at("analysis") == "ac" && ac.at("samples").size() == 2);
  const auto& ac_out = ac.at("samples")[1].at("voltages").at("out");
  near(ac_out.at("real").get<double>(), 0.7169568, 1e-6, "AC real voltage");
  near(ac_out.at("imag").get<double>(), -0.4504772, 1e-6, "AC imaginary voltage");
  near(ac_out.at("phase").get<double>(), -32.14, 0.05, "AC phase degrees");

  const Json rl_ac = mna(Json{
    {"components",
     Json::array({Json{{"name", "Vs"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", 0}, {"ac", 1}},
                  Json{{"name", "Rload"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 100}},
                  Json{{"name", "L1"}, {"type", "L"}, {"a", "OUT"}, {"b", "0"}, {"value", 0.01}}})},
    {"sweep", {{"type", "ac"}, {"scale", "lin"}, {"points", 2}, {"start", 10}, {"stop", 10}}}});
  const auto& rl_i = rl_ac.at("samples")[0].at("currents").at("l1");
  near(rl_i.at("real").get<double>(), 0.00999961, 1e-7, "AC inductor current real part");
  near(rl_i.at("imag").get<double>(), -0.00006283, 1e-7, "AC inductor current imaginary part");

  const Json dc = mna(
    Json{{"components",
          Json::array({Json{{"name", "V1"}, {"type", "V"}, {"a", "IN"}, {"b", "0"}, {"value", 0}},
                       Json{{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "MID"}, {"value", 1000}},
                       Json{{"name", "R2"}, {"type", "R"}, {"a", "MID"}, {"b", "0"}, {"value", 1000}}})},
         {"sweep", {{"type", "dc"}, {"source", "v1"}, {"start", 0}, {"stop", 5}, {"step", 1}}}});
  assert(dc.at("samples").size() == 6 && dc.at("sweep").at("source") == "v1");
  near(dc.at("samples")[5].at("voltages").at("mid").get<double>(), 2.5, 1e-10, "DC sweep voltage");
  const Json descending = mna(Json{
    {"components",
     Json::array({Json{{"name", "I1"}, {"type", "I"}, {"a", "N"}, {"b", "0"}, {"value", 0}},
                  Json{{"name", "R1"}, {"type", "R"}, {"a", "N"}, {"b", "0"}, {"value", 1000}}})},
    {"sweep", {{"type", "dc"}, {"source", "I1"}, {"start", 0.005}, {"stop", 0}, {"step", -0.001}}}});
  near(descending.at("samples").front().at("voltages").at("n").get<double>(), -5, 1e-10,
       "descending DC current sweep");

  const Json transient = mna(
    Json{{"components",
          Json::array({Json{{"name", "V1"},
                            {"type", "V"},
                            {"a", "IN"},
                            {"b", "0"},
                            {"value", 0},
                            {"waveform",
                             {{"type", "pulse"},
                              {"low", 0},
                              {"high", 5},
                              {"delay", 0},
                              {"rise", 0},
                              {"fall", 0},
                              {"width", 0.002},
                              {"period", 0.005}}}},
                       Json{{"name", "R1"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 1000}},
                       Json{{"name", "C1"}, {"type", "C"}, {"a", "OUT"}, {"b", "0"}, {"value", 1e-6}}})},
         {"step", 1e-4},
         {"steps", 10},
         {"uic", true}});
  assert(transient.at("analysis") == "tran" && transient.at("samples").size() == 10);
  near(transient.at("samples")[0].at("time").get<double>(), 1e-4, 1e-15, "first transient time");
  const double expected = 5 * (1 - std::pow(1.0 / 1.1, 10));
  near(transient.at("samples")[9].at("voltages").at("out").get<double>(), expected, 1e-10,
       "BE RC pulse response");
  assert(transient.at("residuals").at("maxKvl").get<double>() < 1e-10);

  const Json rl_tran = mna(
    Json{{"components",
          Json::array({Json{{"name", "Vs"},
                            {"type", "V"},
                            {"a", "IN"},
                            {"b", "0"},
                            {"value", 0},
                            {"waveform",
                             {{"type", "pulse"},
                              {"low", 0},
                              {"high", 5},
                              {"delay", 0},
                              {"rise", 0},
                              {"fall", 0},
                              {"width", 0.1},
                              {"period", 0.2}}}},
                       Json{{"name", "Rload"}, {"type", "R"}, {"a", "IN"}, {"b", "OUT"}, {"value", 100}},
                       Json{{"name", "L1"}, {"type", "L"}, {"a", "OUT"}, {"b", "0"}, {"value", 0.01}}})},
         {"step", 0.001},
         {"steps", 1},
         {"uic", true}});
  near(rl_tran.at("samples")[0].at("currents").at("l1").get<double>(), 5.0 / 110.0, 1e-10,
       "BE inductor pulse current");

  must_throw(
    [] {
      mna(Json{
        {"components",
         Json::array({Json{{"name", "R1"}, {"type", "R"}, {"a", "a"}, {"b", "b"}, {"value", 1000}}})}});
    },
    "floating network must be singular");
  must_throw(
    [] {
      mna(Json{
        {"components",
         Json::array({Json{{"name", "R1"}, {"type", "R"}, {"a", "a"}, {"b", "0"}, {"value", 1000}}})},
        {"step", 0.1},
        {"steps", 1.5}});
    },
    "fractional transient steps must fail");
  must_throw(
    [] {
      mna(Json{
        {"components",
         Json::array(
           {Json{{"name", "R1"}, {"type", "R"}, {"a", "a"}, {"b", "0"}, {"value", 1000}, {"ac", 1}}})}});
    },
    "reject a source field silently attached to resistance");
  return 0;
}
