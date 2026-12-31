---
name: openscad-validation
description: Build and check the four-layer powerboard USB-C carrier, validate OpenSCAD EDA model bins and four-terminal DC, run OpenCL field sweeps, check BGA escape and HDI routing, compare Gerber X2 layers or inspect sampled mechanical clearance.
---

# Check a design revision

1. Use an existing isolated workspace. Run help and doctor or MCP tools/list and doctor. Record the project revision and tool version. Confirm the required OCCT, simulator and OpenCL capabilities. Keep proprietary model files local.
2. Load only the example for the requested tool. Use the same JSON via Qt, CLI --input or MCP tools/call. Keep source units explicit and record the full arguments. See [validation guide](../../VALIDATION.md).
3. For devices, use foundry to select a corner and bin at the actual W/L. Stop on unsupported native parameters. Check bsimdc against an independent bias sweep. Do not generalize from a synthetic model.
4. For fields, compare a CPU run with an explicit OpenCL run. Record device, residual or late-time probe response and grid. Check multigpu rows individually. A CPU fallback or a one-device run cannot demonstrate multi-device speedup.
5. For layout, check bga pad and via counts, then validate globalroute connectivity and multilayer rules separately. For cam pass the expected fileFunction and an independent reference when available. Record compared and any failing command.
6. For motion review every sampled pose, rejected pair and clearance lower bound. Reject invalid or unavailable results. Only request STEP output at an authorized workspace path. Require continuousMotionProven for a moving assembly and inspect any indeterminate interval.
7. For the [USB-C carrier](../../POWERBOARD.md), preview [powerboard](../../examples/powerboard.json) with fabrication false. Check valid, the rail and LED current, layout, copper and caseFit. Require requireOcct true and fabrication true for a checked package. Run node agent/examples/build-power.cjs with the CLI path, a new destination, request path and ngspice executable for CAM readback and DC comparison. Retain verification results and call out any skipped comparison. Check the breakout orientation and measure both rails relative to TP3 before using a physical board.
8. For native USB-C use [Rev B](../../examples/powerboard-b.json). Keep revision B and requireOcct true for mechanical acceptance. Review protection.warning, transient peak and minimum, thermal assumptions, caseFit.componentPairs and socketFit, and manufacturing.independentCam. Use auditFiles to check all ten files read from disk. Do not send a board with failed checks to fabrication. Report missing external CAM and hardware measurements separately.
9. After a revision notification reload the live project before applying a reviewed edit. Preserve invalid results and diagnostics. Return evidence, units, limits and output paths.

## Reproduce the filter board

Run filterboard on examples/filterboard.json and compare cutoffHz and voltageAtCutoff with the unloaded RC transfer function. Use the [board builder](../../FILTER.md) in a fresh directory for fabrication artwork and independent readback. Use wholeboard with explicit locked and ripup IDs and check rollback, connectivity and design rules before approving changes. For spatial electrostatics use partition and compare the CPU and OpenCL residuals and mid-plane potentials. Check continuousMotionProven and every uncertainty term when requesting motion.continuous. Do not present an indeterminate interval as safe.
