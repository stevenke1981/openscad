#include "electrical/devices.h"

#include <cmath>
#include <format>
#include <initializer_list>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include "subckt/flatten.h"
#include "agent.h"
#include <vector>

namespace scadagent::electrical {
namespace {
using Names = std::set<std::string_view>;

struct Table {
  std::map<std::string_view, std::string_view> aliases;
  Names used;      // read by the solver
  Names ignored;   // without effect on the operating point at 27 degrees C
  Names foreign;   // ignored too, and unknown to ngspice, so not written to the netlist
  Names zero;      // change the operating point unless they are 0
  Names positive;  // must be greater than 0. Every other used value must be at least 0
};

const Table& diodeTable()
{
  static const Table table{
    .aliases = {{"JS", "IS"},
                {"VB", "BV"},
                {"VRB", "BV"},
                {"IB", "IBV"},
                {"NZ", "NBV"},
                {"CJ0", "CJO"},
                {"CJ", "CJO"},
                {"PB", "VJ"},
                {"MJ", "M"},
                {"IK", "IKF"},
                {"TCV", "TBV1"},
                {"TRS1", "TRS"},
                {"CJSW", "CJP"},
                {"VJSW", "PHP"}},
    .used = {"IS", "N", "RS", "BV", "IBV", "NBV", "CJO", "IKF"},
    .ignored = {"VJ",  "M",      "FC",     "FCS",    "TT",     "TTT1",   "TTT2", "TM1",    "TM2",
                "EG",  "GAP1",   "GAP2",   "XTI",    "TRS",    "TRS2",   "TBV1", "TLEV",   "TLEVC",
                "CTA", "CTP",    "TPB",    "TPHP",   "KF",     "AF",     "CJP",  "PHP",    "MJSW",
                "JSW", "ISW",    "RSW",    "NS",     "IKP",    "NR",     "NTUN", "XTITUN", "KEG",
                "VP",  "FV_MAX", "BV_MAX", "ID_MAX", "TE_MAX", "PD_MAX", "RTH0", "CTH0",   "LM",
                "LP",  "WM",     "WP",     "XOM",    "XOI",    "XM",     "XP",   "XW"},
    .foreign = {"MFG", "TYPE", "IAVE", "VPK", "IPK", "TBV2", "TIKF", "TNBVL", "NBVL"},
    .zero = {"ISR", "IKR", "JTUN", "JTUNSW", "IBVL"},
    .positive = {"IS", "N", "BV", "IBV", "NBV"}};
  return table;
}

const Table& bipolarTable()
{
  static const Table table{
    .aliases = {{"VA", "VAF"},
                {"VB", "VAR"},
                {"IK", "IKF"},
                {"PE", "VJE"},
                {"ME", "MJE"},
                {"PC", "VJC"},
                {"MC", "MJC"},
                {"CSUB", "CJS"},
                {"CCS", "CJS"},
                {"PS", "VJS"},
                {"MS", "MJS"},
                {"NK", "NKF"},
                {"TRB", "TRB1"},
                {"TRC", "TRC1"},
                {"TRE", "TRE1"}},
    .used = {"IS", "BF", "BR", "NF", "NR", "VAF", "VAR", "IKF", "IKR", "ISE", "NE", "ISC", "NC", "RB",
             "RC", "RE", "CJE", "CJC"},
    .ignored = {"VJE",     "MJE",      "TF",      "XTF",   "VTF",   "ITF",   "PTF",   "VJC",   "MJC",
                "XCJC",    "TR",       "CJS",     "VJS",   "MJS",   "FC",    "XTB",   "EG",    "XTI",
                "KF",      "AF",       "NS",      "SUBS",  "QCO",   "VO",    "GAMMA", "VG",    "D",
                "CN",      "QUASIMOD", "IRB",     "TLEV",  "TLEVC", "TBF1",  "TBF2",  "TBR1",  "TBR2",
                "TIKF1",   "TIKF2",    "TIKR1",   "TIKR2", "TIRB1", "TIRB2", "TNC1",  "TNC2",  "TNE1",
                "TNE2",    "TNF1",     "TNF2",    "TNR1",  "TNR2",  "TRB1",  "TRB2",  "TRC1",  "TRC2",
                "TRE1",    "TRE2",     "TRM1",    "TRM2",  "TVAF1", "TVAF2", "TVAR1", "TVAR2", "CTC",
                "CTE",     "CTS",      "TVJC",    "TVJE",  "TVJS",  "TITF1", "TITF2", "TTF1",  "TTF2",
                "TTR1",    "TTR2",     "TMJE1",   "TMJE2", "TMJC1", "TMJC2", "TMJS1", "TMJS2", "TNS1",
                "TNS2",    "TIS1",     "TIS2",    "TISE1", "TISE2", "TISC1", "TISC2", "TISS1", "TISS2",
                "VBE_MAX", "VBC_MAX",  "VCE_MAX", "PD_MAX"},
    .foreign = {"MFG", "TYPE", "VCEO", "VCBO", "VEBO", "ICRATING"},
    .zero = {"C2", "C4", "IBE", "IBC", "ISS", "RCO"},
    .positive = {"IS", "BF", "BR", "NF", "NR", "NE", "NC"}};
  return table;
}

const Table& mosTable()
{
  static const Table table{.aliases = {{"VT0", "VTO"}, {"UO", "U0"}},
                           .used = {"VTO", "KP", "LAMBDA", "GAMMA", "PHI", "IS", "RD", "RS", "CGSO",
                                    "CGDO", "CGBO", "CBD", "CBS"},
                           .ignored = {"PB", "CJ", "CJSW", "MJ", "MJSW", "FC", "KF", "AF", "NLEV",
                                       "GDSNOI", "TPG", "NSS", "U0", "JS", "TOX"},
                           .foreign = {"MFG", "TYPE"},
                           .zero = {"NSUB", "LD", "RSH"},
                           .positive = {"KP", "PHI", "IS"}};
  return table;
}

std::string upper(std::string text)
{
  for (char& c : text)
    if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 'a' + 'A');
  return text;
}

// The parameters of one .MODEL, checked against the table of its kind.
struct Card {
  std::string where;  // ".MODEL NAME: "
  std::map<std::string, double> values;
  std::string text;  // " NAME=value" of every parameter that ngspice knows
  Ignored ignored;

