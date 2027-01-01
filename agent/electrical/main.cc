#include "electrical/electrical.h"

#include "agent.h"

#include <cstddef>
#include <exception>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <string_view>

// Exit codes follow openscad-agent: 0 success, 1 rejected request, 3 findings in the report.
int main(int argc, char **argv)
{
  try {
    if (argc == 2 && (std::string_view(argv[1]) == "--help" || std::string_view(argv[1]) == "help")) {
      std::cout << "openscad-electrical < request.json\n"
                   "Actions: create inspect preview apply undo redo schematic netlist solve csv waveform\n"
                   "Requests and results are those of the EDA tool in EDA.md, with an inline project.\n";
      return 0;
    }
    if (argc != 1) throw std::invalid_argument("Send one JSON request on stdin. See --help");
    constexpr std::size_t limit = 1024uz * 1024;
    std::string text;
    char buffer[65536];
    while (std::cin.read(buffer, sizeof buffer) || std::cin.gcount() > 0) {
      text.append(buffer, static_cast<std::size_t>(std::cin.gcount()));
      if (text.size() > limit) throw std::invalid_argument("Request exceeds 1 MiB");
    }
    const auto result = scadagent::electrical::execute(scadagent::Json::parse(text));
    std::cout << result.dump(2) << '\n';
    return result.value("valid", true) ? 0 : 3;
  } catch (const std::exception& error) {
    std::cerr << scadagent::Json{{"error", error.what()}}.dump() << '\n';
    return 1;
  }
}
