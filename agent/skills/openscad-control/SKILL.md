---
name: openscad-control
description: Build, diagnose, and operate the local OpenSCAD agent CLI and MCP server. Use when a user asks to control OpenSCAD files, render models, inspect agent health, or configure the OpenSCAD MCP tools.
---

# OpenSCAD Control

Use the local `openscad-agent` CLI for deterministic file operations and rendering, or connect the same command surface through MCP. Start with `help` and `doctor`. Use absolute paths for executable and build configuration. The agent root must already exist.

## Build

The agent requires a C++23 compiler, CMake, Ninja, and nlohmann JSON headers. Set `JSON_INCLUDE_DIR` to a directory containing `json.hpp` or `nlohmann/json.hpp`.

```powershell
cmake -S agent -B build/agent -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DJSON_INCLUDE_DIR="$env:JSON_INCLUDE_DIR"
cmake --build build/agent
```

To use the optional `OCCT23Geometry` backend, enable it and point CMake at the package installation prefix:

```powershell
cmake -S agent -B build/agent -G Ninja `
  -DCMAKE_BUILD_TYPE=Release `
  -DJSON_INCLUDE_DIR="$env:JSON_INCLUDE_DIR" `
  -DOPENSCAD_AGENT_OCCT23=ON `
  -DCMAKE_PREFIX_PATH="$env:OCCT23GEOMETRY_PREFIX"
```

Build the agent independently of the main OpenSCAD tree. In this checkout omit JSON_INCLUDE_DIR to use the bundled header. Do not install dependencies or change global environment settings as part of routine diagnosis.

## CLI and MCP setup

CLI syntax:

```text
openscad-agent [--root DIR] [--openscad EXE] [--ngspice EXE] COMMAND [--input FILE|-] [--output NAME]
openscad-agent [--root DIR] [--openscad EXE] [--ngspice EXE] COMMAND JSON
```

Commands are `help`, `doctor`, `mcp`, `state`, `read`, `write`, `update`, `render`, `drawing`, `eda`, `mna`, `samples`, `pcb`, `simulate`, `fabricate`, `models`, `footprints`, `bom`, `netlist`, `spice`, `vendors`, `erc`, `drc`, `schematic` and `waveform`. Use `models`, `footprints` and `netlist` before `spice` to confirm terminal order and the normalized deck. Use `--input` for a JSON payload file or stdin (`-`). The flag `--output NAME` inserts an `output` field into that payload. A trusted CLI input file may be outside the agent root. MCP also exposes the `openscad://session` resource for current session state.

Example MCP server configuration (adjust paths to the built executable and desired workspace root):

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

For versioned electrical projects follow the [EDA skill](../openscad-eda/SKILL.md). Use `eda` for design revisions and `state` for session publications.

For third-angle engineering sheets use the [drawing skill](../openscad-drawing/SKILL.md). Pass `requireDrawing` true to `doctor` for a ten-view probe.

Run `openscad-agent --root F:/openscad/workspace doctor` before configuring an MCP client. `doctor` exits `2` when the executable is absent or its temporary CSG probe fails. It checks `--openscad`, then `OPENSCAD_BIN`, then `PATH`. For SPICE, run `doctor '{"requireSpice":true}'` to require a successful ngspice 1 V probe as well. By default inspect `ngspice.ok` separately. Set `NGSPICE_BIN` or pass `--ngspice` for the console executable. Other command errors exit `1`. A `pcb`, `erc` or `drc` check exits `3` when a no-output preview finds violations.

## Workflow

1. Run `help`, then `doctor`. Resolve the reported executable or root problem before making changes.
2. Inspect a file with `read {"path":"part.scad"}`.
3. Create a new file with `write {"path":"part.scad","scad":"cube(10);"}` or update an existing file with `update {"path":"part.scad","scad":"sphere(5);","expected":"cube(10);"}`. `expected` must equal the current SCAD text.
4. Render to a flat filename inside the root, for example `render {"path":"part.scad","output":"part.stl"}`.
5. Read or render the result and report the exact command and exit status.

The JSON forms above show the command payload. When using the CLI, place JSON after the command or pass it via `--input`.

```powershell
openscad-agent --root F:/openscad/workspace render '{"path":"part.scad","output":"part.stl"}'
```

## Constraints and recovery

- Payload paths and generated outputs use flat filenames beneath the configured root. The root must exist.
- Treat the configured root as single-writer: coordinate other processes or agents so they do not modify the same files during an operation.
- `write` creates new files. It does not overwrite. Use `update` with the expected prior SCAD text for an intentional edit.
- SCAD inputs are trusted code. Imports/includes may access files or trigger behavior outside the agent's file operations. Inspect user-provided SCAD and imported content before running it.
- Keep generated output names explicit and use only supported render extensions: `.png`, `.svg`, `.echo`, `.csg`, `.dxf`, and `.stl`.
- If `doctor` fails, preserve its error and exit code, verify the executable path and permissions, then retry. Do not claim an MCP connection or render succeeded without observing the tool result.
- Do not overwrite existing design files or change global configuration to work around a path error.

## Tests

Run the agent's registered tests after building:

```powershell
ctest --test-dir build/agent --output-on-failure
```

Report the actual exit code and test count. If tests are absent or the build is blocked by missing toolchains, say so explicitly.
