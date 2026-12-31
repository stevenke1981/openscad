---
name: openscad-production
description: Evaluate native four-terminal DC, select a PDK corner and bin, run sparse FEM or GPU FDTD, plan HDI routes and check Gerber X2 or STEP artifacts from OpenSCAD EDA.
---

# Verify a board before export

1. Use `openscad-agent --root DIR help` and `doctor`. Read [limits and examples](../../FABRICATION.md). Use a separate workspace and keep PDKs local. Check MCP tools/list, then use tools/call with the same JSON as CLI. Inspect notifications and re-read the live revision before applying any changes.
2. Use foundry inspect, then select with an explicit corner, W/L in metres and a named model. Keep the variation seed. Compare bsimdc terminal data against reference sweeps for the actual bias range. Check KCL and convergence with compact and modelEngine set to bsimdc. Report unsupported effects.
3. Feed globalroute the expanded board and explicit connection IDs. Review all candidate failures, via spans, DRC and changed objects. Do not apply failed or partial routes. Recheck the same board with dfm using the fabricator's limits.
4. Use gpufdtd action devices. Explicitly request opencl to require a GPU. Check backend, source/probe positions and CPU agreement. Use sparsefem and inspect every residual and iteration count. Repeat at a finer mesh. Report the physical assumptions and every nonconvergence.
5. Generate one x2 artwork per layer and kind. Confirm file function, polarity, coordinates and pad identifiers. Verify the finished assembly with ecadfit. Inspect every interference volume and require STEP reimport before publishing. Keep blocked files absent and report the reason. Record the version, units, inputs and output paths.
