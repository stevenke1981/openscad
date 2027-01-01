#include "agent.h"
#include "batch/stream.h"
#include <array>
#include <string>
#include <system_error>
#include <exception>
#include <filesystem>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace scadagent {
namespace {
Json parseInput(std::istream& input, bool deck = false)
{
  std::string bytes;
  std::array<char, 16384> block;
  while (input) {
    input.read(block.data(), block.size());
    const auto n = static_cast<std::size_t>(input.gcount());
    if (bytes.size() + n > 1024uz * 1024) throw std::invalid_argument("Input exceeds 1 MiB");
    bytes.append(block.data(), n);
  }
  if (input.bad()) throw std::runtime_error("Failed to read input");
  if (deck) return {{"netlist", bytes}};
  return Json::parse(bytes, [](int depth, Json::parse_event_t, Json&) {
    if (depth > 64) throw std::invalid_argument("JSON nesting exceeds 64 levels");
    return true;
  });
}

fs::path program(const char *variable, const std::string& name)
{
  if (const char *env = std::getenv(variable); env && *env) return env;
  const auto *path = std::getenv("PATH");
  if (!path) return {};
#ifdef _WIN32
  constexpr char separator = ';';
#else
  constexpr char separator = ':';
#endif
  std::istringstream paths(path);
  std::string base;
  while (std::getline(paths, base, separator)) {
    std::error_code error;
    auto candidate = fs::path(base) / name;
    if (candidate.is_absolute() && fs::is_regular_file(candidate, error)) return candidate;
  }
  return {};
}

// Windows narrow argv loses characters outside the active code page. Keep path
// arguments native and convert inline JSON to UTF-8 before parsing.
std::string utf8(const fs::path::value_type *arg)
{
#ifdef _WIN32
  const auto bytes = fs::path(arg).u8string();
  return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
#else
  return arg;
#endif
}

int run(int argc, fs::path::value_type **argv)
{
  std::cin.tie(nullptr);
  fs::path root = fs::current_path();
  fs::path renderer, ngspice;
#ifdef _WIN32
  constexpr auto renderName = "openscad.exe", spiceName = "ngspice_con.exe";
#else
  constexpr auto renderName = "openscad", spiceName = "ngspice";
#endif
  std::string command;
  std::string output;
  Json args = Json::object();
  bool supplied = false;
  for (int i = 1; i < argc; ++i) {
    const auto arg = utf8(argv[i]);
    const auto next = [&]() {
      if (++i == argc) throw std::invalid_argument("Missing value for " + arg);
      return argv[i];
    };
    if (arg == "--root") root = next();
    else if (arg == "--openscad") renderer = next();
    else if (arg == "--ngspice") ngspice = next();
    else if (arg == "--output") output = utf8(next());
    else if (arg == "--input") {
      if (supplied) throw std::invalid_argument("Only one JSON payload is allowed");
      supplied = true;
      const fs::path file = next();
      if (file == "-") args = parseInput(std::cin);
      else {
        std::ifstream data(file, std::ios::binary);
        if (!data) throw std::invalid_argument("Cannot open --input file");
        const auto ext = file.extension();
        args = parseInput(data, ext == ".cir" || ext == ".sp" || ext == ".spice" || ext == ".lib" ||
                                  ext == ".sub" || ext == ".mod");
      }
    } else if (command.empty()) {
      command = arg == "--help" || arg == "-h" ? "help" : arg;
    } else if (!supplied) {
      std::istringstream data(arg);
      args = parseInput(data);
      supplied = true;
    } else throw std::invalid_argument("Unexpected argument. Run openscad-agent help");
  }
  if (command.empty()) command = "help";
  if (command == "subckt" && args.size() == 1 && args.contains("netlist"))
    args = {{"action", "inspect"}, {"text", args.at("netlist")}};
  if (command == "bsim" && args.size() == 1 && args.contains("netlist"))
    args = {{"action", "inspect"}, {"model", {{"card", args.at("netlist")}}}};
  // Avoid probing every directory on PATH for local, in-memory operations.
  const bool full = command == "doctor" || command == "mcp";
  if (renderer.empty() &&
      (full || command == "render" || command == "drawing" ||
       (command == "eda" && (output.ends_with(".glb") ||
                             (args.contains("output") && args.at("output").is_string() &&
                              args.at("output").get_ref<const std::string&>().ends_with(".glb"))))))
    renderer = program("OPENSCAD_BIN", renderName);
  if (ngspice.empty() && (full || command == "spice" || command == "bsim"))
    ngspice = program("NGSPICE_BIN", spiceName);
  Session session(root, renderer, ngspice);
  if (command == "stream") {
    if (supplied || !output.empty())
      throw std::invalid_argument("stream requires exclusive use of stdio");
    return streamBatches(std::cin, std::cout, session);
  }
  if (command == "mcp") {
    if (supplied || !output.empty()) throw std::invalid_argument("mcp requires exclusive use of stdio");
    return serve(std::cin, std::cout, session);
  }
  if (!args.is_object()) throw std::invalid_argument("Expected a JSON object");
  if (!output.empty()) {
    if (args.contains("output")) throw std::invalid_argument("Duplicate output");
    args["output"] = output;
  }
  const auto result = session.call(command, args);
  std::cout << result.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
  if (command == "doctor" && !result.at("ok").get<bool>()) return 2;
  if (command == "component" && !result.value("valid", true)) return 3;
  if ((command == "powerboard" || command == "filterboard" || command == "partition" ||
       command == "wholeboard" || command == "cam" || command == "bga" || command == "multigpu" ||
       command == "motion" || command == "gpufdtd" || command == "sparsefem" || command == "bsimdc" ||
       command == "foundry" || command == "globalroute" || command == "x2" || command == "dfm" ||
       command == "ecadfit" || command == "fdtd" || command == "fem" || command == "boardem" ||
       command == "mos" || command == "process" || command == "fanout" || command == "planes" ||
       command == "finish" || command == "stackup" || command == "hdi" || command == "zones" ||
       command == "escape" || command == "dense" || command == "delay" || command == "field" ||
       command == "copper" || command == "eda" || command == "routing" || command == "editor" ||
       command == "mechanical" || command == "studio" || command == "live" || command == "shove" ||
       command == "layerchange" || command == "autoroute" || command == "boardroute" ||
       command == "diffpair" || command == "precision" || command == "assembly" ||
       command == "pairroute" || command == "meander" || command == "reroute" ||
       command == "impedance" || command == "batch") &&
      !result.value("valid", true))
    return 3;
  if ((command == "pcb" || command == "drc" || command == "erc") && !result.at("valid").get<bool>())
    return 3;
  return 0;
}
}  // namespace
}  // namespace scadagent

#ifdef _WIN32
extern "C" int wmain(int argc, wchar_t **argv)
#else
int main(int argc, char **argv)
#endif
{
  try {
    return scadagent::run(argc, argv);
  } catch (const std::exception& error) {
    using scadagent::Json;
    std::cerr << Json{{"error", error.what()}}.dump(-1, ' ', false, Json::error_handler_t::replace)
              << '\n';
    return 1;
  }
}
