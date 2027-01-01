#include "partition/partition.h"
#include "wholeboard/wholeboard.h"
#include "powerboard/powerboard.h"
#include "filterboard/filterboard.h"
#include "cam/cam.h"
#include "bga/bga.h"
#include "multigpu/multigpu.h"
#include "motion/motion.h"
#include "gpufdtd/gpufdtd.h"
#include "sparsefem/sparsefem.h"
#include "bsimdc/bsimdc.h"
#include "foundry/foundry.h"
#include "globalroute/globalroute.h"
#include "x2/x2.h"
#include "dfm/dfm.h"
#include "ecadfit/ecadfit.h"
#include "fdtd/fdtd.h"
#include "fem/fem.h"
#include "boardem/boardem.h"
#include "mos/mos.h"
#include "process/process.h"
#include "fanout/fanout.h"
#include "planes/planes.h"
#include "finish/finish.h"
#include "maxwell/maxwell.h"
#include "compact/compact.h"
#include "pdk/pdk.h"
#include "hdi/hdi.h"
#include "escape/escape.h"
#include "zones/zones.h"
#include "stackup/stackup.h"
#include "field/field.h"
#include "delay/delay.h"
#include "dense/dense.h"
#include "copper/copper.h"
#include "pairroute/pairroute.h"
#include "meander/meander.h"
#include "impedance/impedance.h"
#include "reroute/reroute.h"
#include "subckt/subckt.h"
#include "assembly/assembly.h"
#include "boardroute/boardroute.h"
#include "diffpair/diffpair.h"
#include "device/device.h"
#include "precision/precision.h"
#include "autoroute/autoroute.h"
#include "shove/shove.h"
#include "layerchange/layerchange.h"
#include "transient/transient.h"
#include "studio/studio.h"
#include "agent.h"
#include "studio_assets.h"
#include "catalog/catalog.h"
#include "component/component.h"
#include "editor/editor.h"
#include "routing/routing.h"
#include "mechanical/mechanical.h"
#include "nonlinear/nonlinear.h"
#include "eda/project.h"
#include <stdexcept>
#include <string>

