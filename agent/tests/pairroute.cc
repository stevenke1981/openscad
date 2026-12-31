#include "../eda/project.h"
#include "agent.h"
#include "../pairroute/pairroute.h"

#include <cassert>
#include <exception>
#include <fstream>

int main()
{
  using scadagent::Json;
  using scadagent::eda::execute;
  using scadagent::eda::pairroute;

  const auto examplePath =
    std::filesystem::path(__FILE__).parent_path().parent_path() / "examples" / "pairroute.json";
  std::ifstream input(examplePath);
  assert(input.good());
  Json request = Json::parse(input);
  const auto initial = execute({{"action", "inspect"}, {"project", request.at("project")}});
  assert(initial.at("revision") == 0);
  assert(initial.at("design").at("board").at("layers") == 4);

  const auto preview = pairroute(request);
  assert(preview.at("valid") == true);
  assert(preview.at("revision") == 0);
  assert(preview.at("changes").size() == 6);
  assert(preview.at("metrics").at("vias") == 2);
  assert(preview.at("metrics").at("verticalLength").get<double>() > 1.0);
  assert(preview.at("metrics").at("skew").get<double>() <= 0.001);
  assert(preview.at("metrics").at("gap").get<double>() + 1e-6 >= 2.04);
  assert(preview.at("metrics").at("viaGap").get<double>() > 0.2);
  assert(preview.at("metrics").at("viaGap").get<double>() < 2.04);

  request["action"] = "apply";
  const auto applied = pairroute(request);
  assert(applied.at("valid") == true);
  assert(applied.at("revision") == 1);
  assert(applied.at("report").at("drc").at("valid") == true);
  const auto& traces = applied.at("design").at("board").at("traces");
  const auto& vias = applied.at("design").at("board").at("vias");
  assert(traces.size() == 4);
  assert(vias.size() == 2);
  for (const auto& via : vias) {
    assert(via.at("diameter") == 0.6);
    assert(via.at("drill") == 0.2);
  }

  const auto rejects = [](const Json& args) {
    try {
      (void)pairroute(args);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  auto bad = request;
  assert(preview.at("impedance").size() == 2);
  assert(preview.at("impedance")[0].at("ohms") > 100 && preview.at("impedance")[1].at("ohms") < 100);
  bad["impedance"][1]["target"] = 90;
  assert(rejects(bad));
  bad = request;
  bad["impedance"].erase(0);
  assert(rejects(bad));
  bad = request;
  bad["expectedRevision"] = 1;
  assert(rejects(bad));
  bad = request;
  bad["negative"]["net"] = "pos";
  assert(rejects(bad));
  bad = request;
  bad["gap"] = 1.0;
  assert(rejects(bad));
  bad = request;
  bad["transitions"][0]["index"] = 3;
  assert(rejects(bad));
  bad = request;
  bad["transitions"][0]["index"] = 100;
  assert(rejects(bad));
  bad = request;
  bad["diameter"] = 2.5;
  assert(rejects(bad));
  bad = request;
  bad["layer"] = 5;
  assert(rejects(bad));

  bad = request;
  bad["project"]["origin"]["board"]["traces"].push_back(
    {{"id", "dp_p_s1"}, {"net", "pos"}, {"width", 0.4}, {"layer", 1}, {"points", {{1, 1}, {2, 1}}}});
  assert(rejects(bad));
  bad = request;
  bad["project"]["origin"]["board"]["vias"].push_back(
    {{"id", "dp_p_v1"}, {"net", "pos"}, {"x", 1}, {"y", 1}, {"diameter", 0.6}, {"drill", 0.2}});
  assert(rejects(bad));
}
