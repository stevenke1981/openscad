#include "../advanced/solver.h"

#include <cassert>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <numbers>
#include <stdexcept>
#include <string>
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

scadagent::Json ac_deck(const std::string& scale = "dec", double stop = 100.0)
{
  return {{"analysis", "ac"},
          {"sweep", {{"scale", scale}, {"points", 2}, {"start", 1.0}, {"stop", stop}}},
          {"netlist",
           ".title normalized AC test\n.option filetype=ascii\n.save all\n"
           "V1 in 0 DC 0 AC 1\nR1 in out 1k\nC1 out 0 1u\n"
           ".ac dec 2 1 100\n.end\n"}};
}

scadagent::Json dc_deck(bool descending = false)
{
  const double start = descending ? 5.0 : 0.0;
  const double stop = descending ? 0.0 : 5.0;
  const double step = descending ? -1.0 : 1.0;
  const std::string directive = descending ? ".dc V1 5 0 -1\n" : ".dc V1 0 5 1\n";
  return {{"analysis", "dc"},
          {"sweep", {{"source", "V1"}, {"start", start}, {"stop", stop}, {"step", step}}},
          {"netlist",
           ".title normalized DC test\n.option filetype=ascii\n.save all\n"
           "V1 in 0 DC 0\nR1 in out 1k\nR2 out 0 1k\n" +
             directive + ".end\n"}};
}

}  // namespace

int main(int argc, char *const *argv)
{
  if (argc != 2) throw std::runtime_error("solver test requires an absolute ngspice executable path");
  const std::filesystem::path executable(argv[1]);
  if (!executable.is_absolute()) throw std::runtime_error("ngspice path must be absolute");
  const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
  const auto root =
    std::filesystem::temp_directory_path() / ("openscad-agent-solver-" + std::to_string(stamp));
  if (!std::filesystem::create_directory(root)) return 1;
  std::filesystem::create_directories(root / "ac");
  std::filesystem::create_directories(root / "oct");
  std::filesystem::create_directories(root / "lin");
  std::filesystem::create_directories(root / "dec-short");
  std::filesystem::create_directories(root / "lin-equal");
  std::filesystem::create_directories(root / "dc");
  std::filesystem::create_directories(root / "descending");

  const auto ac = scadagent::solveSweep(ac_deck(), executable, root / "ac");
  assert(ac.at("analysis") == "ac" && ac.at("backend") == "ngspice");
  assert(ac.at("samples").size() == 5);
  const auto& ac_point = ac.at("samples")[2];
  near(ac_point.at("frequency").get<double>(), 10.0, 1e-9, "AC frequency grid");
  near(ac_point.at("voltages").at("out").at("magnitude").get<double>(),
       1.0 / std::hypot(1.0, 2 * std::numbers::pi * 10 * 1000 * 1e-6), 1e-8, "AC RC magnitude");
  near(ac_point.at("voltages").at("out").at("phase").get<double>(), -3.595, 0.01, "AC phase in degrees");
  assert(ac_point.at("currents").contains("v1"));

  auto dec_short = ac_deck("dec", 50.0);
  dec_short["netlist"] =
    ".title normalized DEC short test\n.option filetype=ascii\n.save all\n"
    "V1 in 0 DC 0 AC 1\nR1 in out 1k\nC1 out 0 1u\n"
    ".ac dec 2 1 50\n.end\n";
  const auto dec_result = scadagent::solveSweep(dec_short, executable, root / "dec-short");
  assert(dec_result.at("samples").size() == 4);
  near(dec_result.at("samples").back().at("frequency").get<double>(), 50.0, 1e-9,
       "DEC sweep grid endpoint");

  auto oct = ac_deck("oct", 50.0);
  oct["sweep"]["points"] = 2;
  oct["netlist"] =
    ".title normalized OCT test\n.option filetype=ascii\n.save all\n"
    "V1 in 0 DC 0 AC 1\nR1 in out 1k\nC1 out 0 1u\n"
    ".ac oct 2 1 50\n.end\n";
  const auto oct_result = scadagent::solveSweep(oct, executable, root / "oct");
  assert(oct_result.at("samples").size() == 12);
  near(oct_result.at("samples").back().at("frequency").get<double>(), 45.254833995939, 1e-9,
       "OCT sweep omits unaligned stop");

  auto lin = ac_deck("lin", 50.0);
  lin["sweep"]["points"] = 5;
  lin["netlist"] =
    ".title normalized LIN test\n.option filetype=ascii\n.save all\n"
    "V1 in 0 DC 0 AC 1\nR1 in out 1k\nC1 out 0 1u\n"
    ".ac lin 5 1 50\n.end\n";
  const auto lin_result = scadagent::solveSweep(lin, executable, root / "lin");
  assert(lin_result.at("samples").size() == 5);
  near(lin_result.at("samples").back().at("frequency").get<double>(), 50.0, 1e-12,
       "linear sweep endpoint");

  auto lin_equal = ac_deck("lin", 1.0);
  lin_equal["netlist"] =
    ".title normalized equal LIN test\n.option filetype=ascii\n.save all\n"
    "V1 in 0 DC 0 AC 1\nR1 in out 1k\nC1 out 0 1u\n"
    ".ac lin 2 1 1\n.end\n";
  const auto equal_result = scadagent::solveSweep(lin_equal, executable, root / "lin-equal");
  assert(equal_result.at("samples").size() == 1);

  const auto dc = scadagent::solveSweep(dc_deck(), executable, root / "dc");
  assert(dc.at("analysis") == "dc" && dc.at("backend") == "ngspice");
  assert(dc.at("samples").size() == 6);
  near(dc.at("samples")[5].at("sweep").get<double>(), 5.0, 1e-12, "DC sweep endpoint");
  near(dc.at("samples")[5].at("voltages").at("out").get<double>(), 2.5, 1e-12, "DC divider value");
  assert(dc.at("samples")[5].at("currents").contains("v1"));
  const auto descending = scadagent::solveSweep(dc_deck(true), executable, root / "descending");
  assert(descending.at("samples").size() == 6);
  near(descending.at("samples").front().at("sweep").get<double>(), 5.0, 1e-12, "descending DC start");
  near(descending.at("samples").back().at("sweep").get<double>(), 0.0, 1e-12, "descending DC stop");

  auto injected = ac_deck();
  injected["netlist"] = ".title test\n.control\nquit\n.endc\n.ac dec 2 1 100\n.end\n";
  must_throw([&] { (void)scadagent::solveSweep(injected, executable, root / "ac"); },
             "control injection must be rejected");
  auto oversized = ac_deck();
  oversized["sweep"]["points"] = 10001;
  must_throw([&] { (void)scadagent::solveSweep(oversized, executable, root / "ac"); },
             "oversized AC sweep must be rejected");
  std::filesystem::remove_all(root);
  return 0;
}
