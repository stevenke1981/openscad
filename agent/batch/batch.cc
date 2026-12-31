#include "batch.h"

#include <cstddef>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>
#include "agent.h"

namespace scadagent {
// One process and one schema validation cache. Reopen each requested input to
// preserve normal file and revision semantics. Never run publication tools.
Json evaluateBatch(Session& session, const Json& requests)
{
  if (!requests.is_array() || requests.empty() || requests.size() > 64)
    throw std::invalid_argument("batch requires 1 to 64 requests");
  Json results = Json::array();
  std::size_t remaining = 4uz * 1024 * 1024;
  bool valid = true;
  for (const auto& item : requests) {
    try {
      const auto name = item.at("name").get<std::string>();
      const auto& args = item.at("arguments");
      if (!args.is_object() || item.size() != 2 || args.contains("output"))
        throw std::invalid_argument("Use name and arguments without output");
      const auto action = args.value("action", "");
      const bool read =
        name == "field" || (name == "bsim" && action == "inspect") || name == "impedance" ||
        name == "device" || name == "subckt" ||
        (name == "eda" && (action == "inspect" || action == "solve" || action == "netlist")) ||
        ((name == "copper" || name == "assembly" || name == "precision") &&
         (action == "inspect" || action == "list")) ||
        ((name == "pairroute" || name == "meander" || name == "reroute" || name == "shove" ||
          name == "boardroute" || name == "dense" || name == "delay") &&
         action == "preview");
      if (!read) throw std::invalid_argument("Use a supported read-only analysis or route preview");
      auto result = session.call(name, args);
      const auto bytes = result.dump().size();
      if (bytes > remaining) throw std::invalid_argument("Reduce batch output below 4 MiB");
      remaining -= bytes;
      valid = valid && result.value("valid", true);
      results.push_back(std::move(result));
    } catch (const std::exception& error) {
      throw std::invalid_argument("batch[" + std::to_string(results.size()) + "]: " + error.what());
    }
  }
  return {{"valid", valid}, {"results", std::move(results)}};
}
}  // namespace scadagent
