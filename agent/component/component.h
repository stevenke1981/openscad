#pragma once

#include "agent.h"

#include <string>
#include <string_view>

// Component library editor core. Pure values, no files, Qt, session or renderer.
//
// A component document ("openscad.component/1") holds one schematic symbol and one footprint.
// Lengths are mm, angles are degrees. Symbol Y points UP, footprint Y points DOWN, exactly as in
// the KiCad files, so no sign changes happen between the document and the files.
//
// {
//   "format": "openscad.component/1",
//   "name": "R_Custom",            symbol name without library nickname
//   "reference": "R",              reference prefix
//   "value": "R_Custom",
//   "footprint": "Lib:Name",       assigned footprint, may be ""
//   "datasheet": "", "description": "", "keywords": "",
//   "symbol": {
//     "version": 20231120,         kicad_symbol_lib version of the file to write
//     "hidePinNumbers": false, "hidePinNames": false, "pinNameOffset": 0.508,
//     "inBom": true, "onBoard": true, "excludeFromSim": false,
//     "pins": [ {"number":"1","name":"A","type":"passive","shape":"line","x":0,"y":3.81,
//                "rotation":270,"length":1.27,"hidden":false,"unit":1,"style":1,
//                "nameSize":1.27,"numberSize":1.27,"extra":[]} ],
//     "graphics": [ see below, each with "unit" (0 = all units), "style" (0 = all), "extra" ],
//     "properties": [ {"key":"Reference","x":2.032,"y":0,"rotation":90,"size":1.27,
//                      "hidden":false,"extra":[]} , custom ones also carry "value" ],
//     "extra": []
//   },
//   "land": {                      the footprint (".kicad_mod")
//     "version": 20240108, "name": "R_Custom", "layer":"F.Cu", "description":"", "tags":"",
//     "attribute": "smd",          smd | through_hole | none
//     "pads": [ {"number":"1","type":"smd","shape":"rect","x":-0.9,"y":0,"rotation":0,
//                "width":1,"height":1.4,"drill":0,"drillHeight":0,"roundness":0.25,
//                "layers":["F.Cu","F.Paste","F.Mask"],"extra":[]} ],
//     "graphics": [ see below, each with "layer" and "extra" ],
//     "properties": [ {"key":"Reference","value":"REF**","x":0,"y":-1.65,"rotation":0,
//                      "layer":"F.SilkS","size":1,"thickness":0.15,"hidden":false,"extra":[]} ],
//     "extra": []
//   }
// }
//
// symbol.graphics kinds (common fields strokeWidth, strokeType, fill none|outline|background):
//   rectangle x1 y1 x2 y2 | circle x y radius | arc x1 y1 xm ym x2 y2 | polyline points [[x,y],..]
//   text text x y rotation size     (rotation in degrees in the document. KiCad symbol text stores
//                                    tenths of a degree: (at x y 900) is 90 degrees.)
// land.graphics kinds (common fields strokeWidth, strokeType, layer, fill true|false):
//   line x1 y1 x2 y2 | rect x1 y1 x2 y2 | circle x y xe ye (centre and a point on the circle)
//   arc x1 y1 xm ym x2 y2 | poly points | text text x y rotation size thickness  (fp_text user)
//
// "extra" holds verbatim S-expressions, one string per child the editor does not model. They are
// written back unchanged, so opening and saving a foreign file does not lose data.
namespace scadagent::component {

// actions (unknown actions and unknown request fields throw std::invalid_argument):
//   {"action":"template","kind":"resistor"|"header"|"blank","name"?}        -> {"component":doc}
//   {"action":"check","component":doc}                  -> {"valid","violations","warnings"}
//        Entries are {"type","item","message"}, where item is a path such as "symbol.pins[1]".
//        Only violations make a document invalid. Pins and pads without a partner are warnings.
//   {"action":"export","component":doc,"symbolLibrary"?}
//        -> {"valid","violations","warnings","symbolLibrary":text,"footprint":text} (no texts if
//        invalid). With "symbolLibrary" (existing library text) the symbol of the same name is replaced
//        in place or appended. All other symbols and the library header stay as they are. Throws if the
//        library is older than KiCad 8 or older than the format of the symbol.
//   {"action":"import","symbolLibrary"?,"symbol"?,"footprint"?}  (at least one text)
//        -> {"component":doc,"symbols":[names in library]}. "symbol" selects one by name, the
//        default is the first. A missing side is filled from the blank template.
Json execute(const Json& request);

Json check(const Json& component);

// Symbol side. parseSymbol throws for a missing name and for symbols that use "extends".
Json symbolNames(std::string_view library);
Json parseSymbol(std::string_view library, std::string_view name);  // whole doc, land is absent
std::string writeSymbol(const Json& component, std::string_view existingLibrary = {});

// Footprint side. parseFootprint returns the "land" object.
Json parseFootprint(std::string_view text);
std::string writeFootprint(const Json& component);

}  // namespace scadagent::component
