#include "../device/device.h"

#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include "agent.h"

namespace {

void require(bool value, const std::string& message)
{
  if (!value) throw std::runtime_error(message);
}

template <typename Function>
void mustThrow(Function&& fn, const std::string& message)
{
  try {
    fn();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error("expected invalid_argument: " + message);
}

scadagent::Json npnCircuit()
{
  return {
    {"action", "simulate"},
    {"step", 1e-6},
    {"steps", 4},
    {"uic", false},
    {"components", scadagent::Json::array(
                     {{{"name", "VCC"}, {"type", "V"}, {"a", "vcc"}, {"b", "0"}, {"value", 5.0}},
                      {{"name", "VB"}, {"type", "V"}, {"a", "base"}, {"b", "0"}, {"value", 0.8}},
                      {{"name", "RC"}, {"type", "R"}, {"a", "vcc"}, {"b", "out"}, {"value", 1000.0}},
                      {{"name", "Q1"},
                       {"type", "Q"},
                       {"model", "ON_2N3904"},
                       {"c", "out"},
                       {"b", "base"},
                       {"e", "0"}}})}};
}

}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::device;
  try {
    const Json list = device({{"action", "list"}, {"type", "M"}});
    require(list.at("models").size() == 2, "MOS list filter");
    const Json bjt = device({{"action", "expand"},
                             {"model", "ON_2N3904"},
                             {"name", "Q1"},
                             {"c", "c"},
                             {"b", "b"},
                             {"e", "e"}});
    require(bjt.at("model").at("id") == "ON_2N3904", "expanded model metadata");
    require(bjt.at("components").size() == 3, "BJT plus CJE/CJC expansion");
    require(bjt.at("components").at(0).at("vaf").get<double>() == 50.0, "BJT VAF mapping");
    require(bjt.at("components").at(1).at("value").get<double>() == 8e-12, "BJT CJE mapping");
    const Json mos = device({{"action", "expand"},
                             {"model", "AOS_AO3400A"},
                             {"name", "M1"},
                             {"d", "d"},
                             {"g", "g"},
                             {"s", "s"}});
    require(mos.at("components").size() == 6, "MOS model plus RD/RS and three caps");
    require(mos.at("components").at(0).at("value").get<double>() == 0.01, "MOS RD mapping");
    require(mos.at("components").at(1).at("value").get<double>() == 0.01, "MOS RS mapping");
    require(mos.at("components").at(2).at("lambda").get<double>() == 0.01, "MOS output slope mapping");

    auto invalid = npnCircuit();
    invalid["components"].back()["model"] = "ON_2N3904_typo";
    mustThrow([&] { (void)device(invalid); }, "unknown model in simulate");
    invalid["components"].back()["model"] = "NPN";
    require(device(invalid).at("models").empty(), "generic NPN must not select a vendor");
    invalid["components"].back() = {{"name", "M1"}, {"type", "M"}, {"model", "AOS_AO3400A"},
                                    {"d", "out"},   {"g", "base"}, {"s", "0"},
                                    {"bulk", "vcc"}};
    mustThrow([&] { (void)device(invalid); }, "unsupported bulk connection");
    invalid["components"].back()["bulk"] = "0";
    invalid["components"].back()["g"] = "m1_di";
    mustThrow([&] { (void)device(invalid); }, "internal node collision");
    const Json npn = device(npnCircuit());
    require(npn.at("analysis") == "tran" && npn.at("samples").size() == 4,
            "simulate wraps transient result");
    require(npn.at("models").size() == 1 && npn.at("models").at(0).at("id") == "ON_2N3904",
            "vendor metadata returned");
    require(npn.at("assumptions").size() >= 2, "model assumptions returned");
    require(npn.at("samples").back().at("voltages").at("out").get<double>() < 1.0,
            "vendor NPN pulls the collector down");

    const Json nmos = device(
      {{"action", "simulate"},
       {"step", 1e-6},
       {"steps", 3},
       {"uic", false},
       {"components",
        Json::array({{{"name", "VCC"}, {"type", "V"}, {"a", "vcc"}, {"b", "0"}, {"value", 5.0}},
                     {{"name", "VG"}, {"type", "V"}, {"a", "gate"}, {"b", "0"}, {"value", 3.3}},
                     {{"name", "RD"}, {"type", "R"}, {"a", "vcc"}, {"b", "drain"}, {"value", 100.0}},
                     {{"name", "M1"},
                      {"type", "M"},
                      {"model", "AOS_AO3400A"},
                      {"d", "drain"},
                      {"g", "gate"},
                      {"s", "0"}}})}});
    require(nmos.at("models").size() == 1 &&
              nmos.at("samples").back().at("voltages").at("drain").get<double>() < 1.0,
            "vendor NMOS with explicit series/capacitor parasitics pulls drain down");

    auto mismatch = Json{
      {"action", "expand"}, {"model", "ON_2N3904"}, {"name", "M1"}, {"d", "d"}, {"g", "g"}, {"s", "s"}};
    mustThrow([&] { (void)device(mismatch); }, "type mismatch");
    mustThrow(
      [] {
        (void)device({{"action", "expand"},
                      {"model", "UNKNOWN"},
                      {"name", "Q1"},
                      {"c", "c"},
                      {"b", "b"},
                      {"e", "e"}});
      },
      "unknown model");

    std::cout << "device tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
