#include "agent.h"
#include "spice/spice.h"
#include "agent_process.h"
#include "advanced/solver.h"

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <ios>
#include <istream>
#include <locale>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace scadagent {
namespace {
constexpr auto maxRawBytes = 16uz * 1024 * 1024;
constexpr auto maxValues = 250000uz;

std::string field(std::istream& input, const std::string& label)
{
  std::string line;
  while (std::getline(input, line)) {
    if (line.ends_with('\r')) line.pop_back();
    if (line.starts_with(label)) {
      const auto start = line.find_first_not_of(" \t", label.size());
      return start == std::string::npos ? "" : line.substr(start);
    }
  }
  throw std::runtime_error("Missing ngspice raw field " + label);
}

std::size_t count(std::istream& input, const std::string& label, std::size_t limit)
{
  const auto text = field(input, label);
  std::size_t n = 0;
  std::istringstream data(text);
  if (!(data >> n) || n == 0 || n > limit)
    throw std::runtime_error("Invalid or excessive ngspice " + label);
  return n;
}

struct Column {
  std::string name;
  std::string type;
};

// Preserve the adaptive ngspice time grid instead of resampling.
Json readPlot(std::istream& input, const Json& deck, const Json& circuit)
{
  input.imbue(std::locale::classic());
  const bool transient = deck.at("analysis") == "tran";
  const auto plot = field(input, "Plotname:");
  if (plot != (transient ? "Transient Analysis" : "Operating Point") || field(input, "Flags:") != "real")
    throw std::runtime_error("Unexpected ngspice plot or flags");
  const auto cols = count(input, "No. Variables:", 2048);
  const auto rows = count(input, "No. Points:", maxValues / cols);
  if (!transient && rows != 1) throw std::runtime_error("Expected a single operating point");
  field(input, "Variables:");
  std::vector<Column> columns(cols);
  for (std::size_t i = 0; i < cols; ++i) {
    std::string line;
    std::getline(input, line);
    std::istringstream header(line);
    auto& col = columns[i];
    std::size_t index = 0;
    if (!(header >> index >> col.name >> col.type) || index != i || col.name.size() > 256)
      throw std::runtime_error("Invalid ngspice column");
    if (i == 0 && transient && col.type == "time") continue;
    if ((col.type == "voltage" && col.name.starts_with("v(")) ||
        (col.type == "current" && col.name.starts_with("i("))) {
      if (col.name.size() < 4 || !col.name.ends_with(')'))
        throw std::runtime_error("Invalid vector name");
      col.name = col.name.substr(2, col.name.size() - 3);
    } else throw std::runtime_error("Unsupported ngspice vector " + col.name);
  }
  if (transient && columns.front().type != "time")
    throw std::runtime_error("Missing transient time scale");
  field(input, "Values:");
  Json samples = Json::array();
  Json result{{"analysis", deck.at("analysis")}, {"backend", "ngspice"}};
  double time = -1.0;
  for (std::size_t row = 0; row < rows; ++row) {
    std::size_t index = 0;
    if (!(input >> index) || index != row) throw std::runtime_error("Incomplete ngspice output");
    Json volts{{"0", 0.0}};
    Json amps = Json::object();
    for (const auto& col : columns) {
      double value = 0;
      if (!(input >> value) || !std::isfinite(value))
        throw std::runtime_error("Missing or non-finite ngspice value");
      if (col.type == "time") {
        if (value < 0 || value <= time) throw std::runtime_error("Invalid ngspice sample time");
        time = value;
      } else if (col.type == "voltage") volts[col.name] = value;
      else amps[col.name] = value;
    }
    if (row + 1 == rows) {
      result["voltages"] = volts;
      result["currents"] = amps;
    }
    if (transient)
      samples.push_back({{"time", time}, {"voltages", std::move(volts)}, {"currents", std::move(amps)}});
  }
  if (transient) {
    const double stop = circuit.at("step").get<double>() * circuit.at("steps").get<double>();
    if (time < stop * (1 - 1e-7))
      throw std::runtime_error("ngspice terminated before the requested stop time");
    result["samples"] = std::move(samples);
  }
  return result;
}
}  // namespace

Json spice(const Json& circuit, const fs::path& executable, const fs::path& directory)
{
  if (executable.empty() || !fs::is_regular_file(executable))
    throw std::runtime_error("Set --ngspice or NGSPICE_BIN to the ngspice console executable");
  const auto deck = netlist(circuit);
  if (deck.at("analysis") == "ac" || deck.at("analysis") == "dc")
    return solveSweep(deck, executable, directory);
  const auto source = directory / "simulation.cir";
  const auto raw = directory / "plot.raw";
  if (fs::exists(source) || fs::exists(raw))
    throw std::runtime_error("Expected a fresh SPICE work directory");
  std::ofstream stream(source, std::ios::binary);
  stream << deck.at("netlist").get_ref<const std::string&>();
  stream.close();
  if (!stream) throw std::runtime_error("Failed to write the SPICE deck");
  const auto log = runNgspice(executable, source, raw).at("diagnostics").get<std::string>();
  if (!fs::is_regular_file(raw) || log.contains("Error:") || log.contains("simulation(s) aborted") ||
      log.contains("singular matrix"))
    throw std::runtime_error("ngspice failed to solve the circuit: " + log.substr(0, 2048));
  if (fs::file_size(raw) > maxRawBytes)
    throw std::runtime_error("ngspice plot exceeds 16 MiB. Reduce time span or node count");
  std::ifstream input(raw);
  auto result = readPlot(input, deck, circuit);
  if (log.contains("Warning:")) result["diagnostics"] = log.substr(0, 2048);
  return result;
}
}  // namespace scadagent