  Card(const eda::SpiceModel& model, const Table& table)
    : where(".MODEL " + model.name + " " + model.type + ": ")
  {
    ignored.model = model.name;
    for (const auto& [name, value] : model.values) {
      const auto alias = table.aliases.find(name);
      const std::string key = alias == table.aliases.end() ? name : std::string(alias->second);
      if (table.foreign.contains(key)) {
        ignored.parameters.insert(name);
        continue;
      }
      // LEVEL, TNOM, RBM and NKF have rules of their own below.
      const bool ruled = key == "LEVEL" || key == "TNOM" || key == "TREF" ||
                         (&table == &bipolarTable() && (key == "RBM" || key == "NKF"));
      require(
        ruled || table.used.contains(key) || table.ignored.contains(key) || table.zero.contains(key),
        "unknown parameter " + name);
      require(std::isfinite(value), name + " must be a number");
      require(values.emplace(key, value).second, key + " is given twice, once by another name");
      // What must be 0 is left out, some of it is no parameter of ngspice.
      if (key != "LEVEL" && !table.zero.contains(key))
        text += " " + key + "=" + upper(std::format("{}", value));
      if (table.zero.contains(key))
        require(value == 0, name +
                              " changes the operating point and is not modelled. Only 0 is "
                              "accepted");
      else if (table.ignored.contains(key)) ignored.parameters.insert(name);
      else if (table.used.contains(key)) {
        if (table.positive.contains(key)) require(value > 0, name + " must be greater than 0");
        else if (key != "VTO") require(value >= 0, name + " must be at least 0");
      }
    }
    require(get("LEVEL", 1) == 1, "only LEVEL=1 is modelled");
    for (const auto *key : {"TNOM", "TREF"})
      require(get(key, 27) == 27, "only TNOM=27 is modelled, values are not rescaled in temperature");
  }

