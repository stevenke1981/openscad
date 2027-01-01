#include "component/component.h"
#include "component/sexpr.h"

#include "agent.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <exception>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace scadagent::component;
using scadagent::Json;

int failures = 0;
// Run all groups and name each failed expectation.
void expect(bool ok, const std::string& what)
{
  if (ok) return;
  ++failures;
  std::cerr << "FAIL: " << what << '\n';
}
void group(const std::string& name, const std::function<void()>& run)
{
  try {
    run();
  } catch (const std::exception& error) {
    expect(false, name + " threw " + error.what());
  }
}
bool rejects(const std::function<void()>& run)
{
  try {
    run();
  } catch (const std::invalid_argument&) {
    return true;
  } catch (const std::exception& error) {
    std::cerr << "wrong exception type: " << error.what() << '\n';
  }
  return false;
}
bool has(const std::string& text, std::string_view part)
{
  return text.find(part) != std::string::npos;
}
std::size_t count(std::string_view text, std::string_view part)
{
  std::size_t n = 0;
  for (auto at = text.find(part); at != std::string_view::npos; at = text.find(part, at + part.size()))
    ++n;
  return n;
}
bool near(const Json& value, double expected)
{
  return std::abs(value.get<double>() - expected) < 1e-9;
}
const Json& byKey(const Json& list, std::string_view field, std::string_view value)
{
  for (const auto& item : list)
    if (item.at(field) == Json(value)) return item;
  throw std::runtime_error("missing " + std::string(value));
}

// Hand-written in the layout of KiCad 10 files, with children the editor does not model.
constexpr std::string_view library = R"KI((kicad_symbol_lib
	(version 20251024)
	(generator "kicad_symbol_editor")
	(generator_version "10.0")
	(symbol "Keep_Me"
		(property "Reference" "U" (at 0 0 0) (effects (font (size 1.27 1.27))))
		(symbol "Keep_Me_1_1" (pin input line (at -5.08 0 0) (length 2.54)
			(name "say \"hi\"" (effects (font (size 1.27 1.27)))) (number "7" (effects (font (size 1.27 1.27))))))
		(embedded_fonts no)
	)
	(symbol "Amp.1"
		(pin_numbers (hide yes))
		(pin_names (offset 0.254) (hide yes))
		(exclude_from_sim yes)
		(in_bom no)
		(on_board yes)
		(in_pos_files yes)
		(property "Reference" "U" (at 2.032 1 90) (show_name no) (effects (font (size 1.5 1.5)) (justify left)))
		(property "Value" "AMP" (at 0 -1 0) (effects (font (size 1.27 1.27))))
		(property "Footprint" "Lib:SOT" (at 0 0 0) (hide yes) (effects (font (size 1.27 1.27))))
		(property "Datasheet" "https://example.invalid/a" (at 0 0 0) (effects (font (size 1.27 1.27)) (hide yes)))
		(property "Description" "Two units" (at 0 0 0) (hide yes) (effects (font (size 1.27 1.27))))
		(property "ki_keywords" "amp dual" (at 0 0 0) (hide yes) (effects (font (size 1.27 1.27))))
		(property "ki_fp_filters" "SOT*" (at 0 0 0) (hide yes) (effects (font (size 1.27 1.27))))
		(property "MPN" "X-1" (at 3 4 0) (effects (font (size 1 1) (thickness 0.3))))
		(symbol "Amp.1_0_1"
			(rectangle (start -1.016 -2.54) (end 1.016 2.54) (stroke (width 0.254) (type default)) (fill (type background)))
			(bezier (pts (xy 0 0) (xy 1 1) (xy 2 1) (xy 3 0)) (stroke (width 0) (type default)) (fill (type none)))
		)
		(symbol "Amp.1_2_1"
			(pin output inverted (at 5.08 0 180) (length 2.54) (name "~{OUT}" (effects (font (size 1 1)))) (number "3" (effects (font (size 1.1 1.1))))
				(alternate "ALT" input line))
			(pin power_in line (at 0 5.08 270) (length 2.54) (hide yes) (name "V+" (effects (font (size 1.27 1.27)))) (number "4" (effects (font (size 1.27 1.27)))))
			(circle (center 1 2) (radius 0.5) (stroke (width 0) (type dash)) (fill (type outline)))
			(arc (start 0 -1.524) (mid -0.508 -1.902) (end -1.016 -1.524) (stroke (width 0) (type default)) (fill (type none)))
			(polyline (pts (xy -3.175 -3.175) (xy -1.905 -1.905) (xy 0 1)) (stroke (width 0.1) (type default)) (fill (type none)))
			(text "A" (at 0 0.635 900) (effects (font (size 2.54 2.54))))
		)
		(embedded_fonts no)
	)
)
)KI";