namespace scadagent::studio {
std::string page()
{
  std::string result(html);
  result.replace(result.find("/*CSS*/"), 7, css);
  // One script: drawing helpers, the page and the place dialog. Each literal stays separate.
  result.replace(result.find("/*JS*/"), 6, std::string(partsScript) + script + placeScript);
  return result;
}

Json engineeringExample(const std::string& name)
{
  if (name == "partition") return Json::parse(partitionSample);
  if (name == "wholeboard") return Json::parse(wholeboardSample);
  if (name == "powerboard") return Json::parse(powerboardSample);
  if (name == "filterboard") return Json::parse(filterboardSample);
  if (name == "cam") return Json::parse(camSample);
  if (name == "bga") return Json::parse(bgaSample);
  if (name == "multigpu") return Json::parse(multigpuSample);
  if (name == "motion") return Json::parse(motionSample);
  if (name == "gpufdtd") return Json::parse(gpufdtdSample);
  if (name == "sparsefem") return Json::parse(sparsefemSample);
  if (name == "bsimdc") return Json::parse(bsimdcSample);
  if (name == "foundry") return Json::parse(foundrySample);
  if (name == "globalroute") return Json::parse(globalrouteSample);
  if (name == "x2") return Json::parse(x2Sample);
  if (name == "dfm") return Json::parse(dfmSample);
  if (name == "ecadfit") return Json::parse(ecadfitSample);
  if (name == "fdtd") return Json::parse(fdtdSample);
  if (name == "fem") return Json::parse(femSample);
  if (name == "boardem") return Json::parse(boardemSample);
  if (name == "mos") return Json::parse(mosSample);
  if (name == "process") return Json::parse(processSample);
  if (name == "fanout") return Json::parse(fanoutSample);
  if (name == "planes") return Json::parse(planesSample);
  if (name == "finish") return Json::parse(finishSample);
  if (name == "maxwell") return Json::parse(maxwellSample);
  if (name == "compact") return Json::parse(compactSample);
  if (name == "pdk") return Json::parse(pdkSample);
  if (name == "hdi") return Json::parse(hdiSample);
  if (name == "escape") return Json::parse(escapeSample);
  if (name == "zones") return Json::parse(zonesSample);
  if (name == "stackup") return Json::parse(stackupSample);
  if (name == "field") return Json::parse(fieldSample);
  if (name == "delay") return Json::parse(delaySample);
  if (name == "dense") return Json::parse(denseSample);
  if (name == "copper") return Json::parse(copperSample);
  if (name == "bsim") return Json::parse(bsimSample);
  if (name == "vias") return Json::parse(viasSample);
  if (name == "pairroute") return Json::parse(pairrouteSample);
  if (name == "meander") return Json::parse(meanderSample);
  if (name == "impedance") return Json::parse(impedanceSample);
  if (name == "reroute") return Json::parse(rerouteSample);
  if (name == "subckt") return Json::parse(subcktSample);
  if (name == "assembly") return Json::parse(assemblySample);
  throw std::invalid_argument("Unknown engineering example");
}

Json pairDemo()
{
  return Json::parse(pairExample);
}

Json demo()
{
  return eda::execute(Json::parse(example));
}

Json dispatch(const Json& request)
{
  const auto& name = request.at("tool");
  const auto& args = request.at("arguments");
  if (!args.is_object() || request.size() != 2 || args.contains("output") || args.contains("path"))
    throw std::invalid_argument("Expected a tool and inline arguments only");
  if (name == "studio") {
    const auto action = args.value("action", "demo");
    if (action == "demo" && !args.contains("project") && args.size() <= 1) return demo();
    if (action == "open" && args.size() == 2)
      return eda::execute({{"action", "inspect"}, {"project", args.at("project")}});
    throw std::invalid_argument("Choose demo or open with inline project");
  }
  if (name == "partition") return eda::partition(args);
  if (name == "wholeboard") return eda::wholeboard(args);
  if (name == "powerboard") return eda::powerboard(args);
  if (name == "filterboard") return eda::filterboard(args);
  if (name == "cam") return eda::cam(args);
  if (name == "bga") return eda::bga(args);
  if (name == "multigpu") return eda::multigpu(args);
  if (name == "motion") return eda::motion(args);
  if (name == "gpufdtd") return eda::gpufdtd(args);
  if (name == "sparsefem") return eda::sparsefem(args);
  if (name == "bsimdc") return eda::bsimdc(args);
  if (name == "foundry") return eda::foundry(args);
  if (name == "globalroute") return eda::globalroute(args);
  if (name == "x2") return eda::x2(args);
  if (name == "dfm") return eda::dfm(args);
  if (name == "ecadfit") return eda::ecadfit(args);
  if (name == "fdtd") return eda::fdtd(args);
  if (name == "fem") return eda::fem(args);
  if (name == "boardem") return eda::boardem(args);
  if (name == "mos") return eda::mos(args);
  if (name == "process") return eda::process(args);
  if (name == "fanout") return eda::fanout(args);
  if (name == "planes") return eda::planes(args);
  if (name == "finish") return eda::finish(args);
  if (name == "maxwell") return eda::maxwell(args);
  if (name == "compact") return eda::compact(args);
  if (name == "pdk") return eda::pdk(args);
  if (name == "hdi") return eda::hdi(args);
  if (name == "escape") return eda::escape(args);
  if (name == "zones") return eda::zones(args);
  if (name == "stackup") return eda::stackup(args);
  if (name == "field") return eda::field(args);
  if (name == "delay") return eda::delay(args);
  if (name == "dense") return eda::dense(args);
  if (name == "copper") return eda::copper(args);
  if (name == "pairroute") return eda::pairroute(args);
  if (name == "meander") return eda::meander(args);
  if (name == "impedance") return eda::impedance(args);
  if (name == "reroute") return eda::reroute(args);
  if (name == "subckt") return eda::subckt(args);
  if (name == "assembly") return eda::assembly(args);
  if (name == "boardroute") return eda::boardroute(args);
  if (name == "diffpair") return eda::diffpair(args);
  if (name == "device") return eda::device(args);
  if (name == "precision") return eda::precision(args);
  if (name == "transient") return eda::transient(args);
  if (name == "layerchange") return eda::layerchange(args);
  if (name == "shove") return eda::shove(args);
  if (name == "autoroute") return eda::autoroute(args);
  if (name == "editor") return eda::editor(args);
  if (name == "routing") return eda::routing(args);
  if (name == "catalog") return eda::catalog(args);
  if (name == "mechanical") return eda::mechanical(args);
  if (name == "nonlinear") return eda::nonlinear(args);
  // The browser reads component files itself and sends their text. Nothing else of the tool is offered.
  if (name == "component") {
    const auto action = args.value("action", std::string{});
    if (action != "import" && action != "check")
      throw std::invalid_argument("Studio offers component import and check only");
    return component::execute(args);
  }
  // "place" may come with "route", which the router adds on top of the eda action.
  if (name == "eda")
    return args.value("action", std::string{}) == "place" ? eda::placeComponent(args)
                                                          : eda::execute(args);
  throw std::invalid_argument("Unknown Studio tool");
}
}  // namespace scadagent::studio
