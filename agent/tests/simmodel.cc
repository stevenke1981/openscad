// Custom parts with a SPICE subcircuit model: library checks, symbol fields, ERC, solve, netlist, CSV.
#include "agent.h"
#include "component/component.h"
#include "eda/mna.h"
#include "electrical/electrical.h"

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <exception>
#include <functional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
using scadagent::Json;
namespace electrical = scadagent::electrical;

std::string failure(const std::function<void()>& action)
{
  try {
    action();
  } catch (const std::exception& error) {
    return error.what();
  }
  return {};
}

bool contains(const std::string& text, std::string_view part)
{
  return text.find(part) != std::string::npos;
}

bool near(const Json& value, double expected, double tolerance = 1e-9)
{
  return std::abs(value.get<double>() - expected) <= tolerance;
}

bool has(const Json& list, std::string_view type)
{
  return std::ranges::any_of(
    list, [&](const Json& item) { return item.at("type").get_ref<const std::string&>() == type; });
}

// A component with pins of the given numbers and symbol fields.
Json device(const std::vector<std::string>& numbers,
            const std::vector<std::pair<std::string, std::string>>& fields = {})
{
  auto part =
    scadagent::component::execute({{"action", "template"}, {"kind", "blank"}, {"name", "Device"}})
      .at("component");
  double y = 0;
  for (const auto& number : numbers) {
    part["symbol"]["pins"].push_back({{"number", number},
                                      {"name", "P" + number},
                                      {"type", "passive"},
                                      {"shape", "line"},
                                      {"x", -7.62},
                                      {"y", y},
                                      {"rotation", 0},
                                      {"length", 2.54},
                                      {"hidden", false},
                                      {"unit", 1},
                                      {"style", 1},
                                      {"nameSize", 1.27},
                                      {"numberSize", 1.27},
                                      {"extra", Json::array()}});
    y -= 2.54;
  }
  for (const auto& [key, value] : fields)
    part["symbol"]["properties"].push_back({{"key", key},
                                            {"value", value},
                                            {"x", 0},
                                            {"y", 0},
                                            {"rotation", 0},
                                            {"size", 1.27},
                                            {"hidden", true},
                                            {"extra", Json::array()}});
  return part;
}

Json entry(const char *id, Json component, Json model)
{
  return {{"id", id}, {"component", std::move(component)}, {"model", std::move(model)}};
}

// A pin table {"1": "net"} becomes the ports of a model in pin order.
Json modelOf(const std::string& spice, const std::vector<std::string>& ports)
{
  Json pins = Json::object();
  for (std::size_t i = 0; i < ports.size(); ++i) pins[std::to_string(i + 1)] = ports[i];
  return {{"spice", spice}, {"pins", pins}};
}

std::vector<std::string> numbers(std::size_t count)
{
  std::vector<std::string> result;
  for (std::size_t i = 0; i < count; ++i) result.push_back(std::to_string(i + 1));
  return result;
}

Json custom(const std::string& name, const char *library, Json nets)
{
  return {
    {"id", name}, {"name", name}, {"type", "U"}, {"component", library}, {"nets", std::move(nets)}};
}

Json two(const std::string& name, const char *type, double value, const char *a, const char *b)
{
  return {
    {"id", name}, {"name", name}, {"type", type}, {"value", value}, {"nets", {{"1", a}, {"2", b}}}};
}

// Parts carry "nets": {"<pin>": "<net>"}. An empty net marks the pin no-connect.
Json design(const Json& library, const Json& parts)
{
  Json result{{"sheets", {{{"id", "main"}}}},
              {"parts", Json::array()},
              {"junctions", Json::array()},
              {"wires", Json::array()},
              {"library", library}};
  std::vector<std::string> nets;
  int wire = 0;
  for (Json part : parts) {
    const auto nodes = part.at("nets");
    part.erase("nets");
    part["sheet"] = "main";
    for (const auto& [pin, net] : nodes.items()) {
      const auto name = net.get<std::string>();
      if (name.empty()) {
        part["noConnect"].push_back(pin);
        continue;
      }
      auto at = std::ranges::find(nets, name);
      if (at == nets.end()) {
        nets.push_back(name);
        result["junctions"].push_back(
          {{"id", "j" + std::to_string(nets.size())}, {"sheet", "main"}, {"name", name}});
        at = nets.end() - 1;
      }
      result["wires"].push_back({{"id", "w" + std::to_string(++wire)},
                                 {"sheet", "main"},
                                 {"from", "pin:" + part.at("id").get<std::string>() + "." + pin},
                                 {"to", "junction:j" + std::to_string(at - nets.begin() + 1)}});
    }
    result["parts"].push_back(part);
  }
  return result;
}