constexpr std::string_view module = R"KI((footprint "TO-92_Test"
	(version 20260206)
	(generator "pcbnew")
	(generator_version "10.0")
	(layer "F.Cu")
	(descr "TO-92 \"inline\"")
	(tags "to-92 sc-43")
	(property "Reference" "REF**" (at 1.27 -3.56 0) (layer "F.SilkS") (uuid "a1") (effects (font (size 1 1) (thickness 0.15))))
	(property "Value" "TO-92_Test" (at 1.27 2.79 0) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
	(attr through_hole exclude_from_bom)
	(duplicate_pad_numbers_are_jumpers no)
	(fp_line (start -0.53 1.85) (end 3.07 1.85) (stroke (width 0.12) (type solid)) (layer "F.SilkS") (uuid "b1"))
	(fp_rect (start -1.68 -0.95) (end 1.68 0.95) (stroke (width 0.05) (type solid)) (fill no) (layer "F.CrtYd"))
	(fp_circle (center 1 2) (end 1.5 2) (stroke (width 0.1) (type solid)) (fill yes) (layer "F.Fab"))
	(fp_arc (start -0.568478 1.838478) (mid -1.132087 -0.994977) (end 1.27 -2.6) (stroke (width 0.12) (type solid)) (layer "F.SilkS"))
	(fp_poly (pts (xy -2.6 -2.47) (xy -2.84 -2.8) (xy -2.36 -2.8)) (stroke (width 0.12) (type solid)) (fill yes) (layer "F.SilkS"))
	(fp_text user "${REFERENCE}" (at 1.27 0 90) (layer "F.Fab") (effects (font (size 1 1) (thickness 0.15))))
	(pad "1" thru_hole rect (at 0 0) (size 1.05 1.5) (drill 0.75) (layers "*.Cu" "*.Mask") (remove_unused_layers no) (uuid "c1"))
	(pad "2" thru_hole oval (at 1.27 0 90) (size 1.05 1.5) (drill oval 0.6 0.8) (layers "*.Cu" "*.Mask"))
	(pad "3" smd roundrect (at 2.54 0) (size 1 1.4) (layers "F.Cu" "F.Mask" "F.Paste") (roundrect_rratio 0.08333333333))
	(pad "" np_thru_hole circle (at 5 0) (size 2 2) (drill 2 (offset 0.1 0)) (layers "*.Cu" "*.Mask"))
	(embedded_fonts no)
	(model "${KICAD10_3DMODEL_DIR}/a.step" (offset (xyz 0 0 0)) (scale (xyz 1 1 1)) (rotate (xyz 0 0 0)))
)
)KI";

void sexpr()
{
  const auto node = parse(R"((a "q \"x\" \\ \n" -1.5 (b c) (b d)))");
  expect(node.isList("a") && node.children.size() == 5, "list structure");
  expect(node.atom(1) == "q \"x\" \\ \n" && node.children[1].kind == Node::Kind::Quoted,
         "string escapes");
  expect(node.number(2) == -1.5 && node.find("b") && node.find("b")->atom(1) == "c", "find and number");
  expect(node.find("zz") == nullptr, "find missing");
  expect(node.children[3].begin == 24 && node.children[3].end == 29, "byte ranges");
  for (const auto *bad : {"", "(a", "(a))", "(a) b", "(a \"x)", "a", ")"})
    expect(rejects([&] { parse(bad); }), std::string("malformed input ") + bad);
  expect(rejects([&] { (void)node.number(1); }) && rejects([&] { (void)node.atom(9); }), "typed access");
  expect(rejects([] { (void)parse("(a nan 1e999)").number(1); }), "nan");
  expect(rejects([] { (void)parse("(a 1x)").number(1); }), "trailing text in number");
  expect(rejects([] { parse(std::string(70, '(') + std::string(70, ')')); }), "nesting limit");
  expect(number(-0.0) == "0" && number(1.27) == "1.27" && number(-0.0000001) == "0", "numbers");
  expect(number(0.1 + 0.2) == "0.3" && number(1000000) == "1000000" && number(2.5400001) == "2.54",
         "rounding");
  expect(quote("a\"b\\\n") == R"("a\"b\\\n")", "quote");
  expect(parse("(a " + quote("t\te\r\n\"\\") + ")").atom(1) == "t\te\r\n\"\\", "quote and parse");
}

