#include "../agent.h"
#include "../eda/project.h"
#include "../layerchange/layerchange.h"

#include <cassert>
#include <exception>
#include <filesystem>
#include <fstream>
#include <string>

namespace {
using scadagent::Json;

Json makeProject(int layers)
{
  namespace fs = std::filesystem;
  const auto path = fs::path(__FILE__).parent_path().parent_path() / "examples" / "eda-create.json";
  std::ifstream input(path);
  Json request = Json::parse(input);
  request["design"]["board"]["layers"] = layers;
  return scadagent::eda::execute(request).at("project");
}

Json request(const Json& project, const std::string& action = "preview")
{
  return {{"action", action},
          {"project", project},
          {"expectedRevision", 0},
          {"id", "t2"},
          {"net", "mid"},
          {"width", 0.6},
          {"points", Json::array({{22, 15}, {24, 20}, {27, 15}})},
          {"viaIndex", 1},
          {"layer", 1},
          {"toLayer", 4},
          {"diameter", 1.2},
          {"drill", 0.6}};
}

template <typename Function>
bool rejects(Function&& function)
{
  try {
    function();
  } catch (const std::exception&) {
    return true;
  }
  return false;
}
}  // namespace

int main()
{
  using scadagent::Json;
  using scadagent::eda::layerchange;
  const auto project = makeProject(4);
  const auto preview = layerchange(request(project));
  assert(preview.at("valid") == true);
  assert(preview.at("project") == project);
  assert(preview.at("changes").size() == 3);
  assert(preview.at("traces").size() == 2);
  assert(preview.at("traces")[0].at("layer") == 1);
  assert(preview.at("traces")[0].at("points").size() == 2);
  assert(preview.at("traces")[1].at("layer") == 4);
  assert(preview.at("traces")[1].at("points")[0] == Json({24, 20}));
  assert(preview.at("via").at("x") == 24);
  assert(preview.at("via").at("drill") == 0.6);
  auto span = request(project);
  span["kind"] = "blind";
  assert(rejects([&] { (void)layerchange(span); }));
  span["toLayer"] = 2;
  const auto blind = layerchange(span).at("via");
  assert(blind.at("fromLayer") == 1 && blind.at("toLayer") == 2);
  span["kind"] = "buried";
  assert(rejects([&] { (void)layerchange(span); }));
  span["layer"] = 3;
  const auto buried = layerchange(span).at("via");
  assert(buried.at("fromLayer") == 2 && buried.at("toLayer") == 3);

  const auto applied = layerchange(request(project, "apply"));
  assert(applied.at("revision") == 1);
  assert(applied.at("design").at("board").at("traces").size() == 4);
  assert(applied.at("design").at("board").at("vias").size() == 1);
  const auto& traces = applied.at("design").at("board").at("traces");
  assert(traces[1] == preview.at("traces")[0]);
  assert(traces[3] == preview.at("traces")[1]);
  assert(traces[0] == project.at("origin").at("board").at("traces")[0]);
  assert(traces[2] == project.at("origin").at("board").at("traces")[2]);

  assert(rejects([&] { (void)layerchange(request(makeProject(1))); }));
  auto invalid = request(project);
  invalid["drill"] = 1.2;
  assert(rejects([&] { (void)layerchange(invalid); }));
  invalid = request(project);
  invalid["viaIndex"] = 0;
  assert(rejects([&] { (void)layerchange(invalid); }));
  invalid = request(project);
  invalid["viaIndex"] = -1;
  assert(rejects([&] { (void)layerchange(invalid); }));
  invalid = request(project);
  invalid["toLayer"] = 5;
  assert(rejects([&] { (void)layerchange(invalid); }));
  invalid = request(project);
  invalid["viaId"] = "t2";
  assert(rejects([&] { (void)layerchange(invalid); }));
  return 0;
}