  void require(bool ok, const std::string& what) const
  {
    if (!ok) throw std::invalid_argument(where + what);
  }

  double get(const std::string& key, double fallback) const
  {
    const auto found = values.find(key);
    return found == values.end() ? fallback : found->second;
  }

  // A capacitor for the capacitance `key`, if it has one.
  void capacitance(Json& output, const std::string& key, const std::string& name, const std::string& a,
                   const std::string& b, double scale = 1)
  {
    const double value = get(key, 0) * scale;
    if (value <= 0) return;
    output.push_back(
      {{"name", name}, {"type", "C"}, {"a", a}, {"b", b}, {"value", value}, {"parasitic", true}});
  }
};

// The node behind the series resistance `key`, or `outer` without one.
std::string series(Json& output, const Card& card, const std::string& key, const std::string& device,
                   const char *resistor, const char *node, const std::string& outer)
{
  const double value = card.get(key, 0);
  if (value <= 0) return outer;
  const auto inner = device + node;
  output.push_back({{"name", device + resistor},
                    {"type", "R"},
                    {"a", outer},
                    {"b", inner},
                    {"value", value},
                    {"parasitic", true}});
  return inner;
}

void record(std::vector<Ignored>& ignored, Ignored item)
{
  if (!item.parameters.empty() || !item.fixedCapacitance.empty()) ignored.push_back(std::move(item));
}

void noteCapacitances(Card& card, std::initializer_list<const char *> keys)
{
  for (const auto *key : keys)
    if (card.get(key, 0) > 0) card.ignored.fixedCapacitance.insert(key);
}

void expandDiode(const eda::SpiceDevice& device, Json& output, std::vector<Ignored>& ignored)
{
  Card card(device.model, diodeTable());
  noteCapacitances(card, {"CJO"});
  const auto& name = device.name;
  const auto anode = series(output, card, "RS", name, "(rs)", "(a)", device.nodes.at(0));
  const auto& cathode = device.nodes.at(1);
  Json diode{{"name", name},
             {"type", "D"},
             {"a", anode},
             {"b", cathode},
             {"is", card.get("IS", 1e-14)},
             {"n", card.get("N", 1)},
             {"card", "D(" + (card.text.empty() ? "" : card.text.substr(1)) + ")"},
             {"outer", device.nodes}};
  for (const auto& [parameter, field] : {std::pair{"BV", "bv"}, std::pair{"IBV", "ibv"},
                                         std::pair{"NBV", "nbv"}, std::pair{"IKF", "ikf"}})
    if (card.values.contains(parameter)) diode[field] = card.values.at(parameter);
  output.push_back(std::move(diode));
  card.capacitance(output, "CJO", name + "(cjo)", anode, cathode);
  record(ignored, std::move(card.ignored));
}

void expandBipolar(const eda::SpiceDevice& device, Json& output, std::vector<Ignored>& ignored)
{
  Card card(device.model, bipolarTable());
  card.require(card.get("RBM", card.get("RB", 0)) == card.get("RB", 0),
               "a base resistance that depends on the current (RBM unlike RB) is not modelled");
  card.require(card.get("NKF", 0.5) == 0.5, "only NKF=0.5 is modelled");
  noteCapacitances(card, {"CJE", "CJC"});
  const auto& name = device.name;
  const auto c = series(output, card, "RC", name, "(rc)", "(c)", device.nodes.at(0));
  const auto b = series(output, card, "RB", name, "(rb)", "(b)", device.nodes.at(1));
  const auto e = series(output, card, "RE", name, "(re)", "(e)", device.nodes.at(2));
  const auto type = device.model.type;
  Json transistor{{"name", name},
                  {"type", "Q"},
                  {"model", type == "PNP" ? "pnp" : "npn"},
                  {"c", c},
                  {"b", b},
                  {"e", e},
                  {"is", card.get("IS", 1e-16)},
                  {"card", type + "(" + (card.text.empty() ? "" : card.text.substr(1)) + ")"},
                  {"outer", device.nodes}};
  for (const auto& [parameter, field] :
       {std::pair{"BF", "bf"}, std::pair{"BR", "br"}, std::pair{"NF", "nf"}, std::pair{"NR", "nr"},
        std::pair{"VAF", "vaf"}, std::pair{"VAR", "var"}, std::pair{"IKF", "ikf"},
        std::pair{"IKR", "ikr"}, std::pair{"ISE", "ise"}, std::pair{"NE", "ne"}, std::pair{"ISC", "isc"},
        std::pair{"NC", "nc"}})
    if (card.values.contains(parameter)) transistor[field] = card.values.at(parameter);
  output.push_back(std::move(transistor));
  card.capacitance(output, "CJE", name + "(cje)", b, e);
  card.capacitance(output, "CJC", name + "(cjc)", b, c);
  record(ignored, std::move(card.ignored));
}

void expandMos(const eda::SpiceDevice& device, Json& output, std::vector<Ignored>& ignored)
{
  Card card(device.model, mosTable());
  card.require(!card.values.contains("TOX") || card.values.contains("KP"),
               "without KP, ngspice derives it from TOX, which is not modelled. Give KP");
  // W and L of the M line. The areas only matter together with JS.
  std::map<std::string, double> size{{"W", 1e-4}, {"L", 1e-4}};
  std::string written;
  for (const auto& [key, value] : device.instance) {
    if (key == "W" || key == "L") size[key] = value;
    else if (key == "AD" || key == "AS" || key == "PD" || key == "PS" || key == "NRD" || key == "NRS")
      card.ignored.parameters.insert(key);
    else {
      card.require(key == "M" && value == 1,
                   "unsupported MOS instance parameter '" + key + "' on " + device.name);
      continue;
    }
    written += " " + key + "=" + upper(std::format("{}", value));
  }
  card.require(size.at("W") > 0 && size.at("L") > 0, "W and L must be positive");
  card.require(
    card.get("JS", 0) == 0 || !device.instance.contains("AD") || !device.instance.contains("AS"),
    "JS with AD and AS changes the bulk junctions and is not modelled");
  noteCapacitances(card, {"CBD", "CBS"});
  const auto& name = device.name;
  const auto d = series(output, card, "RD", name, "(rd)", "(d)", device.nodes.at(0));
  const auto& g = device.nodes.at(1);
  const auto s = series(output, card, "RS", name, "(rs)", "(s)", device.nodes.at(2));
  const auto& bulk = device.nodes.at(3);
  const auto type = device.model.type;
  Json transistor{{"name", name},
                  {"type", "M"},
                  {"model", type == "PMOS" ? "pmos" : "nmos"},
                  {"d", d},
                  {"g", g},
                  {"s", s},
                  {"bulk", bulk},
                  {"is", card.get("IS", 1e-14)},
                  {"w", size.at("W")},
                  {"l", size.at("L")},
                  {"card", type + "(LEVEL=1" + card.text + ")"},
                  {"size", written},
                  {"outer", device.nodes}};
  for (const auto& [parameter, field] :
       {std::pair{"KP", "kp"}, std::pair{"VTO", "vto"}, std::pair{"LAMBDA", "lambda"},
        std::pair{"GAMMA", "gamma"}, std::pair{"PHI", "phi"}})
    if (card.values.contains(parameter)) transistor[field] = card.values.at(parameter);
  output.push_back(std::move(transistor));
  card.capacitance(output, "CGSO", name + "(cgs)", g, s, size.at("W"));
  card.capacitance(output, "CGDO", name + "(cgd)", g, d, size.at("W"));
  card.capacitance(output, "CGBO", name + "(cgb)", g, bulk, size.at("L"));
  card.capacitance(output, "CBD", name + "(cbd)", bulk, d);
  card.capacitance(output, "CBS", name + "(cbs)", bulk, s);
  record(ignored, std::move(card.ignored));
}
}  // namespace

void expandDevice(const eda::SpiceDevice& device, Json& output, std::vector<Ignored>& ignored)
{
  if (device.kind == 'D') expandDiode(device, output, ignored);
  else if (device.kind == 'Q') expandBipolar(device, output, ignored);
  else expandMos(device, output, ignored);
}

}  // namespace scadagent::electrical