void symbolImport()
{
  expect(symbolNames(library) == Json({"Keep_Me", "Amp.1"}), "symbol names in file order");
  const auto doc = parseSymbol(library, "Amp.1");
  const auto& symbol = doc.at("symbol");
  expect(doc.at("format") == "openscad.component/1" && doc.at("name") == "Amp.1", "identity");
  expect(doc.at("reference") == "U" && doc.at("value") == "AMP" && doc.at("footprint") == "Lib:SOT" &&
           doc.at("datasheet") == "https://example.invalid/a" && doc.at("description") == "Two units" &&
           doc.at("keywords") == "amp dual",
         "main fields");
  expect(symbol.at("version") == 20251024 && symbol.at("hidePinNumbers") == true &&
           symbol.at("hidePinNames") == true && near(symbol.at("pinNameOffset"), 0.254),
         "pin display");
  expect(
    symbol.at("inBom") == false && symbol.at("onBoard") == true && symbol.at("excludeFromSim") == true,
    "flags");
  const auto& reference = byKey(symbol.at("properties"), "key", "Reference");
  expect(near(reference.at("x"), 2.032) && near(reference.at("rotation"), 90) &&
           near(reference.at("size"), 1.5) && reference.at("hidden") == false,
         "reference field position");
  for (const auto *key : {"Footprint", "Datasheet"})
    expect(byKey(symbol.at("properties"), "key", key).at("hidden") == true, "both hide spellings");
  expect(byKey(symbol.at("properties"), "key", "MPN").at("value") == "X-1", "custom property");
  const auto& out = byKey(symbol.at("pins"), "number", "3");
  expect(out.at("name") == "~{OUT}" && out.at("type") == "output" && out.at("shape") == "inverted" &&
           out.at("unit") == 2 && out.at("style") == 1 && near(out.at("x"), 5.08) &&
           near(out.at("rotation"), 180) && near(out.at("length"), 2.54) && out.at("hidden") == false &&
           near(out.at("nameSize"), 1) && near(out.at("numberSize"), 1.1),
         "pin fields");
  expect(has(out.at("extra").dump(), "alternate"), "unmodelled pin child is kept");
  expect(byKey(symbol.at("pins"), "number", "4").at("hidden") == true, "hidden pin");
  const auto& graphics = symbol.at("graphics");
  const auto& box = byKey(graphics, "kind", "rectangle");
  expect(box.at("unit") == 0 && near(box.at("y1"), -2.54) && box.at("fill") == "background" &&
           near(box.at("strokeWidth"), 0.254) && box.at("strokeType") == "default",
         "rectangle");
  expect(byKey(graphics, "kind", "circle").at("strokeType") == "dash" &&
           near(byKey(graphics, "kind", "circle").at("radius"), 0.5),
         "circle");
  expect(near(byKey(graphics, "kind", "arc").at("ym"), -1.902), "arc");
  expect(byKey(graphics, "kind", "polyline").at("points").size() == 3, "polyline");
  expect(byKey(graphics, "kind", "text").at("text") == "A" &&
           near(byKey(graphics, "kind", "text").at("rotation"), 90),
         "text rotation in degrees");
  expect(rejects([] { parseSymbol(library, "Missing"); }), "missing symbol");
  expect(rejects([] { parseSymbol("(kicad_sch (version 1))", ""); }), "other file type");
  expect(rejects([] {
           parseSymbol(R"((kicad_symbol_lib (version 20231120) (symbol "B" (extends "A"))))", "B");
         }),
         "derived symbol is refused");
}

