# EDA Studio 1.4

Run `openscad-eda-studio` in a terminal and open the complete URL it prints in a local browser. Keep the URL private. Stop the process with Ctrl+C. The URL changes on restart. The executable serves embedded assets and a bounded, same-origin JSON endpoint on an ephemeral IPv4 loopback port. It needs neither Node nor a cloud service at runtime. The OpenSCAD editor and the Qt build remain separate.

The workspace starts with [a divider](examples/eda-create.json). Open an existing project snapshot, or choose **New sheet** to start an empty schematic. All changes stay in that browser tab until downloaded. Use **Save project** and **Save library** separately before opening another file or closing the tab. To exchange edits with an agent, save a snapshot, run the agent on that file and open the newly published revision. There is no inter-tab or MCP live lock. Browser downloads follow browser settings.

## Editing

- **Schematic** supports pointer dragging, numeric positions, references, values, inserting parts and junctions, joining explicit terminal dots, and removing wires. Add a voltage source and resistor to a new sheet. The first junction is ground. Join their upper terminals, then join each lower terminal to ground. Apply the batch when all checks pass. Wires crossing on screen never join on their own. The GUI draws a flat overview and indicates hidden port wires. Use the project API for hierarchy and named junctions. The original SVG export uses its own layout.
- **PCB layout** uses an existing rectangular board and its placements. Pick a trace or start at a pad. Click interior waypoints and an end pad. Inspect the ID, net, layer, width and XY path. Preview and review DRC before apply. Picking a pad may select an existing trace on its net. **Start route** creates a new ID. Use **Back one point** while drawing. Board editing is manual, with one route per proposal. Planes are not painted. Changing visible copper never creates electrical endpoints.
- **Place component** imports a KiCad symbol and footprint of at most 1 MiB each, connects the pins and puts the part on the board. Choose side, angle, overhang, height and an optional SPICE model. Review the findings before applying. See [Component editor](COMPONENT.md).
- **Library** supports search, editing a component as JSON, upsert, removal, local library files and adding a linear instance to the schematic. Library changes take effect in memory on upsert/remove. Instances are copies. Place and connect a new part in the same schematic batch. Use catalog instantiate with a placement for a board proposal.
- **Analysis** runs DC operating point or a uniform DC sweep on the derived circuit. An optional Shockley diode from an existing net to ground is a local analysis variant. Use **Save samples** for the complete grid, including currents. The display shows the last point. For linear AC and transient use [EDA Core](EDA.md).
- **Mechanical** checks the assembly against enclosure dimensions, imports its own STEP output and offers the download on success. Results refer to the board, component clearance boxes and a rectangular shell. A fit check does not certify PCB manufacturability.

Ctrl+Enter applies, Ctrl+Z undoes, Ctrl+Y redoes, Escape discards the pending preview. Text inputs retain their native keyboard editing. Undo and redo are project events. A failed preview never changes the underlying file.

## Reproduce from PowerShell 7

Build the standalone C++23 project following [the build guide](README.md). For exact mechanical operations pass `-DOpenCASCADE_DIR=<SDK directory containing OpenCASCADEConfig.cmake>` to CMake. The SDK must export TKDESTEP, TKPrim, TKBO and TKBool. The smaller OCCT23Geometry package selected with OPENSCAD_AGENT_OCCT23 handles segment distances independently. Check `mechanical` status for the solid backend. Missing SDK yields available=false. No mesh conversion is used.

