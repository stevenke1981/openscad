#include "agent.h"
#include "component/component.h"
#include "studio/studio.h"
#include "eda/mna.h"
#include "eda/project.h"
#include "eda/samples.h"
#include "rules/rules.h"
#include "schematic/schematic.h"
#include "spice/spice.h"
#include "vendor/vendor.h"
#include "waveform/waveform.h"

#include <exception>
#include <string>
#include <string_view>

namespace scadagent {
Json diagnoseElectronics()
{
  Json report{{"ok", true}};
  const auto check = [&](const char *name, const auto& probe) {
    try {
      const bool ok = probe();
      report[name] = {{"ok", ok}};
      if (!ok) report["ok"] = false;
    } catch (const std::exception& e) {
      report[name] = {{"ok", false}, {"error", e.what()}};
      report["ok"] = false;
    }
  };
  const Json circuit =
    Json::parse(R"({"components":[{"name":"V1","type":"V","a":"in","b":"0","value":1},
      {"name":"R1","type":"R","a":"in","b":"0","value":1000}]})");
  check("mna", [&] {
    const auto data = eda::mna(circuit);
    return data.at("samples").at(0).at("voltages").at("in") == 1.0 &&
           !eda::samples({{"result", data}}).at("channels").empty();
  });
  check("eda", [&] {
    const auto request = Json::parse(R"({"action":"create","id":"probe","design":{
       "sheets":[{"id":"main"}],"junctions":[{"id":"g","name":"0","sheet":"main"}],
       "parts":[{"id":"v","type":"V","value":1,"name":"V1","sheet":"main"},{"id":"r","type":"R","value":1000,"name":"R1","sheet":"main"}],
       "wires":[{"id":"wa","sheet":"main","from":"pin:v.1","to":"pin:r.1"},{"id":"wb","sheet":"main","from":"pin:v.2","to":"junction:g"},{"id":"wc","sheet":"main","from":"pin:r.2","to":"junction:g"}]}})");
    const auto state = eda::execute(request);
    return state.at("valid") == true && state.at("report").at("nets").size() == 2;
  });
  check("component", [] {
    const auto part = component::execute({{"action", "template"}, {"kind", "resistor"}}).at("component");
    const auto files = component::execute({{"action", "export"}, {"component", part}});
    return files.at("valid") == true && component::execute({{"action", "import"},
                                                            {"symbolLibrary", files.at("symbolLibrary")},
                                                            {"footprint", files.at("footprint")}})
                                            .at("component") == part;
  });
  const auto probe = [](const std::string& name, const Json& args) {
    return studio::dispatch({{"tool", name}, {"arguments", args}});
  };
  check("powerboardB", [&] {
    const auto b = probe("powerboard", {{"revision", "B"}, {"fabrication", true}});
    return b.at("valid") == true && b.at("thermal").at("withinRange") == true &&
           b.at("manufacturing").at("independentCam").at("valid") == true;
  });
  for (const auto *name : {"pairroute", "meander", "reroute", "impedance", "subckt"}) {
    check(name, [&] {
      const auto response = probe(name, studio::engineeringExample(name));
      if (std::string_view(name) == "subckt")
        return response.at("analysis") == "tran" && !response.at("samples").empty();
      if (std::string_view(name) == "impedance")
        return response.at("valid") == true && response.at("ohms") > 0;
      return response.at("valid") == true && !response.at("changes").empty();
    });
  }
  for (const auto *name : {"vias", "delay", "dense", "field"}) {
    check(name, [&] {
      const auto response =
        probe(std::string_view(name) == "vias" ? "pairroute" : name, studio::engineeringExample(name));
      if (std::string_view(name) == "field")
        return response.at("valid") == true && response.at("impedanceOhm") > 0 &&
               response.at("convergence").at("converged") == true;
      return response.at("valid") == true && !response.at("changes").empty();
    });
  }
  for (const auto *name :
       {"powerboard", "filterboard", "wholeboard", "partition", "cam",     "bga",         "multigpu",
        "motion",     "gpufdtd",     "sparsefem",  "bsimdc",    "foundry", "globalroute", "x2",
        "dfm",        "ecadfit",     "fdtd",       "fem",       "boardem", "mos",         "process",
        "fanout",     "planes",      "finish",     "maxwell",   "compact", "pdk",         "hdi",
        "escape",     "zones",       "stackup"}) {
    bool available = true;
    check(name, [&] {
      const auto result = probe(name, studio::engineeringExample(name));
      const std::string_view tool(name);
      if (tool == "motion" || tool == "ecadfit" || tool == "finish" || tool == "stackup") {
        available = result.value("backendAvailable", false);
        return available ? result.at("valid") == true
                         : result.at("valid") == false && !result.contains("step");
      }
      if (!result.value("valid", true)) return false;
      if (tool == "dfm") return result.at("checks") > 0 && result.at("issues").empty();
      if (tool == "partition") return result.at("converged") == true;
      if (tool == "powerboard") {
        available = result.at("caseFit").at("checksPerformed");
        return result.at("routing").at("unrouted") == 0 &&
               result.at("manufacturing").at("planes").size() == 2;
      }
      if (tool == "filterboard") return result.at("files").contains("PTH.drl");
      if (tool == "wholeboard") return result.contains("board") && result.at("valid") == true;
      if (tool == "cam") return result.at("objectCount") > 0;
      if (tool == "multigpu") return result.at("ordered") == true && !result.at("results").empty();
      if (tool == "bga" || tool == "globalroute") return result.contains("board");
      if (tool == "x2") return result.at("objectCount") > 0 && result.contains("gerber");
      if (tool == "gpufdtd" || tool == "sparsefem" || tool == "fdtd" || tool == "fem" ||
          tool == "boardem")
        return !result.at("fieldSlice").empty();
      if (tool == "foundry" || tool == "process") return result.contains("model");
      if (tool == "bsimdc" || tool == "mos" || tool == "compact" || tool == "maxwell")
        return !result.at("samples").empty();
      if (tool == "pdk") return result.contains("normalizedCard");
      if (tool == "planes" || tool == "zones")
        return result.at("areaMm2") > 0 && result.contains("gerber");
      if (tool == "hdi") return !result.at("changes").empty();
      return !result.at("vias").empty();
    });
    if (std::string_view(name) == "powerboard" || std::string_view(name) == "motion" ||
        std::string_view(name) == "ecadfit" || std::string_view(name) == "finish" ||
        std::string_view(name) == "stackup")
      report[name]["backendAvailable"] = available;
  }
  bool copperAvailable = false;
  check("copper", [&] {
    const auto response = probe("copper", studio::engineeringExample("copper"));
    copperAvailable = response.value("backendAvailable", false);
    return copperAvailable ? response.at("valid") == true
                           : response.value("valid", true) == false &&
                               response.value("checksPerformed", true) == false;
  });
  report["copper"]["backendAvailable"] = copperAvailable;
  report["copper"]["probe"] = copperAvailable ? "OCCT copper and clearance" : "backend unavailable";
  bool exactAssembly = false;
  check("assembly", [&] {
    const auto response = probe("assembly", studio::engineeringExample("assembly"));
    exactAssembly = response.at("backendAvailable").get<bool>();
    return response.at("placements").size() >= 2 &&
           (exactAssembly
              ? response.at("valid") == true && response.at("conflicts").empty()
              : response.at("mappingValid") == true && response.at("checksPerformed") == false);
  });
  report["assembly"]["backendAvailable"] = exactAssembly;
  report["assembly"]["probe"] =
    exactAssembly ? "OCCT assembly and interference" : "package mapping only";
  check("studio",
        [&] { return studio::demo().at("valid") == true && studio::page().contains("EDA Studio"); });
  check("editor", [&] {
    return probe("editor", {{"action", "view"}, {"project", studio::demo().at("project")}})
             .at("layout")
             .at("parts")
             .size() == 3;
  });
  check("routing", [&] {
    return probe("routing", {{"action", "view"}, {"project", studio::demo().at("project")}})
             .at("board")
             .at("pads")
             .size() == 6;
  });
  const auto routeRequest = []() {
    return Json{{"project", studio::demo().at("project")},
                {"action", "preview"},
                {"expectedRevision", 0},
                {"net", "mid"},
                {"id", "t2"},
                {"width", 0.5},
                {"layer", 1}};
  };
  check("shove", [&] {
    auto request = routeRequest();
    request["points"] = {{22, 15}, {24, 20}, {27, 15}};
    return probe("shove", request).at("valid") == true;
  });
  check("autoroute", [&] {
    auto request = routeRequest();
    request["from"] = {22, 15};
    request["to"] = {27, 15};
    return probe("autoroute", request).at("valid") == true;
  });
  check("diffpair", [&] {
    const auto route = probe("diffpair", studio::pairDemo());
    return route.at("valid") == true && route.at("changes").size() == 2;
  });
  check("boardroute", [&] {
    auto project = studio::demo().at("project");
    project["origin"]["board"]["layers"] = 2;
    project["origin"]["board"]["traces"].erase(1);
    const auto route =
      probe("boardroute", {{"action", "preview"}, {"expectedRevision", 0}, {"project", project}});
    return route.at("valid") == true && !route.at("changes").empty();
  });
  check("device", [&] {
    const auto model = probe("device", {{"action", "expand"},
                                        {"model", "ON_2N3904"},
                                        {"name", "Q1"},
                                        {"c", "out"},
                                        {"b", "in"},
                                        {"e", "0"}});
    return model.at("components").size() >= 3;
  });
  check("precision",
        [&] { return probe("precision", {{"action", "list"}}).at("packages").size() >= 4; });
  check("layerchange", [&] {
    auto request = routeRequest();
    request["project"]["origin"]["board"]["layers"] = 2;
    request.update(Json{{"points", {{22, 15}, {24, 20}, {27, 15}}},
                        {"viaIndex", 1},
                        {"diameter", 1.2},
                        {"drill", 0.6},
                        {"toLayer", 2}});
    return probe("layerchange", request).at("valid") == true;
  });
  check("transient", [&] {
    auto test = circuit;
    test["step"] = 1e-6;
    test["steps"] = 2;
    test["components"].push_back(
      {{"name", "V2"}, {"type", "V"}, {"a", "gate"}, {"b", "0"}, {"value", 2.0}});
    test["components"].push_back({{"name", "M1"},
                                  {"type", "M"},
                                  {"model", "NMOS"},
                                  {"d", "in"},
                                  {"g", "gate"},
                                  {"s", "0"},
                                  {"bulk", "0"}});
    return probe("transient", test).at("samples").size() == 2;
  });
  check("catalog", [&] { return !probe("catalog", {{"action", "list"}}).at("components").empty(); });
  check("nonlinear", [&] {
    auto diode = circuit;
    diode["components"][0]["value"] = 0.4;
    diode["components"].push_back({{"name", "D1"}, {"type", "D"}, {"a", "in"}, {"b", "0"}});
    const auto point = probe("nonlinear", diode).at("samples").at(0);
    return point.at("currents").at("d1") > 0.0;
  });
  report["mechanical"] = probe("mechanical", {{"action", "status"}});
  if (report.at("mechanical").value("available", false)) {
    check("mechanicalFit", [&] {
      return probe("mechanical",
                   {{"project", studio::demo().at("project")},
                    {"detailed", true},
                    {"mountingHoles", Json::array({Json{{"x", 3}, {"y", 3}, {"diameter", 2}}})}})
               .at("valid") == true;
    });
  }
  check("vendors", [&] {
    const auto n = vendorModels(Json::object()).at("models").size();
    report["vendorCount"] = n;
    return n > 0;
  });
  check("erc", [&] { return erc(circuit).at("valid") == true; });
  check("advancedNetlist", [&] {
    auto ac = circuit;
    ac["components"][0]["ac"] = 1;
    ac["sweep"] = {{"type", "ac"}, {"scale", "dec"}, {"points", 10}, {"start", 10}, {"stop", 100}};
    return netlist(ac).at("analysis") == "ac";
  });
  check("schematic",
        [&] { return !schematic(circuit).at("svg").get_ref<const std::string&>().empty(); });
  check("multilayer", [&] {
    const Json board = Json::parse(R"({"layers":2,"width":20,"height":20,
      "vias":[{"x":10,"y":10,"net":"0","diameter":1,"drill":0.4}]})");
    return fabricate(board).at("copperLayers").size() == 2;
  });
  check("drc", [&] {
    return !designRules(Json::parse(R"({"width":20,"height":20,
      "traces":[{"net":"in","points":[[2,2],[4,4]],"width":0.01}]})"))
              .at("valid")
              .get<bool>();
  });
  check("waveform", [&] {
    return !waveform(Json::parse(R"({"analysis":"tran","samples":[
      {"time":0,"voltages":{"out":0}},{"time":1,"voltages":{"out":1}}]})"))
              .at("html")
              .get_ref<const std::string&>()
              .empty();
  });
  return report;
}
}  // namespace scadagent
