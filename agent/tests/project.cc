#include "agent.h"
#include "eda/project.h"
#include <cassert>
#include <chrono>
#include <cmath>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>

int main()
{
  using namespace scadagent;
  const auto root =
    fs::temp_directory_path() /
    ("agent-eda-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
  if (!fs::create_directory(root)) return 1;
  const auto examples = fs::path(__FILE__).parent_path().parent_path() / "examples";
  const auto load = [](const fs::path& path) {
    std::ifstream input(path);
    return Json::parse(input);
  };
  Session session(root, {});
  const auto run = [&](const Json& request) { return session.call("eda", request); };
  const auto rejects = [&](const Json& request) {
    try {
      run(request);
    } catch (const std::exception&) {
      return true;
    }
    return false;
  };
  auto request = load(examples / "eda-create.json");
  auto four = request;
  const auto stack = load(examples / "multilayer.json");
  auto& board = four.at("design").at("board");
  board["layers"] = 4;
  for (const auto *field : {"traces", "vias", "planes"}) {
    board[field] = stack.at(field);
    int index = 0;
    for (auto& item : board.at(field)) item["id"] = field + std::to_string(++index);
  }
  const auto multi = eda::execute(four).at("project");
  const auto export4 = eda::execute({{"action", "manufacture"}, {"project", multi}});
  assert(export4.at("valid") == true && export4.at("checks").size() == 8);
  auto badPlane = export4.at("artifacts");
  auto& plane = badPlane.at("copperLayers").at(2).get_ref<std::string&>();
  plane.replace(plane.find("X500000Y500000"), 7, "X510000");
  assert(eda::execute({{"action", "verify"}, {"project", multi}, {"artifacts", badPlane}}).at("valid") ==
         false);
  const auto original = eda::execute(request);
  assert(original.at("valid") == true);
  assert(original.at("report").at("nets").size() == 3);
  request["output"] = "divider.eda.json";
  auto saved = run(request);
  assert(saved.at("revision") == 0 && session.state().at("revision") == 1);
  assert(load(root / "divider.eda.json") == original.at("project"));
  assert(rejects(request));
  auto edit = load(examples / "eda-preview.json");
  const auto preview = run(edit);
  assert(preview.at("delta").at(0).at("before").at("value") == 1000);
  assert(preview.at("project") == original.at("project"));
  assert(preview.at("report").at("assembly").at("placements") !=
         original.at("report").at("assembly").at("placements"));
  assert(session.state().at("revision") == 1);
  auto typo = request;
  typo.erase("output");
  typo.at("design").at("netClasses").at(0).at("nets")[0] = "midx";
  assert(rejects(typo));
  auto annotation = edit;
  annotation["changes"] =
    Json::array({{{"collection", "references"}, {"id", "p2"}, {"after", {{"name", "R7"}}}}});
  const auto renamed = run(annotation);
  assert(renamed.at("report").at("assembly").at("placements").at(2).at("name") == "R7");
  assert(renamed.at("design").at("parts").at(2).at("name") == "R7");
  assert(renamed.at("report").at("nets") == original.at("report").at("nets"));
  auto invalid = edit;
  invalid["action"] = "apply";
  invalid["output"] = "invalid.json";
  invalid.at("changes").push_back({{"id", "missing"}, {"collection", "wires"}, {"after", nullptr}});
  assert(rejects(invalid) && !fs::exists(root / "invalid.json"));
  invalid = edit;
  auto trace = request.at("design").at("board").at("traces").at(1);
  trace["width"] = 0.2;
  invalid["changes"] = Json::array({{{"id", "t2"}, {"collection", "traces"}, {"after", trace}}});
  assert(run(invalid).at("valid") == false);
  invalid["action"] = "apply";
  assert(rejects(invalid));
  assert(rejects({{"action", "inspect"}, {"path", "../bad.json"}}));
  assert(rejects({{"action", "inspect"}, {"path", "divider.eda.json"}, {"output", "invalid.json"}}));
  assert(session.state().at("revision") == 1);
  edit["action"] = "apply";
  edit["output"] = "edited.json";
  auto committed = run(edit);
  const auto stored = load(root / "edited.json");
  assert(committed.at("revision") == 1 && committed.at("design") == preview.at("design"));
  assert(load(root / "divider.eda.json") == original.at("project"));
  edit["path"] = "edited.json";
  edit.erase("output");
  assert(rejects(edit));
  const auto undone = run({{"action", "undo"}, {"path", "edited.json"}, {"expectedRevision", 1}});
  assert(undone.at("design") == original.at("design") && undone.at("revision") == 2);
  const auto restored =
    run({{"action", "redo"}, {"project", undone.at("project")}, {"expectedRevision", 2}});
  assert(restored.at("design") == committed.at("design") && restored.at("revision") == 3);
  edit.erase("path");
  edit["project"] = undone.at("project");
  edit["expectedRevision"] = 2;
  assert(rejects({{"action", "redo"}, {"project", run(edit).at("project")}, {"expectedRevision", 3}}));
  auto malformed = restored.at("project");
  malformed["format"] = "openscad.eda/2";
  assert(rejects({{"action", "inspect"}, {"project", malformed}}));
  malformed = restored.at("project");
  malformed["units"]["length"] = "inch";
  assert(rejects({{"action", "solve"}, {"project", malformed}}));
  Json args{{"action", "solve"}, {"path", "edited.json"}};
  const auto solution = run(args);
  assert(std::abs(solution.at("samples").at(0).at("voltages").at("mid").get<double>() - 10. / 3) < 1e-9);
  args["action"] = "netlist";
  assert(run(args).at("netlist").get<std::string>().contains("2000"));
  args["action"] = "pcb";
  assert(run(args).at("valid") == true);
  args["action"] = "case";
  args["housing"] = Json::object();
  assert(run(args).at("valid") == true);
  const auto mounted = run(args).at("constraint_preview");
  assert(std::abs(mounted.at("max_component_body_z").get<double>() - 4.82) < 1e-9);
  args["housing"] = {{"depth", 13.2}};
  assert(run(args).at("valid") == false);
  args["housing"] = Json::object();
  args["housing"]["width"] = 60;
  args["output"] = "enclosure.scad";
  assert(run(args).at("valid") == true);
  const auto fit = run({{"action", "fit"}, {"path", "edited.json"}, {"casePath", "enclosure.scad"}});
  auto proposal = fit.at("proposal");
  proposal["path"] = "edited.json";
  assert(run(proposal).at("design").at("board").at("width") == 54);
  assert(load(root / "edited.json") == stored);
  args.erase("output");
  args["housing"]["width"] = 42;
  assert(run(args).at("valid") == false);
  args.erase("housing");
  args["action"] = "manufacture";
  const auto bundle = run(args);
  assert(bundle.at("valid") == true);
  args["output"] = "production";
  assert(run(args).at("files").size() == 5);
  assert(fs::exists(root / "production.bom.csv") && fs::exists(root / "production.pnp.csv"));
  args["output"] = "blocked";
  std::ofstream(root / "blocked.pnp.csv") << "keep";
  assert(rejects(args) && !fs::exists(root / "blocked.gtl") &&
         fs::file_size(root / "blocked.pnp.csv") == 4);
  args.erase("output");
  args["action"] = "verify";
  args["artifacts"] = bundle.at("artifacts");
  assert(run(args).at("valid") == true);
  args.at("artifacts").at("pnp") = "invalid";
  assert(rejects(args) || run(args).at("valid") == false);
  args.erase("artifacts");
  args["action"] = "csv";
  args["sweep"] = {{"type", "dc"}, {"source", "V1"}, {"start", 0}, {"stop", 5}, {"step", 1}};
  args["cursor"] = 1.5;
  args["output"] = "sweep.csv";
  assert(run(args).contains("cursor") && fs::file_size(root / "sweep.csv") > 40);
  args.erase("cursor");
  args["action"] = "waveform";
  args["output"] = "sweep.html";
  assert(run(args).contains("output") && fs::file_size(root / "sweep.html") > 500);
  std::istringstream in(
    R"({"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-11-25","capabilities":{}}}
{"jsonrpc":"2.0","method":"notifications/initialized"}
{"jsonrpc":"2.0","id":2,"method":"resources/subscribe","params":{"uri":"openscad://session"}}
{"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"eda","arguments":{"action":"solve","path":"edited.json"}}}
{"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"eda","arguments":{"action":"undo","path":"edited.json","expectedRevision":1,"output":"undo.json"}}}
)");
  std::ostringstream out;
  assert(serve(in, out, session) == 0);
  assert(out.str().contains("notifications/resources/updated"));
  assert(load(root / "undo.json") == undone.at("project"));
  fs::remove_all(root);
}