```powershell
$a = "./build/agent/openscad-agent.exe"
$d = (New-Item -ItemType Directory ("studio-" + [guid]::NewGuid())).FullName
& $a help
& $a doctor
& $a --root $d studio --output divider.json
& $a --root $d editor '{"action":"view","path":"divider.json"}'
& $a --root $d editor '{"action":"preview","path":"divider.json","expectedRevision":0,"operations":[{"op":"move","collection":"parts","id":"upper","x":245,"y":60}]}'
& $a --root $d editor '{"action":"apply","path":"divider.json","expectedRevision":0,"operations":[{"op":"move","collection":"parts","id":"upper","x":245,"y":60}]}' --output moved.json
& $a --root $d routing '{"action":"preview","path":"moved.json","expectedRevision":1,"id":"t2","net":"mid","width":0.5,"mode":"45","points":[[22,15],[25,17],[27,15]]}'
& $a --root $d catalog --output parts.json
& $a --root $d catalog '{"action":"upsert","libraryPath":"parts.json","expectedRevision":0,"component":{"id":"r2k","type":"R","value":2000,"footprint":"AXIAL_10"}}' --output more.json
& $a --root $d catalog '{"action":"instantiate","libraryPath":"more.json","expectedRevision":1,"path":"moved.json","expectedProjectRevision":1,"id":"r2k","part":{"id":"extra","sheet":"main","name":"R3"}}'
& $a --root $d nonlinear --input agent/examples/nonlinear.json --output diode.json
& $a mechanical '{"action":"status"}'
& $a --root $d mechanical '{"path":"moved.json","housing":{"width":56,"height":44,"depth":24},"stepRoundtrip":true}' --output model.step
```

## Shared API and MCP

Use `OpenSCAD::Studio` and `studio/studio.h` for `scadagent::studio::dispatch({{"tool",name},{"arguments",args}})`. The SDK and browser accept inline JSON only. The SDK also accepts `eda`. Each module has a separate static library and public header. CLI and MCP add workspace file resolution and fresh output publication. See [session semantics](EDA.md) for paths, limits and revision history. The command names and arguments match MCP tools/call. Subscribe to openscad://session to observe successful publications and answer roots/list when advertising roots. A CLI exit of 3 indicates a negative validation or availability result. MCP clients must inspect valid/available in structuredContent in addition to isError.

| Tool | Contract |
|---|---|
| studio | demo by default, or open with project or path. Returns an inspected project. CLI/MCP output saves a snapshot. The tool never starts a browser. |
| editor | view returns layout with optional generated positions. preview/apply require expectedRevision and an operations array. move takes collection, id, x, y. put takes collection and complete item. connect takes id, sheet, from and to. delete takes collection and id. Supported collections are parts and junctions, plus wires for deletion. Coordinates are drawing units separate from board mm. |
| routing | view returns expanded board and nets. preview/apply take expectedRevision, id, net, width, points and optional layer, mode, grid. Modes are direct, orthogonal and 45. Grid snaps interior waypoints and orthogonal bend midpoints. Endpoints stay exact. Apply publishes the project only after checks. |
| catalog | list/search/upsert/remove/instantiate. Inline library format openscad.components/1 or libraryPath. Supply expectedRevision for mutations. Search by query, type, footprint or model. Use id for removal. Instantiate returns proposed changes. Optional placement needs id, x, y and optional rotation. Preview a completed batch with eda before applying. Only R/L/C/V/I instantiate in v1. |
| nonlinear | Flat components use name, type, a, b and SI value. D uses positive is and n, defaults 1e-14 A and 1. Fixed 27 °C. Only DC OP and sweep with type dc, source, start, stop, step. Dense damped Newton with iterations 1–100 and damping in (0,1]. KCL limit 1e-10 A and branch KVL limit 1e-8 V. Capacitors are open and inductors short at DC. Singular, unsupported and nonconvergent runs throw without partial samples. |
| mechanical | status checks the SDK. check takes project, optional housing and stepRoundtrip. Validate solid_valid, violations and step_roundtrip before export. Round-trip checks solid count, validity and volume with relative tolerance 1e-9 and a small absolute floor. STEP headers may contain timestamps. No exact component bodies, routing, drill cuts, detailed standoffs, fillets or product tree. |

## Integration tests

Run CTest with the renderer and ngspice paths configured. Additional tests use Node, Playwright and a local Chromium browser. Set CHROME_BIN for the external browser executable and make playwright resolvable by Node. Set OPENSCAD_BIN and NGSPICE_BIN to the actual executables. Set REQUIRE_STEP=1 to require the solid backend.

```powershell
node agent/tests/studio-transport.cjs build/agent/openscad-agent.exe build/studio/transport
node agent/tests/studio-browser.cjs build/agent/openscad-eda-studio.exe build/studio/ui
```