void symbolRoundTrip()
{
  const auto doc = parseSymbol(library, "Amp.1");
  const auto text = writeSymbol(doc);
  expect(symbolNames(text) == Json({"Amp.1"}), "single symbol library");
  expect(parseSymbol(text, "Amp.1") == doc, "symbol document survives write and read");
  expect(writeSymbol(parseSymbol(text, "Amp.1")) == text, "stable text");
  for (const auto *kept :
       {"(bezier", "(alternate \"ALT\" input line)", "(in_pos_files yes)", "ki_fp_filters",
        "(embedded_fonts no)", "(thickness 0.3)", "(justify left)", "(show_name no)"})
    expect(has(text, kept), std::string("lost ") + kept);
  expect(has(text, "(version 20251024)") && has(text, "\"Amp.1_0_1\"") && has(text, "\"Amp.1_2_1\""),
         "version and unit names");
  expect(has(text, " 900)"), "symbol text rotation is written in tenths");
  expect(text.back() == '\n' && !has(text, "\r"), "line endings");

  // Editing one symbol leaves every other byte of the library alone.
  auto edited = doc;
  edited["value"] = "AMP2";
  const auto merged = writeSymbol(edited, library);
  const auto start = library.find("(symbol \"Amp.1\"");
  expect(merged.substr(0, start) == library.substr(0, start), "library prefix is untouched");
  expect(symbolNames(merged) == Json({"Keep_Me", "Amp.1"}), "replace in place");
  expect(parseSymbol(merged, "Amp.1").at("value") == "AMP2", "edited value");
  edited["name"] = "Third";
  const auto added = writeSymbol(edited, library);
  expect(symbolNames(added) == Json({"Keep_Me", "Amp.1", "Third"}), "append");
  expect(has(added, "\"Third_2_1\"") && parseSymbol(added, "Amp.1") == doc, "renamed unit names");
}

// One header covers the whole library, so symbols of another format must not get in.
void versions()
{
  const auto doc = parseSymbol(library, "Amp.1");
  const auto part = execute({{"action", "template"}, {"kind", "resistor"}}).at("component");
  const auto with = [](const char *version) {
    return "(kicad_symbol_lib (version " + std::string(version) + ") (generator x)\n\t(symbol \"A\"))\n";
  };
  expect(rejects([&] { writeSymbol(part, with("20220914")); }), "KiCad 7 library is not extended");
  expect(rejects([&] { writeSymbol(part, "(kicad_symbol_lib (symbol \"A\"))"); }), "no version");
  expect(rejects([&] { writeSymbol(doc, with("20231120")); }), "KiCad 10 symbol in a KiCad 8 library");
  const auto old = writeSymbol(part, with("20231120")), young = writeSymbol(part, with("20251024"));
  expect(has(old, "(pin_numbers hide)") && !has(old, "(pin_numbers (hide"), "KiCad 8 spelling");
  expect(has(young, "(pin_numbers (hide yes))"), "KiCad 10 spelling");

  constexpr std::string_view seven =
    R"KI((kicad_symbol_lib (version 20220914) (generator kicad_symbol_editor)
  (symbol "Old" (pin_numbers hide) (in_bom yes) (on_board yes)
    (property "Reference" "J" (at 0 0 0) (effects (font (size 1.27 1.27))))
    (property "ki_description" "From KiCad 7" (at 0 0 0) (effects (font (size 1.27 1.27)) hide))))KI";
  const auto upgraded = parseSymbol(std::string(seven) + ")", "Old");
  expect(upgraded.at("description") == "From KiCad 7" && upgraded.at("symbol").at("version") == 20231120,
         "KiCad 7 description");
  const auto text = writeSymbol(upgraded);
  expect(has(text, R"("Description" "From KiCad 7")") && !has(text, "ki_description"),
         "description field of KiCad 8");
  expect(rejects([] { parseSymbol("(kicad_symbol_lib (version 20201005) (symbol \"A\"))", "A"); }),
         "files before KiCad 6");
  expect(rejects([] {
           parseSymbol(R"((kicad_symbol_lib (version 20231120) (symbol "A" (symbol "A_2000000000_1"))))",
                       "A");
         }),
         "absurd unit number");

  const auto locked = parseFootprint(
    "(footprint \"L\" locked (version 20211014) (layer \"F.Cu\") (pad \"1\" smd rect "
    "locked (at 0 0) (size 1 1) (layers \"F.Cu\")))");
  expect(count(writeFootprint({{"land", locked}}), "(locked yes)") == 2, "bare word locked");
}

