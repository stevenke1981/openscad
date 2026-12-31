---
name: openscad-frontier
description: Inspect and route multilayer PCBs, size field meshes, balance differential delay, measure BSIM devices, check copper and enclosure solids, and stream read-only OpenSCAD Agent analyses.
---

# Design and verify a multilayer board

1. Use an isolated workspace. Run `openscad-agent --root DIR help` and `openscad-agent --root DIR doctor`. Check module and backend availability. Read MCP tools/list and [examples and limits](../../FRONTIER.md).
2. Subscribe to openscad://live and openscad://scope, then read the current project and revisions. Use independent scope and board revisions. Keep an offline copy for analysis.
3. Run field on the relevant cross section. Compare at least two meshes and check residuals. Record the impedance and delay per mm with the assumptions. Require separate values for inner layers.
4. Preview pairroute or layerchange with explicit via kinds. For delay, use the actual routed base IDs and calibrated package and via delay. Preview dense for remaining nets. Reject conflicts, excessive skew, missing connections or search exhaustion. Apply reviewed changes through live with the original expectedRevision. Re-read on conflict and inspect undo or redo results.
5. Inspect single model cards with bsim before measuring. Use subckt for supported subcircuits. Check polarity, units, warnings and convergence. Treat unsupported syntax or missing ngspice as a blocked measurement.
6. Inspect copper pours and housing with OCCT enabled. Require checksPerformed, shapeValid and valid. Review collisions and confirm STEP reimport before reporting success. Verify every drillLayers span and its separate Excellon file after eda manufacture.
7. Use batch for read-only MCP analysis or CLI stream for repeated JSON lines. Check every response and index. Report revisions, limits, failures and measured results. Avoid publishing or changing a workspace from a preview.
