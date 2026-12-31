#include "../advanced/solver.h"
#include "agent.h"
#include "../bsimdc/bsimdc.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <utility>
#include <string>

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
double scalar(const Json& j, const char *key)
{
  const double x = j.at(key).get<double>();
  require(std::isfinite(x), "finite result");
  return x;
}
Json model(bool pmos, bool extended)
{
  Json params = pmos ? Json{{"vth0", -.5}, {"u0", 250.0}, {"toxe", 2.4e-9}, {"k1", .45},
                            {"k2", .02},   {"phi", .7},   {"ua", 1e-9},     {"ub", 1e-18},
                            {"vsat", 8e4}, {"eta0", .02}, {"pdiblc1", .1},  {"pclm", .01}}
                     : Json{{"vth0", .5}, {"u0", 600.0}, {"tox", 3.5e-9}, {"k1", .5},
                            {"phi", .7},  {"ua", 1e-9},  {"ub", 1e-18},   {"vsat", 1e5}};
  if (extended && pmos) params.update(Json{{"js", 1e-8}, {"cj", 8e-4}, {"mj", .5}, {"tt", 1e-9}});
  if (extended && !pmos)
    params.update(Json{{"dvt0", 2.2},
                       {"dvt1", .53},
                       {"dvt2", -.032},
                       {"xj", 1.5e-7},
                       {"js", 1e-8},
                       {"jsw", 1e-10},
                       {"cj", 1e-3},
                       {"cjsw", 3e-10},
                       {"mj", .5},
                       {"mjsw", .33},
                       {"pb", .8},
                       {"fc", .5},
                       {"xti", 3.0},
                       {"tt", 1e-9},
                       {"igbmod", 1},
                       {"aigbinv", 1e-25},
                       {"bigbinv", 1e8}});
  return {{"name", pmos ? "SYN_PMOS" : "SYN_NMOS"},
          {"type", pmos ? "pmos" : "nmos"},
          {"level", pmos ? 54 : 49},
          {"version", pmos ? "4.8.2" : "3.3.0"},
          {"parameters", params}};
}
Json request(Json m, bool pmos, double temp = 27)
{
  const double sign = pmos ? -1 : 1;
  return {{"model", std::move(m)},
          {"w", 10e-6},
          {"l", 1e-6},
          {"tempC", temp},
          {"junction", {{"ad", 1e-11}, {"as", 1e-11}, {"pd", 2e-5}, {"ps", 2e-5}}},
          {"sweep", {{"type", "vgs"}, {"start", 0.0}, {"stop", sign * 1.5}, {"step", sign * .1}}},
          {"bias", {{"vds", sign}, {"vgs", sign}, {"vbs", 0.0}}}};
}
}  // namespace