void footprintImport()
{
  const auto land = parseFootprint(module);
  expect(land.at("name") == "TO-92_Test" && land.at("version") == 20260206 &&
           land.at("layer") == "F.Cu" && land.at("description") == "TO-92 \"inline\"" &&
           land.at("tags") == "to-92 sc-43" && land.at("attribute") == "through_hole",
         "footprint header");
  const auto& pads = land.at("pads");
  expect(pads.size() == 4, "pad count");
  expect(pads[0].at("type") == "thru_hole" && pads[0].at("shape") == "rect" &&
           near(pads[0].at("drill"), 0.75) && near(pads[0].at("height"), 1.5) &&
           pads[0].at("layers") == Json({"*.Cu", "*.Mask"}),
         "round drill pad");
  expect(near(pads[1].at("rotation"), 90) && near(pads[1].at("drill"), 0.6) &&
           near(pads[1].at("drillHeight"), 0.8),
         "oval drill pad");
  expect(near(pads[2].at("roundness"), 0.08333333333) && near(pads[2].at("drill"), 0), "rounded pad");
  expect(pads[3].at("number") == "" && pads[3].at("type") == "np_thru_hole", "mechanical hole");
  const auto& graphics = land.at("graphics");
  expect(graphics.size() == 6, "graphic count");
  expect(near(byKey(graphics, "kind", "line").at("x2"), 3.07) &&
           byKey(graphics, "kind", "line").at("layer") == "F.SilkS",
         "line");
  expect(byKey(graphics, "kind", "rect").at("fill") == false &&
           byKey(graphics, "kind", "circle").at("fill") == true &&
           near(byKey(graphics, "kind", "circle").at("xe"), 1.5),
         "fills");
  expect(near(byKey(graphics, "kind", "arc").at("xm"), -1.132087), "arc midpoint");
  expect(byKey(graphics, "kind", "poly").at("points").size() == 3, "polygon");
  expect(byKey(graphics, "kind", "text").at("text") == "${REFERENCE}" &&
           near(byKey(graphics, "kind", "text").at("rotation"), 90),
         "footprint text in degrees");
  expect(byKey(land.at("properties"), "key", "Value").at("layer") == "F.Fab", "properties");

  const auto doc = Json{{"land", land}};
  const auto text = writeFootprint(doc);
  expect(parseFootprint(text) == land, "footprint survives write and read");
  expect(writeFootprint({{"land", parseFootprint(text)}}) == text, "stable footprint text");
  for (const auto *kept :
       {"(uuid \"c1\")", "(uuid \"b1\")", "(model ", "exclude_from_bom", "(offset 0.1 0)",
        "(remove_unused_layers no)", "(duplicate_pad_numbers_are_jumpers no)"})
    expect(has(text, kept), std::string("lost ") + kept);
  expect(count(text, "(pad ") == 4 && text.starts_with("(footprint \"TO-92_Test\""), "footprint text");
  // Width is stored along the pad's own axis. An oval drill must not turn round.
  expect(has(text, "(drill oval 0.6 0.8)"), "oval drill text");
  expect(rejects([] { parseFootprint("(kicad_pcb (version 1))"); }), "other file type");
}

