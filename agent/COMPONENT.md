# Component editor and KiCad files

One component document (`openscad.component/1`) holds a schematic symbol and a footprint. The library target `OpenSCAD::Component`, the `component` command in CLI and MCP, and the Component tab in the Qt workbench share the same code. The full field list is in [component.h](component/component.h). Lengths are mm and angles are degrees. Symbol Y points up, footprint Y points down, as in KiCad files.

## Command

```powershell
$agent = "./build/agent/openscad-agent.exe"
& $agent --root $dir component '{"action":"template","kind":"resistor","name":"R_Shunt"}' --output shunt.json
& $agent --root $dir component '{"action":"check","path":"shunt.json"}'
& $agent --root $dir component '{"action":"export","path":"shunt.json"}' --output R_Shunt
& $agent --root $dir component '{"action":"import","libraryPath":"R_Shunt.kicad_sym","footprintPath":"R_Shunt.kicad_mod"}'
```

- `template` accepts `resistor`, `header` or `blank`.
- `check` returns `valid`, `violations` and `warnings`. An invalid component has exit status 3. Pins and pads without a partner are warnings and do not block an export.
- `export` returns both texts. With `output` it publishes `NAME.kicad_sym` and `NAME.kicad_mod` together. It never replaces a file and refuses an invalid component.
- `export` with `symbolLibrary` or `libraryPath` replaces or appends one symbol in a copy of that library. Other symbols stay as they are. A library saved before KiCad 8, or in an older format than the symbol, is refused, because KiCad would then reject the whole file. Save that library with the newer KiCad first, or export to a new file.
- `import` reads a symbol, a footprint or both. `symbol` selects one by name. Inputs from the workspace are limited to 1 MiB.

Files from KiCad 6 and later can be read. Exports use the KiCad 8 format or newer. Children that the editor does not model are kept as text in `extra` and written back. Symbols that use `extends` are rejected. Import their parent instead.

## Editor

Open the Component tab in `openscad-eda-qt` or in the OpenSCAD dock. Start from New or open a `.kicad_sym` or `.kicad_mod` file. Place pins, pads and shapes on the canvas, or use the Pins, Pads, Item and Fields tabs. The Issues tab lists problems, and a double click selects the item. Symbol and footprint are saved separately. Saving a symbol into an existing library replaces or appends that symbol only. The editor asks before it replaces something it did not open, or discards changes.

Shapes are resized through their fields. Custom pads show their anchor only. Bezier curves are kept but not drawn.

## Use in a project and on the board

The Place button in the editor puts the component into the shared live project. Choose the reference, sheet, a net or "(no connect)" for every pin, the position and the height. Place adds the library entry, part, wires, board position and traces as one revision, so one Undo removes all of it. The project does not change while a check fails.

The same step in CLI and MCP is the `eda` action `place`. It changes nothing and returns `changes` for `apply`:

```powershell
& $agent --root $dir component '{"action":"template","kind":"resistor","name":"R_Shunt"}' --output shunt.json
& $agent --root $dir eda --input agent/examples/eda-create.json --output divider.json
$placed = & $agent --root $dir eda --input agent/examples/place-component.json | ConvertFrom-Json
@{action="apply"; path="divider.json"; expectedRevision=0; changes=$placed.changes} | ConvertTo-Json -Depth 64 | & $agent --root $dir eda --input - --output placed.json
& $agent --root $dir eda '{"action":"manufacture","path":"placed.json"}' --output board
```

- The project keeps its own copy of the component under a library ID. Later edits in the editor do not change it. Place the new version under another ID, or replace the `library` entry.
- `connect` maps pin numbers to net names. Existing nets are reused and a new name becomes a named junction. List open pins in `part.noConnect`.
- `route` connects the new pads with the board router. Without it, the preview reports the open pads, and `apply` needs the traces in the same request.
- `height` is the height above the board in mm.
- `placement` takes any `rotation` from 0 up to 360 degrees, `side` `top` or `bottom`, and `overhang`. A bottom part is mirrored in X, then rotated, as seen from the top. Its surface pads need a board with at least 2 `layers`. `overhang: true` lets the body pass the board edge. Copper and holes still have to stay inside. Positions are rounded to 0.0001 mm.

Instead of step one, `componentPath` can name a component saved by `import`. The browser Studio has the same step under Library, Place component. It reads files up to 1 MiB.

### Simulation model

Add `model` to give the part a SPICE subcircuit. The text is stored in the project:

