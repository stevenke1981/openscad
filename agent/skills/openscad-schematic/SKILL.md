---
name: openscad-schematic
description: Create OpenSCAD Agent SVG schematics with circuit symbols, net labels and physical pin mappings.
---

# OpenSCAD schematic

Start with `openscad-agent --root DIR help` and `doctor` in an existing local directory.
Use the same tool names with structured MCP arguments. Preview before writing new files.

Run `schematic` with circuit JSON. Use `agent/examples/ac.json` for a wired RC diagram or `agent/examples/amplifier.json` for labeled ports. Electrical connectivity comes from matching terminal nets. Use `0` for ground. A series/shunt trio gets explicit wires when its ordered endpoints match. For custom layout supply one `symbols` entry per component with `name`, grid column `x` (0–15), row `y` (0–63) and optional clockwise `rotation` (0, 90, 180, 270). Check `nets`, `erc` and `layout`, then choose a new `.svg` output. For simulation pass the original design to `spice`.

See [P1](../../P1.md) for the complete CLI sequence and limitations.
Report the inputs, observed results, warnings and any failed checks.
