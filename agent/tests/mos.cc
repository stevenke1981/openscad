#include "../mos/mos.h"
#include "../bsim/bsim.h"
#include "agent.h"

#include <algorithm>
#include <cassert>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>

namespace {
using scadagent::Json;

void require(bool ok, const char *message)
{
  if (!ok) throw std::runtime_error(message);
}

template <class F>
void rejects(F&& fn, const char *message)
{
  try {
    fn();
  } catch (const std::invalid_argument&) {
    return;
  }
  throw std::runtime_error(message);
}

Json level49()
{
  return {{"name", "SYN_N49"},
          {"type", "nmos"},
          {"level", 49},
          {"version", "3.3.0"},
          {"parameters",
           {{"level", 49},
            {"version", "3.3.0"},
            {"vth0", 0.5},
            {"u0", 600.0},
            {"tox", 3.5e-9},
            {"nch", 2.4e17},
            {"k1", 0.5},
            {"phi", 0.7},
            {"ua", 1e-9},
            {"ub", 1e-18},
            {"vsat", 1e5},
            {"lambda", 0.02},
            {"rdsw", 20.0},
            {"cgso", 2e-10},
            {"cgdo", 2e-10},
            {"cgbo", 1e-10},
            {"cbd", 1e-14},
            {"cbs", 1e-14}}}};
}

Json level54()
{
  return {{"name", "SYN_P54"},
          {"type", "pmos"},
          {"level", 54},
          {"version", "4.8.2"},
          {"parameters",
           {{"level", 54},
            {"version", "4.8.2"},
            {"vth0", -0.5},
            {"u0", 250.0},
            {"toxe", 2.4e-9},
            {"k1", 0.45},
            {"k2", 0.02},
            {"phi", 0.7},
            {"ua", 1e-9},
            {"ub", 1e-18},
            {"vsat", 8e4},
            {"eta0", 0.02},
            {"pdiblc1", 0.1},
            {"rdsw", 30.0},
            {"pclm", 0.01}}}};
}

Json measure(Json model, std::string axis, double start, double stop, double step)
{
  return {{"model", std::move(model)},
          {"w", 10e-6},
          {"l", 1e-6},
          {"tempC", 27},
          {"sweep", {{"type", std::move(axis)}, {"start", start}, {"stop", stop}, {"step", step}}},
          {"bias", {{"vds", 1.0}, {"vgs", 1.5}, {"vbs", 0.0}}}};
}

double scalar(const Json& object, const char *key)
{
  const double v = object.at(key).get<double>();
  require(std::isfinite(v), "finite scalar");
  return v;
}
}  // namespace

