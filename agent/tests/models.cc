#include "agent.h"
#include "../models/models.h"

#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message)
{
  if (!condition) throw std::runtime_error(message);
}

template <typename Fn>
void must_throw(Fn&& fn, const std::string& message)
{
  try {
    fn();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error(message);
}

}  // namespace

int main()
{
  using scadagent::device;
  using scadagent::Json;
  using scadagent::models;

  const Json catalog = models(Json::object());
  require(catalog.at("models").size() == 6, "catalog should contain six built-in models");
  const Json diodes = models(Json{{"type", "d"}});
  require(diodes.at("models").size() == 1 && diodes["models"][0]["name"] == "DIODE",
          "type filter should match case-insensitively");

  const Json resistor = device(Json{{"name", "sense"},
                                    {"type", "R"},
                                    {"a", "VIN"},
                                    {"b", "OUT"},
                                    {"value", 1000.0},
                                    {"pinMap", {1, 2}}});
  require(resistor.at("line") == "R_sense VIN OUT 1000", "resistor line and reference prefix");
  require(resistor.at("pins") == Json::array({"VIN", "OUT"}), "resistor pin order");
  require(resistor.at("definition").is_string() && resistor.at("definition").get<std::string>().empty(),
          "passives should not add a model definition");

  const Json diode =
    device(Json{{"name", "D7"}, {"type", "D"}, {"a", "IN"}, {"b", "OUT"}, {"model", "diode"}});
  require(diode.at("line") == "D7 IN OUT DIODE", "diode line");
  require(diode.at("definition") == ".model DIODE D(Is=1e-14 N=1)", "diode definition");
  require(diode.at("line").get<std::string>().find('\n') == std::string::npos,
          "device line must be one line");

  const Json transistor =
    device(Json{{"name", "Qx"}, {"type", "q"}, {"c", "C"}, {"b", "B"}, {"e", "E"}, {"model", "PnP"}});
  require(transistor.at("line") == "Qx C B E PNP", "BJT line and pin order");
  const Json mos = device(Json{{"name", "switch"},
                               {"type", "M"},
                               {"d", "DRAIN"},
                               {"g", "GATE"},
                               {"s", "SOURCE"},
                               {"bulk", "0"},
                               {"model", "nmos"}});
  require(mos.at("line") == "M_switch DRAIN GATE SOURCE 0 NMOS L=10u W=10u",
          "MOS line and fixed dimensions");
  const Json opamp = device(Json{{"name", "U1"},
                                 {"type", "X"},
                                 {"plus", "INP"},
                                 {"minus", "INM"},
                                 {"out", "OUT"},
                                 {"model", "OPAMP"}});
  require(opamp.at("line") == "X_U1 INP INM OUT OPAMP", "op-amp line and reference prefix");
  require(opamp.at("pins") == Json::array({"INP", "INM", "OUT"}), "op-amp pin order");
  require(opamp.at("definition").get<std::string>().find(".ends OPAMP") != std::string::npos,
          "op-amp subcircuit definition");

  must_throw(
    [] { device(Json{{"name", "D1"}, {"type", "D"}, {"a", "A"}, {"b", "B"}, {"model", "NPN"}}); },
    "reject mismatched model type");
  must_throw(
    [] { device(Json{{"name", "R1;bad"}, {"type", "R"}, {"a", "A"}, {"b", "B"}, {"value", 1}}); },
    "reject punctuation in references");
  must_throw(
    [] { device(Json{{"name", "R1"}, {"type", "R"}, {"a", "A\n.end"}, {"b", "B"}, {"value", 1}}); },
    "reject line injection in pins");
  must_throw([] { device(Json{{"name", "L1"}, {"type", "L"}, {"a", "A"}, {"b", "B"}, {"value", 0}}); },
             "reject non-positive passive values");
  must_throw([] { (void)models(Json{{"type", "R"}}); }, "reject unsupported model filter");

  must_throw(
    [] {
      device(Json{{"name", "D1"},
                  {"type", "D"},
                  {"a", "in"},
                  {"b", "0"},
                  {"model", "DIODE"},
                  {"params", {{"n", 100}}}});
    },
    "unsupported model override");
  must_throw(
    [] {
      device(Json{{"name", "R1"},
                  {"type", "R"},
                  {"a", "in"},
                  {"b", "0"},
                  {"value", 1},
                  {"pinMap", {{"1", "VIN"}}}});
    },
    "invalid mapping");
  std::cout << "models tests passed\n";
  return 0;
}
