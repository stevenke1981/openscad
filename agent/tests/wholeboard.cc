#include "../wholeboard/wholeboard.h"

#include <cassert>
#include <cmath>
#include <fstream>
#include "agent.h"
#include <stdexcept>

namespace {
bool throws(const scadagent::Json& args)
{
  try {
    (void)scadagent::eda::wholeboard(args);
    return false;
  } catch (const std::invalid_argument&) {
    return true;
  }
}
}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::wholeboard;
  const auto examplePath =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "wholeboard.json";
  std::ifstream input(examplePath);
  assert(input.good());
  const Json request = Json::parse(input);
  const Json result = wholeboard(request);
  assert(result.at("valid") == true);
  assert(result.at("report").at("rolledBack") == false);
  assert(result.at("report").at("derivedConnections").size() == 1);
  assert(result.at("changes").at("removed").size() == 1);
  assert(result.at("changes").at("removed")[0].at("id") == "replace_n");
  assert(result.at("changes").at("addedTraces").size() > 0);
  assert(result.at("violations").empty());
  assert(result.at("board").at("traces").size() >= 3);
  bool kept = false, locked = false, replaced = false, detoured = false;
  for (const auto& trace : result.at("board").at("traces")) {
    if (trace.at("id") == "keep_n") kept = trace == request.at("board").at("traces")[0];
    if (trace.at("id") == "locked_k") locked = trace == request.at("board").at("traces")[2];
    if (trace.at("id") == "replace_n") replaced = true;
    if (trace.at("net") == "N")
      for (const auto& point : trace.at("points"))
        if (std::abs(point.at(1).get<double>() - 5.0) > 1e-6) detoured = true;
  }
  assert(kept && locked && !replaced && detoured);
  assert(result == wholeboard(request));

  auto failed = request;
  failed["searchBudget"] = 1;
  const Json rollback = wholeboard(failed);
  assert(rollback.at("valid") == false);
  assert(rollback.at("report").at("rolledBack") == true);
  assert(rollback.at("board") == request.at("board"));
  assert(rollback.at("changes").at("removed").empty());

  auto bad = request;
  bad["locked"].push_back("replace_n");
  assert(throws(bad));
  bad = request;
  bad["ripup"].push_back("missing");
  assert(throws(bad));
  bad = request;
  bad["locked"].push_back("missing");
  assert(throws(bad));
}