int main(int argc, char *const *argv)
{
  try {
    using scadagent::eda::evaluateMos;
    using scadagent::eda::mos;
    const Json n49 = level49();
    const Json p54 = level54();
    const auto n = evaluateMos(n49, 10e-6, 1e-6, 27, 1, 1.5, 0, 0);
    const auto p = evaluateMos(p54, 10e-6, 1e-6, 27, -1, -1.5, 0, 0);
    require(n.id > 0 && p.id < 0, "intrinsic drain current polarity");
    const auto nReverse = evaluateMos(n49, 10e-6, 1e-6, 27, 0, 1.5, 1, 0);
    require(nReverse.id < 0 && std::abs(nReverse.id + n.id) < 1e-10,
            "intrinsic channel exchanges source and drain under reverse VDS");
    const auto pReverse = evaluateMos(p54, 10e-6, 1e-6, 27, 0, -1.5, -1, 0);
    require(pReverse.id > 0 && std::abs(pReverse.id + p.id) < 1e-10,
            "PMOS intrinsic channel exchanges source and drain under reverse VDS");
    require(std::abs(n.qd + n.qg + n.qs + n.qb) < 1e-18, "NMOS charge conservation");
    require(std::abs(p.qd + p.qg + p.qs + p.qb) < 1e-18, "PMOS charge conservation");
    require(std::isfinite(n.gm) && n.gm > 0 && n.gds >= 0, "NMOS small-signal derivatives");
    const auto cold = evaluateMos(n49, 10e-6, 1e-6, 0, 1, 1.5, 0, 0);
    require(std::abs(cold.id - n.id) > 1e-7, "mobility temperature scaling changes current");

    const Json vg = mos(measure(n49, "vgs", 0, 1.5, 0.1));
    require(vg.at("analysis") == "dc" && vg.at("backend") == "native-bsim34-subset",
            "mos result contract");
    require(vg.at("sweep").at("unit") == "V" && vg.at("samples").size() == 16, "VGS sweep grid");
    require(scalar(vg.at("samples").front(), "id") < scalar(vg.at("samples").back(), "id"),
            "VGS curve increases");
    const Json vd = mos(measure(p54, "vds", 0, -1, -0.1));
    require(vd.at("samples").size() == 11 && scalar(vd.at("samples").back(), "id") < 0,
            "PMOS VDS sweep");

    auto missingToxe = p54;
    missingToxe["parameters"].erase("toxe");
    rejects([&] { evaluateMos(missingToxe, 1e-5, 1e-6, 27, 1, 1, 0, 0); }, "LEVEL=54 must require TOXE");
    auto missingTox = n49;
    missingTox["parameters"].erase("tox");
    rejects([&] { evaluateMos(missingTox, 1e-5, 1e-6, 27, 1, 1, 0, 0); }, "LEVEL=49 must require TOX");
    auto unknown = n49;
    unknown["parameters"]["mystery"] = 1;
    rejects([&] { evaluateMos(unknown, 1e-5, 1e-6, 27, 1, 1, 0, 0); },
            "unknown parameter must fail closed");
    auto incompatible = n49;
    incompatible["nativeCompatible"] = false;
    rejects([&] { evaluateMos(incompatible, 1e-5, 1e-6, 27, 1, 1, 0, 0); },
            "PDK incompatibility must be honored");
    auto unknownField = n49;
    unknownField["currentModel"] = "alternate";
    rejects([&] { evaluateMos(unknownField, 1e-5, 1e-6, 27, 1, 1, 0, 0); },
            "unknown model metadata must fail closed");
    rejects([&] { mos(measure(n49, "vgs", 0, 1, 0.3)); }, "sweep must land exactly on stop");

    if (argc == 2) {
      const std::filesystem::path ngspice(argv[1]);
      if (!ngspice.is_absolute()) throw std::runtime_error("ngspice path must be absolute");
      const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
      const auto scratch =
        std::filesystem::temp_directory_path() / ("openscad-mos-cross-" + std::to_string(stamp));
      std::filesystem::create_directories(scratch / "bsim3");
      std::filesystem::create_directories(scratch / "bsim4");
      const std::string card =
        ".model NTEST NMOS LEVEL=49 VERSION=3.3.0 TOX=3.5n VTH0=0.5 U0=600 VSAT=1e5 UA=1e-9 UB=1e-18";
      const auto reference =
        scadagent::eda::bsim({{"action", "measure"},
                              {"model", {{"card", card}}},
                              {"measurement", "id_vg"},
                              {"vds", 1.0},
                              {"w", 10e-6},
                              {"l", 1e-6},
                              {"sweep", {{"start", 0.0}, {"stop", 1.5}, {"step", 0.1}}}},
                             ngspice, scratch / "bsim3");
      auto nativeModel = level49();
      nativeModel["parameters"].erase("nch");
      nativeModel["parameters"].erase("k1");
      nativeModel["parameters"].erase("phi");
      nativeModel["parameters"].erase("rdsw");
      nativeModel["parameters"].erase("cgso");
      nativeModel["parameters"].erase("cgdo");
      nativeModel["parameters"].erase("cgbo");
      nativeModel["parameters"].erase("cbd");
      nativeModel["parameters"].erase("cbs");
      nativeModel["parameters"].erase("lambda");
      const Json native = mos(measure(nativeModel, "vgs", 0, 1.5, 0.1));
      double maxError = 0;
      for (std::size_t i = 0; i < native.at("samples").size(); ++i) {
        const double ng = reference.at("samples")[i].at("id").get<double>();
        const double cxx = native.at("samples")[i].at("id").get<double>();
        maxError = std::max(maxError, std::abs(ng - cxx));
      }
      require(maxError < 0.00032, "BSIM3 native versus ngspice measured current envelope");
      const std::string card4 =
        ".model N4 NMOS LEVEL=54 VERSION=4.8.2 TOXE=3.5n VTH0=0.5 U0=600 VSAT=1e5 UA=1e-9 UB=1e-18";
      const auto reference4 =
        scadagent::eda::bsim({{"action", "measure"},
                              {"model", {{"card", card4}}},
                              {"measurement", "id_vg"},
                              {"vds", 1.0},
                              {"w", 10e-6},
                              {"l", 1e-6},
                              {"sweep", {{"start", 0.0}, {"stop", 1.5}, {"step", 0.1}}}},
                             ngspice, scratch / "bsim4");
      nativeModel["level"] = 54;
      nativeModel["version"] = "4.8.2";
      auto& params = nativeModel["parameters"];
      params.erase("level");
      params.erase("version");
      params.erase("tox");
      params["toxe"] = 3.5e-9;
      const auto native4 = mos(measure(nativeModel, "vgs", 0, 1.5, 0.1));
      double error4 = 0;
      require(reference4.at("samples").size() == 16, "Incomplete BSIM4 reference");
      for (std::size_t i = 0; i < 16; ++i) {
        const double a = scalar(reference4.at("samples").at(i), "id");
        const double b = scalar(native4.at("samples").at(i), "id");
        error4 = std::max(error4, std::abs(a - b));
      }
      std::cout << "ngspice BSIM4 max current difference (A): " << error4 << '\n';
      require(error4 < 0.001, "BSIM4 DC current regression envelope");
      std::filesystem::remove_all(scratch);
      std::cout << "ngspice BSIM3 max current difference (A): " << maxError << '\n';
    }
    std::cout << "native MOS tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
