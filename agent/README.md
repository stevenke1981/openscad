# OpenSCAD Agent

[Rescue C](rescue-c/README.md) adds a four-layer ESP32-S3 probe, two firmware profiles, and a Qt console with an independent CLI and MCP server. Start with `openscad-rescue help` and `openscad-rescue doctor`.

Build [Rev B with a native USB-C receptacle, input protection, load-step and thermal simulation, independent CAM and STEP](POWERBOARD.md) using [powerboard-b.json](examples/powerboard-b.json).

Build the [four-layer USB-C 5 V to 3.3 V carrier](POWERBOARD.md) with the `powerboard` tool and [verification skill](skills/openscad-validation/SKILL.md).

Build the [two-layer RC filter and fabrication set](FILTER.md) and follow the [verification skill](skills/openscad-validation/SKILL.md).

For GPU field sweeps, device binning, BGA breakout, Gerber CAM comparison and sampled assembly motion, see [Validation](VALIDATION.md) and the [workflow skill](skills/openscad-validation/SKILL.md).

For sparse FEM, OpenCL FDTD, PDK selection and DC, HDI routing, Gerber X2, DFM and STEP part fit, see [Fabrication and analysis](FABRICATION.md) and the [workflow skill](skills/openscad-production/SKILL.md).

For 3D PCB fields, geometry-binned MOS models, stacked BGA fanout, connected zones and mask or silk finishes, see [PCB physics and manufacturing](PHYSICS.md) and the [workflow skill](skills/openscad-physics/SKILL.md).

For guided-wave dispersion, PDK corners, intrinsic MOS DC, HDI and BGA routing, Gerber regions and STEP housing checks, see [Advanced engineering tools](ADVANCED.md) and the [workflow skill](skills/openscad-advanced/SKILL.md).

For blind and buried vias, field impedance, delay balancing, dense routing, BSIM, copper and housing checks and persistent CLI analysis, see [Field, delay, routing and board checks](FRONTIER.md) and the [workflow skill](skills/openscad-frontier/SKILL.md).

For multilayer pairs, serpentine tuning, nominal impedance, bounded rerouting, interactive shove, SPICE subcircuits, board assembly and batch analysis, see the [Engineering workbench](ENGINEERING.md) and [agent skill](skills/openscad-engineering/SKILL.md).

This directory is a standalone C++23 project. The CLI and MCP server share one tool interface. Only the renderer adapter launches OpenSCAD, through its public command line. The headless core has no dependency on the editor, Qt, or internal OpenSCAD APIs. Upgrade OpenSCAD separately, point the agent at the new executable and rerun the renderer tests below.

For the OpenSCAD dock, native PCB and waveform controls, whole-board routing, pairs, device models and package STEP, see [Native EDA tools](NATIVE.md) and the [native skill](skills/openscad-native/SKILL.md).

For Qt 6, live GUI/MCP synchronization, shove, through vias, A* routing, adaptive transistor transients and detailed STEP, see [Live Studio](LIVE.md) and the [live workflow skill](skills/openscad-live/SKILL.md).

For the local GUI, manual schematic and trace editing, component library, nonlinear DC and optional solid STEP checks, start with [EDA Studio](STUDIO.md) and the [Studio skill](skills/openscad-studio/SKILL.md).

For the versioned electrical project, in-memory C++23 API, undo/redo, MNA and readback, start with [EDA Core](EDA.md) and the [EDA skill](skills/openscad-eda/SKILL.md).

To draw a schematic symbol and a footprint and save KiCad files, see [Component editor](COMPONENT.md).