```json
"model": {"spice": ".SUBCKT REG IN GND OUT\nE1 OUT GND IN GND 0.66\nR1 IN GND 10k\n.ENDS", "pins": {"1": "IN", "2": "GND", "3": "OUT"}}
```

- `name`, `pins` and `params` default to the symbol fields `Sim.Name`, `Sim.Pins` and `Sim.Params`. `Sim.Library` is a file name and is never read.
- The model takes part in `solve` and in the exported netlist. Results hold the pin currents as `u1.3`, positive from the net into the part.
- Diodes, bipolar transistors and level 1 MOS transistors accept the `.MODEL` parameters that [devices.h](electrical/devices.h) lists. Parameters without effect at the operating point at 27 °C are listed in the result and as an ERC warning. The netlist keeps them. Parameters that would change it, and unknown ones, are refused.
- Capacitances of a `.MODEL` stay at their zero bias value in `solve`. ngspice uses the voltage dependent ones from the exported netlist.
- A vendor `.MODEL` on its own needs a `.SUBCKT` around a D, Q or M line that uses it. VDMOS, JFET and behavioural B sources are not supported.
- A part without a model stops the analysis until `excludeFromSim` is set. The result then lists it under `excluded`. A component with exactly the pins 1 and 2 can instead be used by a part of type R, L, C, V or I through the part's `component` field. That part keeps its own model.

### 3D body

`case`, `fit` and `mechanical` need `height` or `mesh`. With `height` alone the body is a package of the F.Fab size (else the courtyard less 0.25 mm) with a pin 1 mark, leads to surface pads and pins through drilled pads. It is a plain block, so an angled connector or a TO-220 needs a mesh.

`mesh` is a closed triangle mesh of up to 20,000 points and 40,000 faces. Read it from a STEP or STL file in the workspace:

```powershell
& $agent --root $dir component '{"action":"body","modelPath":"part.step","component":{...}}'
```

STEP needs a build with OpenCASCADE. `.wrl` is not read. `offset`, `rotation` and `scale` follow KiCad and come from the `(model ...)` line of `component` when given. A project file holds at most 900 KiB, and one mesh takes several KB to over 100 KB.

### Pads and holes

All KiCad pad shapes are accepted: circle, oval, rectangle, rounded and chamfered rectangle, trapezoid and custom, at any angle and with copper offset from the hole. Curves in custom pads are approximated outwards by at most 0.005 mm. Holes may be round or slotted, plated or not. Copper of one pad number around an unplated hole may touch it. Copper of other nets keeps the clearance. Refused are footprints without a copper pad, more than 512 pads or unplated holes, pad stacks with a different shape per layer, and surface pads on both sides at once.

The Gerber files draw such pads with aperture macros and regions. Slots are `G85` in the drill file, and unplated holes go to `-NPTH.drl`. Readback checks both. `pnp.csv` has a `Side` column and states the design angle. The position file of KiCad shows that angle plus 180 degrees for bottom parts. Ask the assembly house which one it expects.

`copper`, `stackup`, `finish`, `zones`, `planes`, `dfm`, `boardem` and `x2` take these pads and holes. `copper`, `stackup`, `finish` and `assembly` place parts on both sides. A library part has a solid there when it has `height` or `mesh`. `precision` mounts catalog packages only. `cam` reads the aperture macros of X2 files but does not draw lines with them. The housing of `copper` holds the board directly on its floor, so bottom parts collide with it. Use `case` for a housing with standoffs.

Solder paste, mask details and silkscreen of the footprint are not exported. Copper that a footprint gives a plated hole on one side only is drawn on all layers.

## Use in KiCad

Add the `.kicad_sym` file under Preferences, Manage Symbol Libraries. Put the `.kicad_mod` file in a folder whose name ends in `.pretty` and add that folder under Manage Footprint Libraries. Set the `footprint` field to `LIBRARY:NAME` with the library nickname used there.

## Tests

`agent-component` covers the document and file formats. `agent-custom` covers library parts from connectivity to the Gerber readback. `agent-land`, `agent-pads`, `agent-boardshapes`, `agent-fabshapes`, `agent-sides`, `agent-bodies`, `agent-simmodel` and `agent-padmodules` cover pads, checks, manufacturing files, placement, bodies, models and the other board modules. `agent-studio-place` places a component through the HTTP server of Studio. `agent-component-files` publishes through CLI and MCP. `agent-component-kicad` is registered only when `KICAD_TEST_EXECUTABLE` points to `kicad-cli`. It lets KiCad read and save the exported files, then compares them. Check [EDA_PARITY_MATRIX.md](../EDA_PARITY_MATRIX.md) for what was run.