void templatesAndChecks()
{
  for (const auto *kind : {"resistor", "header", "blank"}) {
    const auto doc =
      execute({{"action", "template"}, {"kind", kind}, {"name", "My_Part"}}).at("component");
    expect(doc.at("name") == "My_Part" && doc.at("format") == "openscad.component/1", "template name");
    expect(doc.at("land").at("name") == "My_Part", "template footprint name");
    if (std::string_view(kind) == "blank") {
      expect(doc.at("symbol").at("pins").empty() && doc.at("land").at("pads").empty(), "blank is empty");
      continue;
    }
    // Silkscreen ink must stay off the copper that gets soldered.
    for (const auto& ink : doc.at("land").at("graphics")) {
      if (ink.at("layer") != "F.SilkS") continue;
      const auto half = ink.at("strokeWidth").get<double>() / 2;
      const auto clear = [&](const Json& pad, double x1, double y1, double x2, double y2) {
        const auto reach = [&](const char *size) { return pad.at(size).get<double>() / 2 + half; };
        const auto x = pad.at("x").get<double>(), y = pad.at("y").get<double>();
        return std::max(x1, x2) < x - reach("width") || std::min(x1, x2) > x + reach("width") ||
               std::max(y1, y2) < y - reach("height") || std::min(y1, y2) > y + reach("height");
      };
      const auto at = [&](const char *key) { return ink.at(key).get<double>(); };
      const double x1 = at("x1"), y1 = at("y1"), x2 = at("x2"), y2 = at("y2");
      for (const auto& pad : doc.at("land").at("pads"))
        expect(ink.at("kind") == "line" ? clear(pad, x1, y1, x2, y2)
                                        : clear(pad, x1, y1, x2, y1) && clear(pad, x1, y2, x2, y2) &&
                                            clear(pad, x1, y1, x1, y2) && clear(pad, x2, y1, x2, y2),
               std::string(kind) + " silkscreen crosses a pad");
    }
    const auto result = execute({{"action", "export"}, {"component", doc}});
    expect(result.at("valid") == true && result.at("violations").empty(),
           std::string(kind) + " is valid");
    const auto back = execute({{"action", "import"},
                               {"symbolLibrary", result.at("symbolLibrary")},
                               {"footprint", result.at("footprint")}});
    expect(back.at("component") == doc, std::string(kind) + " survives export and import");
    expect(back.at("symbols") == Json({"My_Part"}), "import lists names");
  }
  const auto good = execute({{"action", "template"}, {"kind", "resistor"}}).at("component");
  expect(good.at("symbol").at("pins").size() == 2 && good.at("land").at("pads").size() == 2,
         "resistor pins");
  const auto violation = [&](const std::string& type, const std::function<void(Json&)>& change) {
    auto bad = good;
    change(bad);
    const auto result = check(bad);
    bool found = false;
    for (const auto& item : result.at("violations")) found = found || item.at("type") == type;
    expect(result.at("valid") == false && found, "expected violation " + type);
    const auto exported = execute({{"action", "export"}, {"component", bad}});
    expect(exported.at("valid") == false && !exported.contains("symbolLibrary") &&
             !exported.contains("footprint"),
           "invalid component is not exported: " + type);
  };
  violation("name", [](Json& c) { c["name"] = ""; });
  violation("name", [](Json& c) { c["name"] = "a/b"; });
  violation("name", [](Json& c) { c["land"]["name"] = "a\nb"; });
  violation("reference", [](Json& c) { c["reference"] = ""; });
  violation("duplicate_pin", [](Json& c) { c["symbol"]["pins"][1]["number"] = "1"; });
  violation("pin_number", [](Json& c) { c["symbol"]["pins"][1]["number"] = ""; });
  violation("pin_type", [](Json& c) { c["symbol"]["pins"][0]["type"] = "magic"; });
  violation("pin_shape", [](Json& c) { c["symbol"]["pins"][0]["shape"] = "magic"; });
  violation("pin_rotation", [](Json& c) { c["symbol"]["pins"][0]["rotation"] = 45; });
  violation("pad_size", [](Json& c) { c["land"]["pads"][0]["width"] = 0; });
  violation("pad_type", [](Json& c) { c["land"]["pads"][0]["type"] = "magic"; });
  violation("pad_shape", [](Json& c) { c["land"]["pads"][0]["shape"] = "magic"; });
  violation("pad_layers", [](Json& c) { c["land"]["pads"][0]["layers"] = Json::array(); });
  violation("pad_drill", [](Json& c) { c["land"]["pads"][0]["drill"] = 0.5; });  // SMD pad with a hole
  violation("pad_drill", [](Json& c) {  // hole as large as the pad leaves no annular ring
    auto& pad = c["land"]["pads"][0];
    pad["type"] = "thru_hole";
    pad["layers"] = {"*.Cu", "*.Mask"};
    pad["drill"] = pad["width"];
  });
  violation("name", [](Json& c) { c["name"] = "Lib:R"; });
  violation("unit", [](Json& c) { c["symbol"]["graphics"][0]["unit"] = -1; });
  violation("unit", [](Json& c) { c["symbol"]["pins"][0]["style"] = 1001; });
  violation("stroke", [](Json& c) { c["symbol"]["graphics"][0]["strokeType"] = ""; });
  violation("stroke", [](Json& c) { c["land"]["graphics"][0]["strokeType"] = "solid) (x"; });
  violation("fill", [](Json& c) { c["symbol"]["graphics"][0]["fill"] = "none) (x"; });
  violation("coordinate", [](Json& c) { c["symbol"]["pins"][0]["x"] = 1e7; });
  violation("graphic", [](Json& c) { c["symbol"]["graphics"][0]["kind"] = "magic"; });
  violation("extra", [](Json& c) { c["symbol"]["extra"] = {"(a) (pin"}; });  // must be one whole list

  // The same pin number on two units or body styles, and several pads with one number, are normal.
  auto shared = good;
  auto second = shared.at("symbol").at("pins")[0];
  second["unit"] = 2;
  shared["symbol"]["pins"].push_back(second);
  shared["land"]["pads"].push_back(shared.at("land").at("pads")[0]);
  expect(check(shared).at("valid") == true, "shared pins and pads are allowed");

  // Mounting pads have no pin, and a symbol can be finished before its footprint.
  auto loose = good;
  loose["land"]["pads"][1]["number"] = "MP";
  const auto loosely = execute({{"action", "export"}, {"component", loose}});
  expect(loosely.at("valid") == true && loosely.at("warnings").size() == 2 &&
           byKey(loosely.at("warnings"), "type", "unmatched_pin").at("item") == "symbol.pins[1]" &&
           byKey(loosely.at("warnings"), "type", "unmatched_pad").at("item") == "land.pads[1]",
         "pins and pads that do not match are warnings");

  // KiCad's own libraries use a negative width for no outline and size 0 for invisible pin text.
  auto odd = good;
  odd["symbol"]["graphics"][0]["strokeWidth"] = -0.0001;
  odd["symbol"]["pins"][0]["nameSize"] = 0;
  expect(check(odd).at("valid") == true, "KiCad conventions are allowed");

  // A component without a footprint drawing exports the symbol only.
  auto bare = good;
  bare["land"]["pads"] = Json::array();
  const auto only = execute({{"action", "export"}, {"component", bare}});
  expect(only.at("valid") == true && only.contains("symbolLibrary") && !only.contains("footprint"),
         "symbol without pads");
  const auto half = execute({{"action", "import"}, {"footprint", module}}).at("component");
  expect(half.at("name") == "TO-92_Test" && half.at("symbol").at("pins").empty(),
         "footprint only import");
  expect(execute({{"action", "export"}, {"component", half}}).contains("footprint"),
         "footprint only export");

  const auto merged = execute({{"action", "export"}, {"component", good}, {"symbolLibrary", library}});
  expect(symbolNames(merged.at("symbolLibrary").get<std::string>()).size() == 3, "export into library");
  expect(rejects([&] { execute({{"action", "check"}, {"component", good}, {"typo", 1}}); }),
         "unknown field");
  expect(
    rejects([] { execute({{"action", "nope"}}); }) && rejects([] { execute({{"action", "import"}}); }),
    "bad requests");
  expect(rejects([] { execute({{"action", "template"}, {"kind", "nope"}}); }), "unknown template");
}
}  // namespace

int main()
{
  group("sexpr", sexpr);
  group("symbol import", symbolImport);
  group("symbol round trip", symbolRoundTrip);
  group("versions", versions);
  group("footprint", footprintImport);
  group("templates and checks", templatesAndChecks);
  if (failures) std::cerr << failures << " expectation(s) failed\n";
  return failures ? 1 : 0;
}