Json create(const Json& d)
{
  return electrical::execute({{"action", "create"}, {"id", "sim"}, {"design", d}});
}

Json run(const Json& project, const char *action, const Json& options = Json::object())
{
  Json request{{"action", action}, {"project", project.at("project")}};
  request.update(options);
  return electrical::execute(request);
}

Json operatingPoint(const Json& d)
{
  return run(create(d), "solve").at("samples").at(0);
}

const Json& violations(const Json& created)
{
  return created.at("report").at("erc").at("violations");
}

// Divider with a load. GND is a port name here, not ground.
const char *const kDivider = R"(* divider
.SUBCKT DIV IN OUT GND PARAMS: RTOP=1k RBOT=1k
R1 IN OUT {RTOP}
R2 OUT GND {RBOT}
.ENDS DIV
)";

Json dividerDesign(const Json& model, const Json& fields_component, Json nets)
{
  return design(Json::array({entry("div", fields_component, model)}),
                Json::array({two("V1", "V", 5, "vin", "0"), custom("U1", "div", std::move(nets)),
                             two("R9", "R", 1000, "out", "0")}));
}

void divider()
{
  const auto model = modelOf(kDivider, {"IN", "OUT", "GND"});
  const Json nets{{"1", "vin"}, {"2", "out"}, {"3", "0"}, {"4", ""}};
  const auto d = dividerDesign(model, device(numbers(4)), nets);
  const auto created = create(d);
  assert(created.at("valid") == true);
  const auto& summary = created.at("report").at("erc").at("summary");
  assert(summary.at("components") == 3 && summary.at("nets") == 3);

  const auto solved = run(created, "solve");
  const auto& sample = solved.at("samples").at(0);
  assert(near(sample.at("voltages").at("out"), 5.0 / 3));
  // Positive into the part. Pin 4 is not in the model and has no current.
  assert(near(sample.at("currents").at("u1.1"), 5.0 / 1500));
  assert(near(sample.at("currents").at("u1.2"), -5.0 / 3000));
  assert(near(sample.at("currents").at("u1.3"), -5.0 / 3000));
  assert(near(sample.at("currents").at("r9"), 5.0 / 3000));
  assert(sample.at("currents").size() == 5);
  const Json mapping{{"1", "in"}, {"2", "out"}, {"3", "gnd"}};
  const Json modelled{{"name", "U1"},
                      {"library", "div"},
                      {"subckt", "div"},
                      {"pins", mapping},
                      {"unmodelled", Json::array({"4"})}};
  assert(solved.at("modelled") == Json::array({modelled}));
  assert(!solved.contains("excluded"));

  const auto deck = run(created, "netlist").at("netlist").get<std::string>();
  assert(contains(deck, "\nR.U1.R1 VIN OUT 1000\n") && contains(deck, "\nR.U1.R2 OUT 0 1000\n"));
  const auto csv = run(created, "csv").at("csv").get<std::string>();
  assert(contains(csv, "u1.1") && !contains(csv, "u1.r1"));

  // A wired pin without a port is a pin on its net, so the net is not a single pin net.
  auto tapped = d;
  tapped["parts"][1].erase("noConnect");
  tapped["parts"].push_back(
    {{"id", "R8"}, {"sheet", "main"}, {"name", "R8"}, {"type", "R"}, {"value", 1}});
  tapped["junctions"].push_back({{"id", "t"}, {"sheet", "main"}, {"name", "tap"}});
  tapped["wires"].push_back(
    {{"id", "x1"}, {"sheet", "main"}, {"from", "pin:U1.4"}, {"to", "junction:t"}});
  tapped["wires"].push_back(
    {{"id", "x2"}, {"sheet", "main"}, {"from", "pin:R8.1"}, {"to", "junction:t"}});
  tapped["wires"].push_back(
    {{"id", "x3"}, {"sheet", "main"}, {"from", "pin:R8.2"}, {"to", "junction:j2"}});
  const auto wired = create(tapped);
  assert(!has(wired.at("report").at("erc").at("warnings"), "single_pin_net"));
  assert(!run(wired, "solve").at("samples").at(0).at("currents").contains("u1.4"));

  // Numbers of the entry override the parameters of the text, whatever their case.
  auto other = model;
  other["params"] = {{"rbot", 3000}};
  assert(near(operatingPoint(dividerDesign(other, device(numbers(4)), nets)).at("voltages").at("out"),
              15.0 / 7));

  // Two instances do not share internal nodes, and a net may have the name of one.
  const Json library = Json::array({entry("div", device(numbers(3)), model)});
  const auto chain =
    design(library, Json::array({two("V1", "V", 4, "vin", "0"),
                                 custom("U1", "div", {{"1", "vin"}, {"2", "mid"}, {"3", "0"}}),
                                 custom("U2", "div", {{"1", "mid"}, {"2", "r1"}, {"3", "0"}})}));
  assert(near(operatingPoint(chain).at("voltages").at("r1"), 0.8));

  // A net on two ports shorts the resistor between them.
  const auto shorted =
    operatingPoint(dividerDesign(model, device(numbers(3)), {{"1", "out"}, {"2", "out"}, {"3", "0"}}));
  assert(near(shorted.at("currents").at("u1.1"), 0) && near(shorted.at("voltages").at("out"), 0));

  // Left out of the simulation like any custom part.
  auto excluded = d;
  excluded["parts"][1]["excludeFromSim"] = true;
  const auto without = run(create(excluded), "solve");
  assert(without.at("excluded") == Json::array({"U1"}) && !without.contains("modelled"));
}

