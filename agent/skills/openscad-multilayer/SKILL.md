---
name: openscad-multilayer
description: Build multilayer OpenSCAD PCBs, route vias, verify planes and export copper layers and drills.
---

# OpenSCAD multilayer

Start with `openscad-agent --root DIR help` and `doctor` in an existing local directory.
Use the same tool names with structured MCP arguments. Preview before writing new files.

Start from `agent/examples/multilayer.json`. Set `layers` to 2, 4, 6 or 8. `layer` counts from top = 1 to bottom = N. A drilled pad or `vias` entry connects every layer. Each `planes` entry needs `layer`, `net` and `clearance`. Preview with `pcb` and `drc`, inspect the summaries and violations, and verify electrical mapping with `erc` and `spice`. Use `fabricate` with a new filename stem. Check the generated top `.gtl`, numbered inner `.g2` and subsequent layers, bottom `.gbl`, `.gko` outline and `.drl` drill file against the intended stack in CAM.

See [P1](../../P1.md) for the complete CLI sequence and limitations.
Report the inputs, observed results, warnings and any failed checks.
