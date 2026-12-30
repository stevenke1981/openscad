---
name: openscad-rules
description: Check schematic electrical rules and PCB manufacturing limits with OpenSCAD Agent ERC and DRC.
---

# OpenSCAD rules

Start with `openscad-agent --root DIR help` and `doctor` in an existing local directory.
Use the same tool names with structured MCP arguments. Preview before writing new files.

Run `erc` on the circuit and `drc` on the routed board. Inspect `valid`, `violations` and ERC `warnings`. A CLI preview exits 3 on rule violations. Use board `clearance` for copper spacing and `rules` for `minTrace`, `minDrill`, `minAnnular`, `minVia`, `minEdge`, `minHoleGap` in mm. Carry the same rules into `fabricate`. Correct the geometry or net assignment. Never suppress a rule to get a green result. Confirm a clean report before releasing output. Do not claim fabrication approval or full electrical correctness.

See [P1](../../P1.md) for the complete CLI sequence and limitations.
Report the inputs, observed results, warnings and any failed checks.