void symbolFields()
{
  const auto component = device(numbers(3), {{"Sim.Device", "SUBCKT"},
                                             {"Sim.Name", "div"},
                                             {"Sim.Pins", "1=IN 2=out 3 = GND"},
                                             {"Sim.Params", "rtop = 2k rbot=2k"},
                                             {"Sim.Library", "no/such/file.lib"}});
  const std::string two_subckts = std::string(kDivider) + ".SUBCKT OTHER A B\nR1 A B 1\n.ENDS\n";
  const Json nets{{"1", "vin"}, {"2", "out"}, {"3", "0"}};
  assert(near(
    operatingPoint(dividerDesign({{"spice", two_subckts}}, component, nets)).at("voltages").at("out"),
    1.25));
  const Json over{{"spice", two_subckts}, {"params", {{"RTOP", 1000}}}};
  assert(near(operatingPoint(dividerDesign(over, component, nets)).at("voltages").at("out"), 2));
  // "pins" of the entry replaces Sim.Pins as a whole.
  const Json swapped{{"spice", two_subckts}, {"pins", {{"1", "OUT"}, {"2", "IN"}, {"3", "GND"}}}};
  assert(
    near(operatingPoint(dividerDesign(swapped, component, nets)).at("voltages").at("out"), 5.0 / 3));
}

const char *const kRegulator = R"(
.SUBCKT REG IN OUT GND PARAMS: VSET=3.3
VREF ref GND DC {VSET}
E1 drv GND ref OUT 1000
VS drv x 0
RO x OUT 1
F1 IN GND VS 1 ; the input takes the load current
RQ IN GND 10k
.ENDS REG
)";

const char *const kSources = R"(
.SUBCKT GH IN G H COM
RS IN s 1k
VS s COM 0
G1 COM G IN COM 2m
H1 H COM VS 500
.ENDS
)";

