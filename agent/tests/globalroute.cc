#include "agent.h"
#include "../globalroute/globalroute.h"

#include <cassert>
#include <cmath>
#include <cstddef>
#include <exception>
#include <fstream>

int main()
{
  using scadagent::Json;
  using scadagent::eda::globalroute;
  const auto examplePath =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "globalroute.json";
  std::ifstream input(examplePath);
  assert(input.good());
  const Json request = Json::parse(input);
  const Json result = globalroute(request);
  assert(result.at("valid") == true);
  assert(result.at("report").at("passesTried") == request.at("maxRipupPasses"));
  assert(result.at("report").at("successfulCandidates").size() == request.at("maxRipupPasses"));
  assert(result.at("report").at("distinctCandidateRoutes").get<std::size_t>() >= 2);
  assert(!result.at("traces").empty());
  assert(!result.at("vias").empty());
  assert(result.at("report").at("endpointLayersConnected") == true);
  assert(result.at("violations").empty());
  assert(result.at("report").at("connections").size() == 3);

  const auto& board = result.at("board");
  bool sigTopTrace = false, sigBottomVia = false, clkTopTrace = false, layerTopTrace = false;
  for (const auto& trace : board.at("traces")) {
    const auto& points = trace.at("points");
    const auto near = [](const Json& point, double x, double y) {
      return std::abs(point.at(0).get<double>() - x) < 1e-8 &&
             std::abs(point.at(1).get<double>() - y) < 1e-8;
    };
    if (trace.at("net") == "SIG" && trace.at("layer") == 1 &&
        (near(points.front(), 1, 6) || near(points.back(), 1, 6)))
      sigTopTrace = true;
    if (trace.at("net") == "LAYERED" && trace.at("layer") == 1 &&
        (near(points.front(), 1, 11) || near(points.back(), 1, 11)))
      layerTopTrace = true;
    if (trace.at("net") == "CLK" && trace.at("layer") == 1) clkTopTrace = true;
  }
  for (const auto& via : board.at("vias"))
    if (via.at("net") == "SIG" && via.at("toLayer") == 4 && via.at("x") == 11 && via.at("y") == 6)
      sigBottomVia = true;
  assert(sigTopTrace && sigBottomVia && clkTopTrace && layerTopTrace);

  const auto rejects = [](const Json& args) {
    try {
      (void)globalroute(args);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  auto bad = request;
  bad["connections"][0]["net"] = "WRONG";
  assert(rejects(bad));
  bad = request;
  bad["board"]["layers"] = 9;
  assert(rejects(bad));
  bad = request;
  bad["board"]["layers"] = 3;
  assert(rejects(bad));
  bad = request;
  bad["board"]["traces"].push_back({{"id", "gr_sig_link_t0"},
                                    {"net", "OTHER"},
                                    {"width", 0.3},
                                    {"layer", 1},
                                    {"points", {{2, 2}, {3, 2}}}});
  assert(rejects(bad));
  bad = request;
  bad["searchBudget"] = 1;
  const auto bounded = globalroute(bad);
  assert(bounded.at("valid") == false);
  assert(!bounded.at("report").at("failures").empty());
}
