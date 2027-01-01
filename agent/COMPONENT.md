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
- A placed component has part type `U` and no electrical model. Analysis stops until `excludeFromSim` is set. The result then lists it under `excluded`. A component with exactly the pins 1 and 2 can instead be used by a part of type R, L, C, V or I through the part's `component` field. That part keeps its model.
- `height` is the height above the board in mm. The 3D preview shows a block of that height over the courtyard. `case` and `fit` need it.

Pads may be circles, ovals, rectangles or rounded rectangles at any angle, on the top or bottom copper, with round plated or unplated holes. These are refused with a message: custom, trapezoid and chamfered pads, slots, copper that is offset from its hole, copper rings on unplated holes, and more than 512 pads. Parts are placed on the top side in steps of 90 degrees, and the courtyard must lie inside the board. Solder paste, mask and silkscreen details of the footprint are not exported. The modules `copper`, `stackup`, `finish`, `zones`, `dfm` and `boardem` accept round pads only and say so. `mechanical` has no solid for custom footprints.

## Use in KiCad

Add the `.kicad_sym` file under Preferences, Manage Symbol Libraries. Put the `.kicad_mod` file in a folder whose name ends in `.pretty` and add that folder under Manage Footprint Libraries. Set the `footprint` field to `LIBRARY:NAME` with the library nickname used there.

## Tests

`agent-component` covers the document and file formats. `agent-custom` covers library parts from connectivity to the Gerber readback. `agent-component-files` publishes through CLI and MCP. `agent-component-kicad` is registered only when `KICAD_TEST_EXECUTABLE` points to `kicad-cli`. It lets KiCad read and save the exported files, then compares them. Check [EDA_PARITY_MATRIX.md](../EDA_PARITY_MATRIX.md) for what was run.