int main(int argc, char *const *argv)
{
  try {
    using scadagent::eda::bsimdc;
    using scadagent::eda::evaluateBsimDc;
    const Json nr = request(model(false, true), false);
    const Json n = bsimdc(nr);
    auto asymmetric = nr;
    asymmetric["bias"]["vbs"] = -0.4;
    auto& params = asymmetric["model"]["parameters"];
    params["jsws"] = 1e-6;
    params["jswgs"] = 1e-6;
    const auto before = bsimdc(asymmetric).at("samples").front();
    params["jsws"] = 2e-6;
    params["jswgs"] = 2e-6;
    const auto after = bsimdc(asymmetric).at("samples").front();
    require(std::abs(scalar(after.at("leakage"), "junctionSource")) >
                1.8 * std::abs(scalar(before.at("leakage"), "junctionSource")) &&
              before.at("leakage").at("junctionDrain") == after.at("leakage").at("junctionDrain"),
            "source-only sidewall parameters");
    params["cjswg"] = 0;
    params["mjswg"] = 0.4;
    const auto c = bsimdc(asymmetric).at("samples").front().at("charges");
    params["mjswg"] = 0.6;
    require(c == bsimdc(asymmetric).at("samples").front().at("charges"),
            "grading coefficient cannot introduce gate-edge capacitance");
    require(n.at("samples").size() == 16 && n.at("backend") == "native-bsimdc-subset",
            "NMOS result shape");
    const auto& np = n.at("samples").back();
    require(scalar(np, "id") > 0, "NMOS current polarity");
    require(std::abs(scalar(np.at("currents"), "d") + scalar(np.at("currents"), "g") +
                     scalar(np.at("currents"), "s") + scalar(np.at("currents"), "b")) < 1e-12,
            "terminal currents conserve KCL");
    require(std::abs(scalar(np.at("charges"), "d") + scalar(np.at("charges"), "g") +
                     scalar(np.at("charges"), "s") + scalar(np.at("charges"), "b")) < 1e-18,
            "terminal charges conserve charge");
    require(scalar(np.at("capacitances"), "cdd") > 0, "junction capacitance is nonzero");
    const double ccol = scalar(np.at("capacitances"), "cdd") + scalar(np.at("capacitances"), "cgd") +
                        scalar(np.at("capacitances"), "csd") + scalar(np.at("capacitances"), "cbd");
    require(std::abs(ccol) < 1e-12, "capacitance matrix columns conserve charge");
    require(scalar(np.at("leakage"), "junctionDrain") != 0 && scalar(np.at("leakage"), "gateBody") > 0,
            "junction and gate leakage are exposed");
    Json gidlRequest = request(model(false, true), false);
    gidlRequest["model"]["parameters"].update(Json{{"gidlmod", 1},
                                                   {"egidl", 0.8},
                                                   {"agidl", 2e-4},
                                                   {"bgidl", 2.1e9},
                                                   {"cgidl", 2e-4},
                                                   {"agisl", 2e-4},
                                                   {"bgisl", 2.1e9},
                                                   {"cgisl", 2e-4}});
    gidlRequest["sweep"] = {{"type", "vds"}, {"start", 0.0}, {"stop", 1.0}, {"step", 1.0}};
    gidlRequest["bias"] = {{"vgs", 0.0}, {"vbs", 0.0}};
    const auto gidl = bsimdc(gidlRequest).at("samples").back();
    require(scalar(gidl.at("leakage"), "gidl") > 0 && scalar(gidl.at("leakage"), "gisl") == 0,
            "drain field leakage is separately exposed");
    require(std::abs(scalar(gidl.at("currents"), "d") + scalar(gidl.at("currents"), "g") +
                     scalar(gidl.at("currents"), "s") + scalar(gidl.at("currents"), "b")) < 1e-12,
            "field leakage terminal currents conserve KCL");
    auto reverse = gidlRequest;
    reverse["model"]["type"] = "pmos";
    reverse["model"]["parameters"]["vth0"] = -0.5;
    reverse["sweep"] = {{"type", "vds"}, {"start", 0.0}, {"stop", -1.0}, {"step", -1.0}};
    const auto pLeak = bsimdc(reverse).at("samples").back();
    const double nLeak = scalar(gidl.at("leakage"), "gidl");
    const double opposite = scalar(pLeak.at("leakage"), "gidl");
    require(opposite < 0 && std::abs(nLeak + opposite) < 1e-9 * nLeak,
            "mirrored PMOS drain leakage must reverse polarity");
    const Json pm = bsimdc(request(model(true, true), true));
    require(pm.at("samples").size() == 16 && scalar(pm.at("samples").back(), "id") < 0,
            "PMOS level54 polarity");
    Json uppercasePmos = model(true, true);
    uppercasePmos["type"] = "PMOS";
    const Json upperPm = bsimdc(request(uppercasePmos, true));
    require(std::abs(scalar(upperPm.at("samples").back(), "id") -
                     scalar(pm.at("samples").back(), "id")) < 1e-12,
            "uppercase PMOS model type uses PMOS threshold polarity");
    const Json cold = bsimdc(request(model(false, true), false, 0));
    require(std::abs(scalar(cold.at("samples").back(), "id") - scalar(np, "id")) > 1e-7,
            "temperature affects channel and junction current");
    const auto shortChannel = evaluateBsimDc(model(false, true), 10e-6, 0.35e-6, 27, 1, 1.2, 0, 0);
    const auto longChannel = evaluateBsimDc(model(false, false), 10e-6, 0.35e-6, 27, 1, 1.2, 0, 0);
    require(shortChannel > longChannel, "DVT short-channel threshold correction raises current");
    Json diodeSweep = request(model(false, true), false);
    diodeSweep["sweep"] = {{"type", "vds"}, {"start", 0.0}, {"stop", -0.4}, {"step", -0.1}};
    diodeSweep["bias"]["vgs"] = -10.0;
    const Json nonlinearCap = bsimdc(diodeSweep);
    require(scalar(nonlinearCap.at("samples").back().at("capacitances"), "cdd") >
              scalar(nonlinearCap.at("samples").front().at("capacitances"), "cdd"),
            "junction capacitance rises under forward bias");
    require(std::abs(evaluateBsimDc(model(false, true), 10e-6, 1e-6, 27, 1, 1.5, 0, 0) -
                     scalar(np, "id")) < 1e-12,
            "callable terminal evaluator");
    rejects(
      [&] {
        auto bad = nr;
        bad["model"]["parameters"]["unknown"] = 1;
        bsimdc(bad);
      },
      "unknown parameters fail closed");

    if (argc == 2) {
      const std::filesystem::path exe(argv[1]);
      if (!exe.is_absolute()) throw std::runtime_error("ngspice path must be absolute");
      const auto root = std::filesystem::temp_directory_path() /
                        ("openscad-bsimdc-" +
                         std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
      std::filesystem::create_directories(root);
      const auto crosscheck = [&](bool isPmos, const std::string& card) {
        const bool sign = isPmos;
        const auto scratch = root / (sign ? "pmos" : "nmos");
        std::filesystem::create_directories(scratch);
        const Json source = model(isPmos, false);
        const double sweepSign = isPmos ? -1.0 : 1.0;
        const std::string netlist =
          ".title BSIMDC validation\n.option filetype=ascii\n.save all\nVDS d 0 DC " +
          std::to_string(sweepSign) +
          "\nVGS g 0 DC 0\nM1 d g 0 0 SIMREF L=1e-6 W=10e-6 AD=1e-11 AS=1e-11 PD=2e-5 PS=2e-5\n" + card +
          "\n.dc VGS 0 " + std::to_string(sweepSign * 1.5) + " " + std::to_string(sweepSign * .1) +
          "\n.end\n";
        const Json reference = scadagent::solveSweep(
          {{"analysis", "dc"},
           {"sweep",
            {{"source", "VGS"}, {"start", 0.0}, {"stop", sweepSign * 1.5}, {"step", sweepSign * .1}}},
           {"netlist", netlist}},
          exe, scratch);
        const Json native = bsimdc(request(source, isPmos));
        double error = 0;
        for (std::size_t i = 0; i < native.at("samples").size(); ++i)
          error = std::max(error, std::abs(scalar(native.at("samples")[i], "id") +
                                           scalar(reference.at("samples")[i].at("currents"), "vds")));
        require(error < 4e-4, "native channel sweep matches ngspice 47 within reduced-model envelope");
        return error;
      };
      const double en = crosscheck(false,
                                   ".model SIMREF NMOS LEVEL=49 VERSION=3.3.0 TOX=3.5n VTH0=.5 U0=600 "
                                   "K1=.5 UA=1e-9 UB=1e-18 VSAT=1e5");
      const double ep =
        crosscheck(true,
                   ".model SIMREF PMOS LEVEL=54 VERSION=4.8.2 TOXE=2.4n VTH0=-.5 U0=250 K1=.45 K2=.02 "
                   "UA=1e-9 UB=1e-18 VSAT=8e4 ETA0=.02 PDIBLC1=.1 PCLM=.01");
      const auto junctionCrosscheck = [&](bool isPmos) {
        const auto scratch = root / (isPmos ? "pjunction" : "njunction");
        std::filesystem::create_directories(scratch);
        Json diodeModel = model(isPmos, false);
        diodeModel["parameters"]["js"] = 1e-6;
        diodeModel["parameters"]["cj"] = 1e-3;
        if (isPmos) {
          diodeModel["parameters"]["jsd"] = 1e-6;
          diodeModel["parameters"]["jss"] = 1e-6;
        }
        const double stop = isPmos ? 0.5 : -0.5;
        const double step = isPmos ? 0.1 : -0.1;
        const double gateOff = isPmos ? 1.5 : -1.5;
        Json requestArgs{{"model", diodeModel},
                         {"w", 10e-6},
                         {"l", 1e-6},
                         {"tempC", 27},
                         {"sweep", {{"type", "vds"}, {"start", 0.0}, {"stop", stop}, {"step", step}}},
                         {"bias", {{"vgs", gateOff}, {"vbs", 0.0}}},
                         {"junction", {{"ad", 1e-11}, {"as", 1e-11}, {"pd", 2e-5}, {"ps", 2e-5}}}};
        const Json native = bsimdc(requestArgs);
        const std::string kind = isPmos ? "PMOS" : "NMOS";
        const std::string card =
          isPmos ? ".model SIMREF PMOS LEVEL=54 TOXE=2.4n VTH0=-.5 U0=250 JSD=1e-6 JSS=1e-6 CJD=1e-3 "
                   "CJS=1e-3 MJD=.5 MJS=.5"
                 : ".model SIMREF NMOS LEVEL=49 TOX=3.5n VTH0=.5 U0=600 JS=1e-6 CJ=1e-3 MJ=.5";
        const std::string netlist =
          std::string(".title junction crosscheck\n.option filetype=ascii\n.save all\nVDS d 0 DC 0\n") +
          "VGS g 0 DC " + std::to_string(gateOff) +
          "\nM1 d g 0 0 SIMREF L=1e-6 W=10e-6 AD=1e-11 AS=1e-11 PD=2e-5 PS=2e-5\n" + card +
          "\n.dc VDS 0 " + std::to_string(stop) + " " + std::to_string(step) + "\n.end\n";
        const Json reference = scadagent::solveSweep(
          {{"analysis", "dc"},
           {"sweep", {{"source", "VDS"}, {"start", 0.0}, {"stop", stop}, {"step", step}}},
           {"netlist", netlist}},
          exe, scratch);
        double maxError = 0;
        for (std::size_t i = 0; i < native.at("samples").size(); ++i) {
          const double expected = -scalar(reference.at("samples")[i].at("currents"), "vds");

          maxError = std::max(maxError, std::abs(scalar(native.at("samples")[i], "id") - expected));
        }
        if (maxError > 1e-10) {
          std::cerr << kind << " junction max error=" << std::scientific << maxError << " A\n";
          throw std::runtime_error(kind + " junction current differs from ngspice by " +
                                   std::to_string(maxError));
        }
        return maxError;
      };
      const double jn = junctionCrosscheck(false);
      const double jp = junctionCrosscheck(true);
      const auto gidlScratch = root / "gidl";
      std::filesystem::create_directories(gidlScratch);
      Json fieldModel = model(false, false);
      fieldModel["level"] = 54;
      fieldModel["parameters"].erase("tox");
      fieldModel["parameters"]["toxe"] = 3.5e-9;
      fieldModel["parameters"].update(Json{{"gidlmod", 1},
                                           {"egidl", 0.8},
                                           {"agidl", 2e-4},
                                           {"bgidl", 2.1e9},
                                           {"cgidl", 2e-4},
                                           {"agisl", 2e-4},
                                           {"bgisl", 2.1e9},
                                           {"cgisl", 2e-4},
                                           {"egisl", 0.8}});
      Json fieldRequest{{"model", fieldModel},
                        {"w", 10e-6},
                        {"l", 1e-6},
                        {"sweep", {{"type", "vds"}, {"start", 0.0}, {"stop", 5.0}, {"step", 2.5}}},
                        {"bias", {{"vgs", 0.0}, {"vbs", 0.0}}}};
      const Json nativeField = bsimdc(fieldRequest);
      const auto ngField = [&](bool enabled) {
        const auto scratch = gidlScratch / (enabled ? "on" : "off");
        std::filesystem::create_directories(scratch);
        const std::string extras = enabled ? " GIDLMOD=1 EGIDL=.8 AGIDL=.0002 BGIDL=2.1e9 CGIDL=.0002 "
                                             "AGISL=.0002 BGISL=2.1e9 CGISL=.0002 EGISL=.8"
                                           : "";
        const std::string deck =
          ".title field leakage crosscheck\n.option filetype=ascii\n.save all\nVDS d 0 DC 0\n"
          "VGS g 0 DC 0\nM1 d g 0 0 SIMREF L=1e-6 W=10e-6\n"
          ".model SIMREF NMOS LEVEL=54 TOXE=3.5n VTH0=.5 U0=600 K1=.5 UA=1e-9 UB=1e-18 VSAT=1e5" +
          extras + "\n.dc VDS 0 5 2.5\n.end\n";
        return scadagent::solveSweep(
          {{"analysis", "dc"},
           {"sweep", {{"source", "VDS"}, {"start", 0.0}, {"stop", 5.0}, {"step", 2.5}}},
           {"netlist", deck}},
          exe, scratch);
      };
      const Json referenceField = ngField(true), referenceBase = ngField(false);
      const double nativeLeak = scalar(nativeField.at("samples").back().at("leakage"), "gidl");
      const double referenceLeak = -scalar(referenceField.at("samples").back().at("currents"), "vds") +
                                   scalar(referenceBase.at("samples").back().at("currents"), "vds");
      require(nativeLeak > 0 && referenceLeak > 0 &&
                std::abs(nativeLeak - referenceLeak) < 1e-5 * referenceLeak,
              "5 V GIDL current increment differs from ngspice");
      std::cout << "GIDL delta native=" << nativeLeak << " A ngspice=" << referenceLeak << " A\n";
      std::filesystem::remove_all(root);
      std::cout << "ngspice max |Id delta| N=" << en << " A P=" << ep << " A; junction N=" << jn
                << " A P=" << jp << " A\n";
    }
    std::cout << "native BSIMDC tests passed\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