void dependentSources()
{
  const Json regulator =
    Json::array({entry("reg", device(numbers(3)), modelOf(kRegulator, {"IN", "OUT", "GND"}))});
  const auto d =
    design(regulator, Json::array({two("V1", "V", 5, "vin", "0"),
                                   custom("U1", "reg", {{"1", "vin"}, {"2", "ref"}, {"3", "0"}}),
                                   two("R1", "R", 100, "ref", "0")}));
  const auto sample = operatingPoint(d);
  const double out = 330000.0 / 100101, load = out / 100;
  assert(near(sample.at("voltages").at("ref"), out));
  assert(near(sample.at("currents").at("u1.1"), load + 5e-4));
  assert(near(sample.at("currents").at("u1.2"), -load));
  assert(near(sample.at("currents").at("u1.3"), -5e-4));
  assert(near(sample.at("currents").at("v1"), -(load + 5e-4)));
  assert(sample.at("voltages").size() == 3);
  const auto deck = run(create(d), "netlist").at("netlist").get<std::string>();
  assert(contains(deck, "E.U1.E1 U1.DRV 0 U1.REF REF 1000\n"));
  assert(contains(deck, "F.U1.F1 VIN 0 V.U1.VS 1\n"));
  assert(contains(deck, "V.U1.VREF U1.REF 0 DC 3.3\n"));

  const Json sources =
    Json::array({entry("gh", device(numbers(4)), modelOf(kSources, {"IN", "G", "H", "COM"}))});
  const auto gh = operatingPoint(
    design(sources, Json::array({two("V1", "V", 2, "in", "0"),
                                 custom("U1", "gh", {{"1", "in"}, {"2", "g"}, {"3", "h"}, {"4", "0"}}),
                                 two("R1", "R", 1000, "g", "0"), two("R2", "R", 1000, "h", "0")})));
  assert(near(gh.at("voltages").at("g"), 4) && near(gh.at("voltages").at("h"), 1));
  assert(near(gh.at("currents").at("u1.1"), 2e-3) && near(gh.at("currents").at("u1.2"), -4e-3));
  assert(near(gh.at("currents").at("u1.3"), -1e-3) && near(gh.at("currents").at("u1.4"), 3e-3));

  // The solver refuses a control that is not a voltage source.
  assert(contains(
    failure([] {
      scadagent::eda::mna(
        {{"components",
          {{{"type", "R"}, {"name", "R1"}, {"a", "a"}, {"b", "0"}, {"value", 1}},
           {{"type", "F"}, {"name", "F1"}, {"a", "a"}, {"b", "0"}, {"control", "R1"}, {"value", 1}}}}});
    }),
    "unknown voltage source"));
}

void junctions()
{
  const char *clamp = ".SUBCKT CLAMP A K\nD1 A K DM\n.MODEL DM D(IS=1e-14 N=1.5)\n.ENDS\n";
  const Json diodes = Json::array({entry("d", device(numbers(2)), modelOf(clamp, {"A", "K"}))});
  const auto d =
    design(diodes, Json::array({two("V1", "V", 5, "vin", "0"), two("R1", "R", 1000, "vin", "a"),
                                custom("U1", "d", {{"1", "a"}, {"2", "0"}})}));
  // The junction equation, solved by bisection.
  const double vt = 1.5 * 1.38064852e-23 * 300.15 / 1.6021766208e-19;
  double low = 0, high = 2;
  for (int i = 0; i < 100; ++i) {
    const double v = (low + high) / 2;
    (1e-14 * std::expm1(v / vt) + 1e-12 * v > (5 - v) / 1000 ? high : low) = v;
  }
  const auto sample = operatingPoint(d);
  assert(near(sample.at("voltages").at("a"), low, 1e-8));
  assert(near(sample.at("currents").at("u1.1"), (5 - low) / 1000, 1e-10));
  assert(near(sample.at("currents").at("u1.2"), -(5 - low) / 1000, 1e-10));
  const auto deck = run(create(d), "netlist").at("netlist").get<std::string>();
  assert(contains(deck, ".MODEL U1.D1_M D(IS=1E-14 N=1.5)\n"));
  assert(contains(deck, "D.U1.D1 A 0 U1.D1_M\n"));

  // Common emitter stage with either polarity.
  for (const double sign : {1.0, -1.0}) {
    const auto stage = std::string(
                         ".SUBCKT CE IN OUT VCC COM\nRB IN b 100k\nRC VCC OUT 1k\nQ1 OUT b COM T1\n"
                         ".MODEL T1 ") +
                       (sign > 0 ? "NPN" : "PNP") + "(IS=1e-15 BF=100 BR=2 VAF=50)\n.ENDS\n";
    const Json amps =
      Json::array({entry("ce", device(numbers(4)), modelOf(stage, {"IN", "OUT", "VCC", "COM"}))});
    const auto amp = operatingPoint(design(
      amps, Json::array({two("V1", "V", sign * 5, "vcc", "0"), two("V2", "V", sign * 1.5, "in", "0"),
                         custom("U1", "ce", {{"1", "in"}, {"2", "out"}, {"3", "vcc"}, {"4", "0"}}),
                         two("R1", "R", 1e6, "out", "0")})));
    const double base = amp.at("currents").at("u1.1").get<double>();
    const double supply = amp.at("currents").at("u1.3").get<double>();
    const double out = amp.at("voltages").at("out").get<double>();
    assert(base * sign > 7e-6 && base * sign < 1e-5);
    assert(std::abs(supply - (5 * sign - out) / 1000) < 1e-10);
    // Collector current is the supply current less the load at the output.
    const double collector = supply - out / 1e6;
    // The Early effect raises the gain with the reverse voltage of the collector junction.
    const double vbc = sign * (sign * 1.5 - base * 1e5 - out);
    assert(std::abs(collector / base - 100 * (1 - vbc / 50)) < 1e-3);
    double sum = 0;
    for (const auto *pin : {"u1.1", "u1.2", "u1.3", "u1.4"})
      sum += amp.at("currents").at(pin).get<double>();
    assert(std::abs(sum) < 1e-10);
  }
}

