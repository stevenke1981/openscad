---
name: openscad-vendors
description: Inspect datasheet-based electronic components or validate a local SPICE card for OpenSCAD Agent.
---

# OpenSCAD vendors

Start with `openscad-agent --root DIR help` and `doctor` in an existing local directory.
Use the same tool names with structured MCP arguments. Preview before writing new files.

Call `vendors` with `{}` or one filter, `id` or `manufacturer`. Inspect the returned `source`, `provenance`, `limitations`, `type` and `spiceType`. Set the component `model` to the selected `name`. These five reduced models are approximations. For a local part, send one numeric `.model` line via `card` to `vendors`, then put `model.name` and `model.definition` in the component's `model` and `modelCard`. Preserve the supplied model source and verify the physical pin order. No card is registered globally. Reject includes, subcircuits and incompatible models.

See [P1](../../P1.md) for the complete CLI sequence and limitations.
Report the inputs, observed results, warnings and any failed checks.
