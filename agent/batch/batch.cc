#include "batch.h"
#include "project_input.h"

#include <cstddef>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>
#include "agent.h"

namespace scadagent {
// Hardware probes, files, revisioned commands, and external processes must run again.
bool repeatableAnalysis(const Json& item)
{
  const auto& args = item.at("arguments");
  if (args.contains("path") || args.contains("output") || args.contains("libraryPath") ||
      args.contains("housingPath"))
    return false;
  const auto& name = item.at("name").get_ref<const std::string&>();
  if (name == "sparsefem") return args.value("backend", "cpu") == "cpu";
  if (name == "boardem" && args.value("method", "") == "sparsefem")
    return args.at("simulation").value("backend", "cpu") == "cpu";
  return name == "filterboard" || name == "wholeboard" || name == "cam" || name == "bga" ||
         name == "bsimdc" || name == "foundry" || name == "dfm" || name == "x2" ||
         name == "globalroute" || name == "compact" || name == "maxwell" || name == "mos" ||
         name == "fdtd" || name == "fem" || name == "planes" || name == "process" || name == "fanout" ||
         name == "zones" || name == "field" || name == "impedance" ||
         (name == "boardem" && args.value("method", "") != "gpufdtd");
}
// One process and one schema validation cache. Reopen each requested input to
// preserve normal file and revision semantics. Never run publication tools.
Json evaluateBatch(Session& session, const Json& requests)
{
  if (!requests.is_array() || requests.empty() || requests.size() > 64)
    throw std::invalid_argument("batch requires 1 to 64 requests");
  Json results = Json::array();
  std::size_t remaining = 4uz * 1024 * 1024;
  bool valid = true;
  // Retain only one pure EDA result within this frame. Check the complete
  // bytes on every open so a replaced file never hits a timestamp cache.
  std::string lastBytes, lastAction, inlineKey;
  std::size_t inlineIndex = 0, inlineSize = 0;
  std::size_t lastIndex = 0, lastSize = 0;
  for (const auto& item : requests) {
    try {
      const auto name = item.at("name").get<std::string>();
      const auto& args = item.at("arguments");
      if (!args.is_object() || item.size() != 2 || args.contains("output"))
        throw std::invalid_argument("Use name and arguments without output");
      const auto action = args.value("action", "");
      const bool read =
        name == "powerboard" || name == "partition" || name == "multigpu" || name == "filterboard" ||
        name == "wholeboard" || name == "cam" || name == "bga" || name == "bsimdc" ||
        name == "foundry" || name == "dfm" || name == "x2" || name == "globalroute" ||
        name == "gpufdtd" || name == "sparsefem" || name == "fdtd" || name == "fem" ||
        name == "boardem" || name == "mos" || name == "process" || name == "fanout" ||
        name == "planes" || name == "zones" || name == "maxwell" || name == "escape" ||
        name == "compact" || name == "pdk" ||
        ((name == "motion" || name == "ecadfit" || name == "stackup" || name == "finish") &&
         action == "inspect") ||
        name == "field" || (name == "bsim" && action == "inspect") || name == "impedance" ||
        name == "device" || name == "subckt" ||
        (name == "eda" && (action == "inspect" || action == "solve" || action == "netlist")) ||
        ((name == "copper" || name == "assembly" || name == "precision") &&
         (action == "inspect" || action == "list")) ||
        ((name == "pairroute" || name == "meander" || name == "reroute" || name == "shove" ||
          name == "boardroute" || name == "hdi" || name == "dense" || name == "delay") &&
         action == "preview");
      if (!read) throw std::invalid_argument("Use a supported read-only analysis or route preview");
      Json result;
      std::size_t bytes = 0;
      if (name == "eda" && args.size() == 2 && args.contains("path")) {
        auto source = projectBytes(session, args.at("path"));
        if (action == lastAction && source == lastBytes) {
          bytes = lastSize;
          result = results.at(lastIndex);
        } else {
          result = session.call(name, {{"action", action}, {"project", parseProject(source)}});
          bytes = result.dump().size();
          lastBytes = std::move(source);
          lastAction = action;
          lastIndex = results.size();
          lastSize = bytes;
        }
      } else {
        // Cache one pure inline analysis within a frame. A serialized key
        // distinguishes floating-point and integer inputs for schema validation.
        const bool pure = requests.size() > 1 && repeatableAnalysis(item);
        auto key = pure ? item.dump() : std::string{};
        if (pure && key == inlineKey) {
          result = results.at(inlineIndex);
          bytes = inlineSize;
        } else {
          result = session.call(name, args);
          bytes = result.dump().size();
          if (pure && result.value("valid", true)) {
            inlineKey = std::move(key);
            inlineIndex = results.size();
            inlineSize = bytes;
          }
        }
      }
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