// Junction capacitances become capacitors of their own. Their current belongs to the pin as well.
void junctionCapacitance()
{
  const char *stage =
    ".SUBCKT CE IN OUT VCC\nRB IN b 100k\nRC VCC OUT 1k\nQ1 OUT b 0 T1\n"
    ".MODEL T1 NPN(IS=1e-15 BF=100 CJC=1n)\n.ENDS\n";
  const Json library =
    Json::array({entry("ce", device(numbers(3)), modelOf(stage, {"IN", "OUT", "VCC"}))});
  auto signal = two("V1", "V", 1.5, "in", "0");
  signal["ac"] = 1;
  const auto project =
    create(design(library, Json::array({signal, two("V2", "V", 5, "vcc", "0"),
                                        custom("U1", "ce", {{"1", "in"}, {"2", "out"}, {"3", "vcc"}}),
                                        two("R1", "R", 1000, "out", "0")})));
  const auto ac =
    run(project, "solve",
        {{"sweep", {{"type", "ac"}, {"scale", "lin"}, {"start", 1e5}, {"stop", 2e5}, {"points", 2}}}});
  const auto& sample = ac.at("samples").at(0);
  for (const auto *part : {"real", "imag"})
    assert(near(sample.at("currents").at("u1.2").at(part),
                -sample.at("voltages").at("out").at(part).get<double>() / 1000));
}

void frequencyAndTime()
{
  const char *filter = ".SUBCKT LP IN OUT COM\nR1 IN OUT 1k\nC1 OUT COM 1u\n.ENDS\n";
  const Json library =
    Json::array({entry("lp", device(numbers(3)), modelOf(filter, {"IN", "OUT", "COM"}))});
  auto source = two("V1", "V", 1, "vin", "0");
  source["ac"] = 1;
  const auto project = create(design(
    library, Json::array({source, custom("U1", "lp", {{"1", "vin"}, {"2", "out"}, {"3", "0"}})})));
  const auto ac =
    run(project, "solve",
        {{"sweep", {{"type", "ac"}, {"scale", "lin"}, {"start", 100}, {"stop", 200}, {"points", 2}}}});
  const double w = 2 * 3.14159265358979323846 * 100 * 1e-3;
  const auto& first = ac.at("samples").at(0);
  assert(near(first.at("voltages").at("out").at("magnitude"), 1 / std::sqrt(1 + w * w)));
  assert(near(first.at("currents").at("u1.1").at("magnitude"), 1e-3 * w / std::sqrt(1 + w * w)));
  const auto transient = run(project, "solve", {{"step", 1e-4}, {"steps", 10}, {"uic", true}});
  assert(near(transient.at("samples").back().at("voltages").at("out"), 1 - std::pow(1.1, -10)));
  assert(run(project, "waveform", {{"step", 1e-4}, {"steps", 10}}).is_object());
}

