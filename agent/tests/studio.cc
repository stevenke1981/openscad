#include "studio/studio.h"
#include "agent.h"
#include <cassert>
#include <cmath>
#include <exception>
#include <string>

int main()
{
  using namespace scadagent;
  const auto run = [](const std::string& name, const Json& args) {
    return studio::dispatch({{"tool", name}, {"arguments", args}});
  };
  const auto reject = [&](const std::string& name, const Json& args) {
    try {
      run(name, args);
    } catch (const std::exception&) {
      return;
    }
    assert(false);
  };
  const auto state = run("studio", Json::object());
  const auto& file = state.at("project");
  assert(studio::page().contains("EDA Studio"));
  assert(state.at("valid") == true);
  reject("write", Json::object());
  reject("studio", {{"path", "test.json"}});
  const auto board = run("routing", {{"action", "view"}, {"project", file}}).at("board");
  assert(board.at("pads").size() == 6);
  Json route{{"action", "preview"},
             {"project", file},
             {"expectedRevision", 0},
             {"id", "t2"},
             {"net", "mid"},
             {"width", 0.5},
             {"points", {{22, 15}, {25, 17}, {27, 15}}},
             {"mode", "45"}};
  auto preview = run("routing", route);
  assert(preview.at("valid") == true && preview.at("project") == file);
  route["action"] = "apply";
  auto next = run("routing", route);
  assert(next.at("revision") == 1);
  route["project"] = next.at("project");
  reject("routing", route);
  route["expectedRevision"] = 1;
  route["width"] = 0.1;
  reject("routing", route);
  const auto restored =
    run("eda", {{"action", "undo"}, {"project", next.at("project")}, {"expectedRevision", 1}});
  assert(restored.at("design") == state.at("design"));
  const auto item = Json::parse(R"({"op":"move","collection":"parts","id":"upper","x":200,"y":20})");
  const Json request{{"action", "apply"},
                     {"project", file},
                     {"expectedRevision", 0},
                     {"operations", Json::array({item})}};
  const auto edit = run("editor", request);
  assert(edit.at("report").at("nets") == state.at("report").at("nets"));
  auto circuit = edit.at("report").at("components");
  const auto reading = run("nonlinear", {{"components", circuit}});
  assert(std::abs(reading.at("samples")[0].at("voltages").at("mid").get<double>() - 2.5) < 1e-9);
  circuit.push_back({{"type", "D"}, {"name", "D1"}, {"a", "mid"}, {"b", "0"}, {"is", 1e-12}});
  const auto diode = run("nonlinear", {{"components", circuit}});
  assert(std::abs(diode.at("samples")[0].at("voltages").at("mid").get<double>() - 0.571) < 0.002);
  reject("nonlinear", {{"components", circuit}, {"iterations", 1}});
  assert(!run("catalog", {{"action", "list"}}).at("components").empty());
  assert(run("mechanical", {{"action", "status"}}).contains("available"));
}
