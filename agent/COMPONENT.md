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

## Use in KiCad

Add the `.kicad_sym` file under Preferences, Manage Symbol Libraries. Put the `.kicad_mod` file in a folder whose name ends in `.pretty` and add that folder under Manage Footprint Libraries. Set the `footprint` field to `LIBRARY:NAME` with the library nickname used there.

## Tests

`agent-component` covers the document and file formats. `agent-component-files` publishes through CLI and MCP. `agent-component-kicad` is registered only when `KICAD_TEST_EXECUTABLE` points to `kicad-cli`. It lets KiCad read and save the exported files, then compares them. Check [EDA_PARITY_MATRIX.md](../EDA_PARITY_MATRIX.md) for what was run.