void mosfet()
{
  const char *text =
    ".SUBCKT SW D G S\nM1 D G S S NM W=10u L=1u\n.MODEL NM NMOS(LEVEL=1 KP=100u VTO=1)\n.ENDS\n";
  const Json library = Json::array({entry("sw", device(numbers(3)), modelOf(text, {"D", "G", "S"}))});
  const auto project =
    create(design(library, Json::array({two("V1", "V", 5, "vdd", "0"), two("R1", "R", 1000, "vdd", "d"),
                                        custom("U1", "sw", {{"1", "d"}, {"2", "vdd"}, {"3", "0"}})})));
  assert(project.at("valid") == true);
  assert(contains(failure([&] { run(project, "solve"); }), "MOSFET u1.m1"));
  const auto deck = run(project, "netlist").at("netlist").get<std::string>();
  assert(contains(deck, "\nM.U1.M1 D VDD 0 0 U1.M1_M W=") && contains(deck, " L=1E-06\n"));
  assert(contains(deck, ".MODEL U1.M1_M NMOS(LEVEL=1 KP=") && contains(deck, " VTO=1 LAMBDA=0)\n"));
}

Json findings(const std::string& text, const std::vector<std::string>& ports, const Json& nets,
              Json parts = Json::array())
{
  const Json library = Json::array({entry("m", device(numbers(ports.size())), modelOf(text, ports))});
  parts.push_back(custom("U1", "m", nets));
  return create(design(library, parts));
}

void rules()
{
  // A no-connect port is fine while the model holds it.
  const auto open = findings(kDivider, {"IN", "OUT", "GND"}, {{"1", "vin"}, {"2", ""}, {"3", "0"}},
                             Json::array({two("V1", "V", 5, "vin", "0")}));
  assert(open.at("valid") == true);
  assert(near(run(open, "solve").at("samples").at(0).at("currents").at("u1.2"), 0));

  const auto loose =
    findings(".SUBCKT C IN OUT COM\nC1 IN OUT 1n\nR1 IN COM 1k\n.ENDS\n", {"IN", "OUT", "COM"},
             {{"1", "vin"}, {"2", ""}, {"3", "0"}}, Json::array({two("V1", "V", 5, "vin", "0")}));
  assert(loose.at("valid") == false && has(violations(loose), "floating_model_pin"));

  const auto inside = findings(".SUBCKT F A B\nR1 A B 1k\nR2 x y 1k\n.ENDS\n", {"A", "B"},
                               {{"1", "vin"}, {"2", "0"}}, Json::array({two("V1", "V", 5, "vin", "0")}));
  assert(inside.at("valid") == false && violations(inside).size() == 1);
  assert(violations(inside).at(0).at("type") == "floating_model" &&
         violations(inside).at(0).at("ref") == "U1");
  assert(contains(failure([&] { run(inside, "solve"); }), "ERC"));

  // Two isolated halves: the finding is on the nets of the design and names the part.
  const auto isolated =
    findings(".SUBCKT I A B C D\nR1 A B 1k\nR2 C D 1k\n.ENDS\n", {"A", "B", "C", "D"},
             {{"1", "vin"}, {"2", "0"}, {"3", "p"}, {"4", "q"}},
             Json::array({two("V1", "V", 5, "vin", "0"), two("R1", "R", 100, "p", "q")}));
  assert(has(violations(isolated), "floating_net") && !has(violations(isolated), "floating_model"));
  assert(violations(isolated).at(0).at("parts") == Json::array({"U1"}));

  const auto ungrounded = findings(kDivider, {"IN", "OUT", "GND"}, {{"1", "a"}, {"2", "b"}, {"3", "c"}});
  assert(has(violations(ungrounded), "missing_ground"));

  const auto both = findings(".SUBCKT S P N\nV1 P N DC 1\n.ENDS\n", {"P", "N"}, {{"1", "a"}, {"2", "a"}},
                             Json::array({two("R1", "R", 100, "a", "0")}));
  assert(has(violations(both), "shorted_source"));

  const auto clash = findings(".SUBCKT S P N\nV1 P N DC 1\n.ENDS\n", {"P", "N"},
                              {{"1", "a"}, {"2", "0"}}, Json::array({two("V1", "V", 5, "a", "0")}));
  assert(has(violations(clash), "conflicting_sources"));
}

