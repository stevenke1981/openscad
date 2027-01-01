# EDA Core v1

The headless C++23 source target `OpenSCAD::EDA` is usable with `add_subdirectory(agent)`. Public in-memory entry point in `eda/project.h` is `scadagent::eda::execute(const Json& request)`. Input and result are values. No Qt, renderer, simulator installation or mutable session is required. Failures throw exceptions, including invalid references and rejected edits. Clients should catch `std::exception`. Compile the caller with the same C++ and JSON configuration. The versioned JSON contract is the interchange boundary. No cross-toolchain binary ABI is promised.

The CLI and MCP use the same Session dispatch. For `eda`, Session resolves a flat workspace `path` to the SDK's inline `project` and `casePath` to `caseSource`. It strips `output` and publishes to a new flat file after successful processing. Paths must use ASCII letters, digits, underscore, hyphen or dots. Inputs are limited to 1 MiB, with at most 64 nested JSON levels. Use a trusted single-writer workspace. Check the latest selected revision yourself when branching from an older immutable file. No server-wide lock or automatic latest pointer exists.

## Electrical target

`OpenSCAD::Electrical` holds the part of this interface that needs no board: create, inspect, preview, apply, undo, redo, schematic, netlist, solve, csv and waveform. `OpenSCAD::EDA` links it and adds the board. Both use `openscad.eda/1` and the same request fields. Call `scadagent::electrical::execute(const Json& request)` from `electrical/electrical.h`.

The target builds alone. `openscad-electrical` reads one request from stdin and writes the result.

```powershell
cmake -S agent/electrical -B build/electrical -G Ninja -DNGSPICE_TEST_EXECUTABLE=/path/to/ngspice_con.exe -DFORMA_TEST_EXECUTABLE=/path/to/forma-cli.exe
cmake --build build/electrical
ctest --test-dir build/electrical --output-on-failure
```

A project with a board can be read and analysed. The report then has `boardChecked: false`, and edits are refused. The two cross-check tests are registered only when their executables are found.

## Walkthrough in PowerShell 7

Run from the checkout. The fresh directory prevents accidental overwrites.

```powershell
$agent = "./build/agent/openscad-agent.exe"
$dir = (New-Item -ItemType Directory ("eda-" + [guid]::NewGuid())).FullName
& $agent --root $dir eda --input agent/examples/eda-create.json --output divider.eda.json
& $agent --root $dir eda '{"action":"solve","path":"divider.eda.json"}'
& $agent --root $dir eda --input agent/examples/eda-preview.json
$edit = Get-Content agent/examples/eda-preview.json -Raw | ConvertFrom-Json
$edit.action = "apply"
& $agent --root $dir eda ($edit | ConvertTo-Json -Depth 10) --output next.json
& $agent --root $dir eda '{"action":"solve","path":"next.json"}'
& $agent --root $dir eda '{"action":"undo","path":"next.json","expectedRevision":1}' --output undo.json
& $agent --root $dir eda '{"action":"redo","path":"undo.json","expectedRevision":2}' --output redo.json
& $agent --root $dir eda '{"action":"schematic","path":"next.json"}' --output schematic.svg
& $agent --root $dir eda '{"action":"pcb","path":"next.json"}' --output board.scad
& $agent --root $dir eda '{"action":"case","path":"next.json","housing":{"width":60}}' --output case.scad
& $agent --root $dir eda '{"action":"fit","path":"next.json","casePath":"case.scad"}'
& $agent --root $dir eda '{"action":"csv","path":"next.json","sweep":{"type":"dc","source":"V1","start":0,"stop":5,"step":0.1},"cursor":1.5}' --output sweep.csv
& $agent --root $dir eda '{"action":"waveform","path":"next.json","sweep":{"type":"dc","source":"V1","start":0,"stop":5,"step":0.1}}' --output sweep.html
& $agent --root $dir eda '{"action":"manufacture","path":"next.json"}' --output bundle.json
$bundle = Get-Content "$dir/bundle.json" -Raw | ConvertFrom-Json
@{action="verify"; path="next.json"; artifacts=$bundle.artifacts} | ConvertTo-Json -Depth 12 | & $agent --root $dir eda --input -
```

The original 5 V divider gives 2.5 V. Changing only lower R2 from 1000 to 2000 Ω gives 10/3 V. At 1.5 V input the cursor should read 1 V. A successful preview leaves both file content and MCP revision unchanged. In MCP, use tool name `eda` and pass the same JSON including any output filename in `arguments`.

## Project and edits

