---
name: openscad-physics
description: Analyze a PCB in 3D with FEM or FDTD, select geometry-binned MOS cards, solve native DC, preview BGA fanout and connected copper, and check mask and silk on a STEP assembly.
---

# Inspect, calculate and verify

1. Run `openscad-agent --root DIR help` and `openscad-agent --root DIR doctor` or use MCP tools/list and tools/call. Inspect [examples and limitations](../../PHYSICS.md). Start in an isolated workspace with a read-only project snapshot. Do not send vendor files to remote services.
2. Choose boardem with a project or expanded board. Supply simulation settings for fdtd or fem. Use mm, Hz, S/m and explicit layer counts. Check metalCells, grid size and source location. Re-run at finer resolution. Report the PEC enclosure, neglected features and any failure to converge. Treat probe and slice maxima separately. Compare homogeneous cavity results only when validation.applicable is true.
3. Use process with a flat workspace .lib path or inline card, W and L in metres and a named corner. Require one bin, nativeCompatible and a reviewed parameter list before passing the returned model to mos or compact with modelEngine set to mos. Compare the simulated currents with an independent reference. Publish I(d) with scope and its current expectedRevision. Never label a reduced result as foundry-qualified.
4. Run fanout on the mapped pins and inspect every generated via pair and DRC report. Preview planes using stable ids, explicit priorities, clearances and thermal dimensions. Verify anchors, via spans, removed islands and the chosen output layer. An invalid or empty layer must not be published.
5. Give finish the same zones and the project's physical layers. Check actual opening and stroke counts, shape validity, interference and STEP reimport. Publish only reviewed artifacts to unused workspace filenames. Observe session notifications and re-read revisions after a conflict.
6. Batch or stream read-only requests. Check all status values, sequence numbers and errors. Preserve the design on failure. Record tool version, inputs, units, residuals, model omissions, unresolved warnings and artifact paths.
