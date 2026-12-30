---
name: openscad-pcb
description: Create PCB geometry and run board simulation or fabrication output through the OpenSCAD agent CLI or MCP tools. Use for user-requested PCB design, board checks, or manufacturing file generation.
---

# OpenSCAD PCB and Simulation

For a 2, 4, 6 or 8 layer board, use the [multilayer workflow](../../P1.md). Run `erc` and `drc` before `fabricate`.

Use the `pcb`, `simulate`, and `fabricate` commands exposed by `openscad-agent` (or matching MCP tools). Read the control skill first when the CLI, MCP server, build, or executable is not ready. Keep design inputs explicit and review the generated files before presenting them.

## Prerequisites

- A built `openscad-agent` C++23 CLI and an existing configured agent root.
- A passing `doctor` check for workflows that render through OpenSCAD.
- For OCCT-backed geometry operations, configure with `-DOPENSCAD_AGENT_OCCT23=ON` and `-DCMAKE_PREFIX_PATH` set to the installed `OCCT23Geometry` package prefix.

Check the available command and argument shape first:

```powershell
openscad-agent --root F:/openscad/workspace help
openscad-agent --root F:/openscad/workspace doctor
```

## Example workflow

The board payload is JSON supplied to `pcb`. This board model uses millimeters and supports board `width`, `height`, optional `thickness` (default 1.6) and `clearance` (default 0.2), plus `pads` and `traces` arrays. Pads have unique `name`, `net`, `x`, `y`, `diameter`, and optional `drill`. Traces have `net`, positive `width`, and at least two `[x,y]` points. Preview without an output first. The result reports `valid` and `violations`. An output request is refused when violations exist. For `simulate`, include a `components` array with `name`, `type`, terminals `a` and `b`, and numeric `value`. Use `footprints` to select placements and `bom` to export a parts list. For fixed models, inspect `models` then use `netlist` and `spice`. See the [assembly example](../../examples/assembly.json). By default each two-terminal component requires matching pads named `<component>.1` and `<component>.2` on nets `a` and `b`, including voltage sources.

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

```powershell
openscad-agent --root F:/openscad/workspace pcb --input F:/openscad/design/board.json
openscad-agent --root F:/openscad/workspace pcb --input F:/openscad/design/board.json --output board.scad
openscad-agent --root F:/openscad/workspace render '{"path":"board.scad","output":"board.stl"}'
openscad-agent --root F:/openscad/workspace simulate --input F:/openscad/design/board.json
openscad-agent --root F:/openscad/workspace fabricate --input F:/openscad/design/board.json --output board
```

The trusted input JSON path can be outside the agent root. `--output` inserts an output name into the payload. Output-producing commands create files under the root. `fabricate` uses a basename and creates layer files such as `.gtl`, `.gko`, and `.drl`. Treat the root as single-writer while an operation is running.

Before fabrication, inspect the board input and each generated output. Report the exact output names, any simulation findings, and whether the manufacturing files were actually created.

## Safety and limits

- Do not treat a successful command as proof of electrical correctness, DRC compliance, manufacturability, or fit to a user's process. State only what the tool output establishes.
- `pcb` checks its supported bounds, clearance, and same-net connectivity rules. A valid result does not establish full PCB design-rule compliance.
- Do not overwrite existing files. Choose a fresh output basename. Existing SCAD edits require the `update` command with a matching `expected` prior text.
- Use only trusted input files. SCAD imported by a board workflow is executable input and can refer to files beyond the agent root.
- Never silently change footprints, nets, dimensions, units, layer mapping, or simulation assumptions. If the schema or requirements leave a material choice undefined, document the assumption or ask before generating final manufacturing output.
- Preserve tool errors and nonzero exit status. Diagnose the input or environment before retrying.

## Tests

After building the agent, run:

```powershell
ctest --test-dir build/agent --output-on-failure
```

For a requested design, also record the `pcb`, `simulate`, and/or `fabricate` command result relevant to that task. Do not substitute a unit-test pass for inspection of requested generated artifacts.
