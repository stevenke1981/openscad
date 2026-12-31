#include "../bga/bga.h"

#include <cassert>
#include <cstddef>
#include <exception>
#include <fstream>
#include <string>
#include "agent.h"
#include <utility>

namespace {
scadagent::Json largeRequest()
{
  using scadagent::Json;
  Json nets = Json::array();
  for (int row = 0; row < 32; ++row)
    for (int col = 0; col < 32; ++col)
      nets.push_back({{"row", row}, {"col", col}, {"net", "N" + std::to_string(row * 32 + col)}});
  return {{"board",
           {{"width", 36},
            {"height", 36},
            {"thickness", 1.6},
            {"clearance", 0.08},
            {"layers", 4},
            {"pads", Json::array()},
            {"traces", Json::array()},
            {"vias", Json::array()}}},
          {"bga",
           {{"name", "U1"},
            {"origin", {5, 5}},
            {"rows", 32},
            {"cols", 32},
            {"pitch", 0.8},
            {"padDiameter", 0.25},
            {"nets", std::move(nets)}}},
          {"via", {{"diameter", 0.2}, {"drill", 0.1}}},
          {"traceWidth", 0.12},
          {"escapeRadius", 0.45},
          {"maxCandidates", 8}};
}

bool rejects(const scadagent::Json& request)
{
  try {
    (void)scadagent::eda::bga(request);
    return false;
  } catch (const std::exception&) {
    return true;
  }
}
}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::bga;
  const auto examplePath =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "bga.json";
  std::ifstream input(examplePath);
  assert(input.good());
  const Json small = bga(Json::parse(input));
  assert(small.at("valid") == true);
  assert(small.at("summary").at("mappedPads") == 16);
  assert(small.at("traces").size() == 16);
  assert(small.at("vias").size() == 32);
  assert(small.at("violations").empty());

  const Json large = bga(largeRequest());
  assert(large.at("valid") == true);
  assert(large.at("summary").at("mappedPads") == 1024);
  assert(large.at("traces").size() == 1024);
  assert(large.at("vias").size() == 2048);
  assert(large.at("violations").empty());
  assert(large.at("board").at("pads").size() == 1024);
  assert(large.at("board").at("traces").size() == 1024);
  assert(large.at("board").at("vias").size() == 2048);
  for (const auto& trace : large.at("traces")) {
    assert(trace.at("points").size() == 2);
    const auto& padName = trace.at("id").get<std::string>();
    assert(padName.starts_with("U1_dogbone_"));
  }
  for (std::size_t i = 0; i < large.at("vias").size(); i += 2) {
    const auto& first = large.at("vias")[i];
    const auto& second = large.at("vias")[i + 1];
    assert(first.at("kind") == "blind" && second.at("kind") == "buried");
    assert(first.at("x") == second.at("x") && first.at("y") == second.at("y"));
    assert(first.at("fromLayer") == 1 && first.at("toLayer") == 2);
    assert(second.at("fromLayer") == 2 && second.at("toLayer") == 3);
  }

  auto bad = largeRequest();
  bad["bga"]["nets"][1]["row"] = 99;
  assert(rejects(bad));
  bad = largeRequest();
  bad["bga"]["nets"].push_back({{"row", 0}, {"col", 0}, {"net", "DUP"}});
  assert(rejects(bad));
  bad = largeRequest();
  bad["board"]["layers"] = 2;
  assert(rejects(bad));
  bad = largeRequest();
  bad["escapeRadius"] = 0.1;
  assert(rejects(bad));
  bad = largeRequest();
  bad["bga"]["nets"].push_back({{"row", 0}, {"col", 0}, {"net", "OVER_CAP"}});
  assert(rejects(bad));
}