std::string refusal(const Json& model, const Json& component = device(numbers(3)))
{
  return failure([&] {
    create(design(Json::array({entry("bad", component, model)}),
                  Json::array({two("V1", "V", 5, "vin", "0"), two("R1", "R", 1, "vin", "0")})));
  });
}

void checks()
{
  const auto good = modelOf(kDivider, {"IN", "OUT", "GND"});
  assert(refusal(good).empty());
  const auto changed = [&](const char *key, const Json& value) {
    auto model = good;
    model[key] = value;
    return refusal(model);
  };
  const auto text = [&](const std::string& spice) { return changed("spice", spice); };
  assert(contains(changed("pins", {{"1", "IN"}, {"2", "OUT"}}), "Without a pin: gnd"));
  assert(contains(changed("pins", {{"1", "IN"}, {"2", "OUT"}, {"9", "GND"}}), "does not have"));
  assert(contains(changed("pins", {{"1", "IN"}, {"2", "OUT"}, {"3", "COM"}}), "does not have"));
  assert(contains(changed("pins", {{"1", "IN"}, {"2", "IN"}, {"3", "GND"}}), "Connect it to one pin"));
  assert(contains(changed("params", {{"RX", 1}}), "unknown"));
  assert(contains(changed("params", {{"RTOP", "1k"}}), "finite number"));
  assert(contains(changed("name", "NOPE"), "there is no .SUBCKT NOPE"));
  assert(contains(changed("file", "x.lib"), "unexpected field: file"));
  const auto error = text(".include \"/etc/passwd\"\n" + std::string(kDivider));
  assert(contains(error, "no file is read") && contains(error, "'bad'"));
  assert(contains(text("  .LIB vendor.lib TT\n" + std::string(kDivider)), "no file is read"));
  assert(contains(text("*" + std::string(256 * 1024, ' ') + "\n" + kDivider), "262144"));
  assert(contains(text(".SUBCKT DIV IN OUT GND\nB1 IN OUT V=1\n.ENDS\n"), "'B1'"));
  assert(contains(text(".SUBCKT DIV IN OUT GND\nE1 IN OUT POLY(1) GND 0 1\n.ENDS\n"), "POLY"));
  assert(contains(text(".SUBCKT DIV IN OUT GND\nR1 IN a(1) 1\nR2 a(1) OUT 1\n.ENDS\n"), "netlist"));
  assert(contains(text("R1 IN OUT 1\n"), "bad"));
  assert(contains(text(std::string(kDivider) + ".SUBCKT B A\nR1 A 0 1\n.ENDS\n"), "name is missing"));
  assert(contains(refusal({{"spice", kDivider}}), "Sim.Pins"));
  assert(contains(
    refusal({{"spice", kDivider}}, device(numbers(3), {{"Sim.Device", "R"}, {"Sim.Pins", "1=IN"}})),
    "Sim.Device"));
  assert(
    contains(refusal({{"spice", kDivider}}, device(numbers(3), {{"Sim.Pins", "1 IN"}})), "name=value"));

  // The body is checked elsewhere. Here only its form.
  auto mesh = design(Json::array({entry("m", device(numbers(3)), good)}),
                     Json::array({two("V1", "V", 5, "vin", "0"), two("R1", "R", 1, "vin", "0")}));
  mesh["library"][0]["mesh"] = {{"points", {{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {0, 0, 1}}},
                                {"faces", {{0, 2, 1}, {0, 1, 3}, {1, 2, 3}, {0, 3, 2}}}};
  assert(create(mesh).at("valid") == true);
  mesh["library"][0]["mesh"] = 1;
  assert(contains(failure([&] { create(mesh); }), "Mesh of"));
}
}  // namespace

int main()
{
  divider();
  symbolFields();
  dependentSources();
  junctions();
  junctionCapacitance();
  frequencyAndTime();
  mosfet();
  rules();
  checks();
}