- `create` takes `id` and `design`. A saved snapshot contains `format: openscad.eda/1`, project id, `units` (length mm, angle deg, electrical SI), an immutable `origin`, chronological `events` and `revision`. Revisions count committed events. History is bounded at 256 events and 900 KiB. To compact, inspect and explicitly create a new project using the current design. Archive old snapshots to retain their history.
- IDs use 1–64 ASCII letters, digits, underscore or hyphen, unique in their collection. Do not reuse deleted IDs. A part has id, sheet, globally unique reference name, type R/L/C/V/I and numeric value in Ω/H/F/V/A, or type U for a component of the editor. V/I support ac magnitude, phase in degrees and pulse or sin waveform objects. Use SI seconds and Hz. Net 0 is ground.
- Required arrays are sheets, parts, junctions and wires. Example wire endpoints are `pin:upper.1`, `junction:tap` and `port:main.feed`. Each wire has id, sheet, from and to. Join by explicit endpoints. A named junction labels a net. Give boards stable named nets. A child sheet sets parent and maps a local port with `{"id":"in","name":"vin","parent_port":"main.feed"}`. Each end of a wire stays within its own sheet. Crossing coordinates have no electrical meaning. Distinct labels on a connected group or the same label on disconnected groups produce findings. Derived net IDs use labels or a deterministic member endpoint. Topology changes may change anonymous IDs.
- Optional `library` holds component editor documents as `{"id","component","height","model","mesh"}`. A part names one in `component`. Type U has the wire endpoint `pin:ID.NUMBER` for each pin number, a text `value`, `noConnect` with open pin numbers and `excludeFromSim`. Its placement takes the footprint from the component. Use `place` to add component, part, wires, placement and traces together. See [Component editor](COMPONENT.md).
- Optional board uses existing rectangular width, height, thickness, clearance, rules and layer conventions. Placement objects contain id, part ID, footprint, x, y, rotation from 0 up to 360 degrees, `side` top or bottom and `overhang`. Their names, values and nets are derived. Traces, vias and planes have stable IDs and existing board geometry. `netClasses` on design maps id and nets to minWidth in mm. Review connectivity, erc, drc and derived assembly in `report`.
- `preview` and `apply` require `expectedRevision` and 1–128 changes with collection, id and after. A routing-only transaction (traces and vias) may instead contain up to 1024 changes. The existing project byte limit still applies. Supply the entire replacement including id, a new object to insert, or null to delete. One target per batch. Board changes use collection board, id outline and a partial object of dimensions, layers or rules. Use collection references with a placement ID and `{"name":"R7"}` to back-annotate a part reference. No copper geometry determines a connection. Preview returns previous report, changed design, delta and proposed report. Apply refuses unresolved violations. Incomplete designs can be inspected and previewed. For partial routing, preview candidate polylines and commit the complete valid batch. Undo/redo require expectedRevision. A new apply discards the active redo branch while retaining past events.
- A validation report with valid false has CLI status 3. A rejected operation has status 1. The standalone doctor uses 2 for missing required dependencies. For electronic readiness inspect `electronics.eda` and `electronics.mna`. A saved file advances the session publication count independently of design history.

## Analysis and adapters

`mna` accepts a flat components array with name, type, a, b and value, plus optional analysis options as in [DC](examples/dc.json), [AC](examples/ac.json) and [pulse](examples/pulse.json). `eda` action solve derives the components. The linear solver uses double precision complex modified nodal analysis, independent sources and fixed-step backward Euler. Transient initial conditions default to a DC solution. Set uic true for zero initial energy. Samples start at one step. OP uses one dc sample at sweep=0. Positive device current flows from a to b. Names in results are lower-case. KCL residuals are in amperes and branch KVL residuals in volts. A failed solve returns no waveform. Stiff or fast signals require convergence checks at smaller steps. Work and storage limits apply.

Use `samples` with `result` and optional `cursor` to postprocess MNA JSON. Cursor interpolation is linear on DC/time and complex on log frequency. Supply output for CSV or send plot to waveform. Use `eda` actions csv and waveform directly for a project. Use solve for JSON, netlist for .cir and the separate spice tool for ngspice device models. Project schematic is a flat net-labelled SVG. The hierarchy stays in the project.

`case` accepts housing fields width and height (outer XY), depth (closed Z), wall, base, lid, clearance, headroom, standoff_height and corner_radius in mm. `fit` reads only literal assignments in the generated SCAD header with the original assignment syntax. It never executes or evaluates SCAD. Pass its returned proposal plus path to preview, check DRC and mechanical conflicts, then explicitly apply if appropriate. Re-run case after editing. The mechanical model is a clearance preview, with no general B-Rep collision solver. A custom part occupies its courtyard together with its mesh or generated body, in the placement check and in the case check. What passes through the board counts towards the standoff on the top side or the space above on the bottom side. Generated through-hole pins reach 1 mm. `mechanical` cuts the wall openings of the case into the tray.

The footprint catalog reports both body.z and body.mountedHeight. The latter includes the gap and markings in the generated model. For pcb or case, choose a new .glb output to render through OpenSCAD for display. The bounding box is centered, Y points up and units are metres. Single-layer PCB previews tint the substrate, conductor and component height bands. These colors convey no actual material, connectivity or measurement authority. A temporary STL is only used for visualization. Supply a new .scad output to keep the parametric source.

`bom` and `pnp` export CSV. Use a new extensionless manufacture output stem to publish the checked copper, outline, drill, BOM and PnP files together. Use a .json filename for the alternative JSON bundle of Gerber copperLayers in top-to-bottom order, outline, Excellon drill, bom and pnp. Verify compares those exact string fields to the project. It recognizes a bounded subset of emitted commands. Independent CAM verification, fabrication tolerances and manufacturer approval remain external. See the repository EDA_PARITY_MATRIX.md for scope.
