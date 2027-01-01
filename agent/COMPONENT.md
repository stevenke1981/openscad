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
- `check` returns `valid` and `violations`. An invalid component has exit status 3.
- `export` returns both texts. With `output` it publishes `NAME.kicad_sym` and `NAME.kicad_mod` together. It never replaces a file and refuses an invalid component.
- `export` with `symbolLibrary` or `libraryPath` replaces or appends one symbol in a copy of that library. Other symbols stay as they are.
- `import` reads a symbol, a footprint or both. `symbol` selects one by name. Inputs from the workspace are limited to 1 MiB.

Children that the editor does not model are kept as text in `extra` and written back. Symbols that use `extends` are rejected. Import their parent instead.

## Use in KiCad

Add the `.kicad_sym` file under Preferences, Manage Symbol Libraries. Put the `.kicad_mod` file in a folder whose name ends in `.pretty` and add that folder under Manage Footprint Libraries. Set the `footprint` field to `LIBRARY:NAME` with the library nickname used there.

## Tests

`agent-component` covers the document and file formats. `agent-component-files` publishes through CLI and MCP. `agent-component-kicad` is registered only when `KICAD_TEST_EXECUTABLE` points to `kicad-cli`. It lets KiCad read and save the exported files, then compares them. Check [EDA_PARITY_MATRIX.md](../EDA_PARITY_MATRIX.md) for what was run.