For circuits without a board, build only the [electrical target](EDA.md#electrical-target) with `cmake -S agent/electrical`.

See [P1 electronics](P1.md) for SVG schematics, AC/DC sweeps, transient sources, the vendor catalog, ERC/DRC, multilayer fabrication and the offline waveform viewer.

Start with the [assembly and SPICE walkthrough](P0.md), [model catalog](skills/openscad-models/SKILL.md), [footprint guide](skills/openscad-footprints/SKILL.md) and [SPICE skill](skills/openscad-spice/SKILL.md). See the [control skill](skills/openscad-control/SKILL.md), [PCB skill](skills/openscad-pcb/SKILL.md) and [5 V divider](examples/divider.json).

## Engineering drawings

The standalone C++23 [drawing library](drawing) generates a landscape A3 or A4 SVG from one
3D SCAD model or ASCII/binary STL. It shares the same `drawing` tool in the CLI and MCP.
For an example from the checkout, configure `OPENSCAD_BIN` as below and run in PowerShell.

```powershell
$agent = "./build/agent/openscad-agent.exe"
$dir = (New-Item -ItemType Directory ("sheet-" + [guid]::NewGuid())).FullName
Copy-Item agent/examples/motor.scad $dir
& $agent --root $dir doctor '{"requireDrawing":true}'
& $agent --root $dir drawing '{"path":"motor.scad","paper":"A4","title":"雙接頭馬達總成","output":"motor.svg"}'
```

For multiple variants, first use `render` with `{"path":"motor.scad","output":"motor.stl"}`.
Then pass `{"path":"motor.stl","view":"right","hidden":true,"output":"side.svg"}` to
`drawing`. Existing STL inputs work offline even if the renderer is unavailable.
Only run trusted SCAD. Outputs must be new flat .svg filenames under the workspace.
Omitting `output` returns inline SVG. Publishing updates `openscad://session`.

| Option | Behavior |
| --- | --- |
| `paper` | `A3` (default) or `A4`, landscape |
| `view` | `sheet` (default) or `front`, `rear`, `left`, `right`, `top`, `bottom`, `isoLeft`, `isoRight`, `isoBelowLeft`, `isoBelowRight` |
| `title` | 1–48 UTF-8 bytes |
| `guides` | Projection marks on the full sheet, default true |
| `hidden` | Dashed occluded edges, default false |
| `scale` | Printed mm per model mm, e.g. 0.5 for 1:2. Auto-fit chooses a common 1, 2 or 5 times a power of ten. Print at 100% on the selected paper size with no extra margins. |

Third-angle layout uses front facing −Y, right +X and top +Z. The return value includes
`size` in XYZ order, `facets`, `scale`, and per-view unscaled projected extents and segment
counts. STLs are assumed to use millimeters. The drawing uses mesh edges, silhouettes
and creases above 25 degrees with projected triangle occlusion. Use consistently wound,
closed solids and adequate tessellation for curves. Sharp features below the crease
threshold, intersecting meshes and damaged STL topology may give incomplete linework.
The example is an illustrative motor. Extents do not specify tolerances or hole locations.

Limits include 32 MiB per STL, 100,000 facets, bounded visibility work per view and
16 MiB SVG output. Reduce mesh resolution where necessary. See the
[drawing skill](skills/openscad-drawing/SKILL.md) for the agent workflow.

## Build requirements

- CMake and Ninja
- A compiler with C++23 support
- nlohmann JSON headers (`json.hpp` or `nlohmann/json.hpp`)
- OpenSCAD executable for render workflows
- Optional [ngspice](https://ngspice.sourceforge.io/download.html) console executable for `spice` and solver tests
- Optional `OCCT23Geometry` CMake package for the OCCT-backed geometry backend

Set `OPENSCAD_BIN` to an absolute OpenSCAD executable for integration testing. From the repository root run

```powershell
cmake -S agent -B build/agent -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DOPENSCAD_TEST_EXECUTABLE="$env:OPENSCAD_BIN"
cmake --build build/agent
```

Enable the optional backend by adding `-DOPENSCAD_AGENT_OCCT23=ON -DCMAKE_PREFIX_PATH="$env:OCCT23GEOMETRY_PREFIX"`. For segment interior projections it evaluates degree-one curves. Native distance calculations handle endpoints, crossings and fallback. Both builds use the same board format.

With this checkout CMake can reuse the bundled JSON header. For an independent copy of this directory, configure with `cmake -S . -B build -G Ninja -DJSON_INCLUDE_DIR=/path/to/include` or provide a nlohmann_json 3.11+ CMake package. Build with `cmake --build build`. Run `cmake --install build --prefix /your/local/directory` to install the CLI, examples and all thirteen skills.

## CLI

```text
openscad-agent [--root DIR] [--openscad EXE] [--ngspice EXE] COMMAND [--input FILE|-] [--output NAME]
openscad-agent [--root DIR] [--openscad EXE] [--ngspice EXE] COMMAND JSON
```

The root must already exist. The commands are `help`, `doctor`, `mcp`, `state`, `read`, `write`, `update`, `render`, `pcb`, `simulate`, `fabricate`, `models`, `footprints`, `bom`, `netlist` and `spice`.

`--input` reads a JSON payload from a file or stdin (`-`). A trusted input file may be outside the configured root. `--output` adds an `output` field to the JSON payload. Check `help` for the payload schema and accepted options for the built version.

OpenSCAD executable lookup order is `--openscad`, `OPENSCAD_BIN`, then `PATH`. `doctor` exits with status `2` if the executable is missing or a temporary cube export to CSG fails. For SPICE, run `doctor '{"requireSpice":true}'` to require a successful ngspice 1 V probe as well. By default inspect `ngspice.ok` separately. Set `NGSPICE_BIN` or pass `--ngspice` for the console executable. Other command errors use status `1`. The `pcb` command uses status `3` when a preview without output reports violations. Use explicit paths where reproducibility matters.

## MCP server

Start the server with the `mcp` command. Example client configuration:

```json
{
  "mcpServers": {
    "openscad-agent": {
      "command": "F:/openscad/build/agent/openscad-agent.exe",
      "args": ["--root", "F:/openscad/workspace", "mcp"],
      "env": { "OPENSCAD_BIN": "C:/Program Files/OpenSCAD/openscad.exe" }
    }
  }
}
```

The MCP tools use the same command names and payloads as the CLI, without the `mcp` command wrapper. Confirm client connectivity by invoking `help` and `doctor`.
The MCP server also provides the `openscad://session` resource for current session state. It can request client roots and notify subscribers when the session resource changes.

## File and input behavior

- Use flat ASCII filenames (letters, digits, dots, underscores and hyphens) on a local filesystem with hard-link support. SCAD sources and input JSON frames are each limited to 1 MiB. CLI sessions are short-lived. Keep MCP running to retain revision history within a session.
- Treat the root as single-writer. Coordinate other processes or agents that may modify files there.
- `read` accepts `{ "path": "part.scad" }`.
- `write` accepts `{ "path": "part.scad", "scad": "cube(10);" }` and creates a new file without overwriting.
- `update` accepts `{ "path": "part.scad", "scad": "sphere(5);", "expected": "cube(10);" }`. `expected` must exactly match the existing SCAD text.
- `render` accepts `{ "path": "part.scad", "output": "part.stl" }`. Supported extensions are `.png`, `.svg`, `.echo`, `.csg`, `.dxf`, and `.stl`.
- `pcb` consumes a board JSON payload and can produce a SCAD file with an `output` name. Preview it without `output` first. The result includes `valid` and `violations`, and a requested output is refused when violations exist. The supported board checks cover bounds, clearance, and same-net connectivity.
- `simulate` accepts an RC circuit payload such as [`examples/rc.json`](examples/rc.json). Each component has `name`, `type` (`R`, `C`, `I`, or `V`), terminals `a` and `b` (use node `"0"` for ground), and numeric `value`. `step` and `steps` can request transient samples together. A combined PCB and circuit payload by default uses explicit or generated pads named `<component>.1` and `<component>.2` on nets `a` and `b` for every component, including voltage sources.
- `fabricate` consumes a board payload and a basename, then creates files including `.gtl`, `.gko`, and `.drl`.

Example board payload (coordinates and dimensions are in millimeters):

```json
{
  "width": 50,
  "height": 30,
  "thickness": 1.6,
  "clearance": 0.2,
  "pads": [
    { "name": "V1.1", "net": "vin", "x": 5, "y": 5, "diameter": 2, "drill": 0.8 },
    { "name": "V1.2", "net": "0", "x": 5, "y": 25, "diameter": 2, "drill": 0.8 },
    { "name": "R1.1", "net": "vin", "x": 25, "y": 5, "diameter": 2, "drill": 0.8 },
    { "name": "R1.2", "net": "out", "x": 35, "y": 5, "diameter": 2, "drill": 0.8 },
    { "name": "C1.1", "net": "out", "x": 35, "y": 20, "diameter": 2, "drill": 0.8 },
    { "name": "C1.2", "net": "0", "x": 35, "y": 25, "diameter": 2, "drill": 0.8 }
  ],
  "traces": [
    { "net": "vin", "width": 0.5, "points": [[5, 5], [25, 5]] },
    { "net": "out", "width": 0.5, "points": [[35, 5], [35, 20]] },
    { "net": "0", "width": 0.5, "points": [[5, 25], [35, 25]] }
  ],
  "components": [
    { "name": "V1", "type": "V", "a": "vin", "b": "0", "value": 1.0 },
    { "name": "R1", "type": "R", "a": "vin", "b": "out", "value": 1000.0 },
    { "name": "C1", "type": "C", "a": "out", "b": "0", "value": 0.000001 }
  ],
  "step": 0.001,
  "steps": 5
}
```

SCAD is executable input. Its imports and includes may read or execute content beyond the agent's own flat-path operations. Only run trusted SCAD and imported sources. A successful generation or simulation command establishes only the result reported by that command. It does not by itself certify electrical behavior, design-rule compliance, or manufacturability.

## Example

```powershell
openscad-agent --root F:/openscad/workspace doctor
openscad-agent --root F:/openscad/workspace write '{"path":"part.scad","scad":"cube(10);"}'
openscad-agent --root F:/openscad/workspace render '{"path":"part.scad","output":"part.stl"}'
```

## Tests

Run the registered agent tests from the build directory:

```powershell
ctest --test-dir build/agent --output-on-failure
```

Set `-DOPENSCAD_TEST_EXECUTABLE=/absolute/path/to/openscad` at configure time for real exports. Without it or an OpenSCAD on PATH, CTest skips renderer integration. To test a different OpenSCAD version, reconfigure the same build directory with its path and run CTest again.

## Electrical scope

DC treats capacitors as open circuits. Transient simulation uses backward Euler with zero initial capacitor voltage and constant sources. Currents are positive from a to b. Enter resistance in ohms, capacitance in farads, current in amperes, voltage in volts and step in seconds. The sample divider should produce 2.5 V at MID. A board simulation checks the declared pin mapping and copper connectivity before solving the ideal netlist. Use the [SPICE module](P0.md) for nonlinear device models, inductors and restricted deck import. Use `spice` for AC sweeps. Neither backend performs parasitic extraction or thermal analysis.

The preview shows the board, pads, traces and holes. Optional `placements` add catalog footprints and approximate component bodies. The board has one top copper layer (0.035 mm). Fabrication returns top copper, rectangular outline and drill data. It omits solder mask, silkscreen and plating instructions. Gerber uses metric 4.6 coordinates and drilled pad positions and drill sizes must fit a 0.0001 mm grid. Review the files in a CAM viewer and apply the intended manufacturer rules before use.
