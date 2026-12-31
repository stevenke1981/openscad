# Engineering tools · 1.7

Use **Window → EDA Studio → Engineering** in the [Qt host](NATIVE.md) or run `openscad-eda-qt --root DIR`. Pick a tool to load its editable example. Run with Space on the focused preview button, inspect Geometry and JSON, then choose whether to apply. The example is independent of the neighboring 3D viewport. Enable **Use current live project** to replace the example project and revision with the active board. Update IDs and constraints to match it. Only a valid preview from the live board enables Apply. If a different writer wins, read the new revision and review a fresh preview. Publishing waveforms uses its own revision.

The following examples run from the repository root with the installed binaries on PATH and an existing isolated DIR. The CLI, MCP `tools/call` and C++ `Session::call(name, arguments)` use the same tool names and JSON payloads. See the [agent checklist](skills/openscad-engineering/SKILL.md).

```sh
openscad-agent --root DIR help
openscad-agent --root DIR doctor
openscad-agent --root DIR pairroute --input agent/examples/pairroute.json
openscad-agent --root DIR meander --input agent/examples/meander.json
openscad-agent --root DIR impedance --input agent/examples/impedance.json
openscad-agent --root DIR reroute --input agent/examples/reroute.json
openscad-agent --root DIR subckt --input agent/examples/subckt.json
openscad-agent --root DIR assembly --input agent/examples/board-assembly.json
openscad-agent --root DIR batch --input agent/examples/batch.json
```

## Routing

Lengths are in mm. Each preview takes a project or a flat workspace JSON path and an expectedRevision. Apply to an offline copy with action `apply` and a new JSON output name. For live edits, subscribe to `openscad://live`, read the project, preview, inspect changes, then submit that exact changes array to `live` with action `apply` and the original revision. Re-read after notifications. Undo and redo use the live history. A preview never publishes to the live document.

* [pairroute](examples/pairroute.json) offsets a centerline between same-net pad endpoints. Supply ordered transitions with zero-based interior vertex index and destination layer. Insert a straight vertex at each transition. Matched through vias use diameter and drill. Check the returned lengths, skew, gap, vias, per-layer impedance and DRC. Via length uses uniform layer depth. It excludes stub delay and propagation effects.
* [meander](examples/meander.json) lengthens one trace. Specify targetLength or matchTraceId, pitch (maximum period), optional segment, side (1 or -1), maxAmplitude and absolute tolerance. The zigzag preserves endpoints and checks self-clearance. It tunes geometric length only.
* [reroute](examples/reroute.json) tries deterministic net orders and progressively removes prefixes of an explicit list of 1–24 movable trace and via IDs. All unlisted copper stays fixed. Review selectedRipup, priorityOrder and the attempt history in metadata. A bounded search can fail on a routable board.
* In **Board layout**, select Shove, set the maximum displacement, then start a route and move the pointer after selecting a pad. Cursor previews are coalesced at 85 ms. Check the original and proposed traces. Preview the completed path for final live DRC before Apply. Cancel drops the draft. Via mode and this single-layer shove are mutually exclusive. Agents use the existing `shove` preview and the same live transaction.

## Nominal impedance

[impedance](examples/impedance.json) implements the closed-form estimates in [TI SLLA311, figure 11 and equations 4–7](https://www.ti.com/lit/an/slla311/slla311.pdf). Supply dielectric constant er, copper thickness, height to a reference plane and geometry (microstrip or symmetric stripline with plane separation 2h+t). Add edge gap for differential mode. Analyze a width or synthesize a width from target ohms, optionally rounding to widthStep. Tolerance is a percentage (default 5). The implementation limits w/h to 0.1–3, t/h to 0.5 and gap/h to at least 0.2. A pairroute impedance array must describe every traversed layer exactly once. A failed check blocks the route.

These uniform cross sections assume continuous references. Verify the actual stackup with the fabricator. The calculation omits mask, dispersion, roughness, bends and via discontinuities. No full-wave or manufacturing certification is implied.

## Model import and assembly

* [subckt](examples/subckt.json) accepts inline text or a workspace path ending in .lib, .sub, .sp, .cir or .spice. CLI `subckt --input vendor.lib` and the Qt file picker start with inspect. Review ordered pins, defaults and model declarations. Expand one cell using its name, instance and pins or simulate a bench with X instances in components. Supported elements include R/C/L, independent sources, diode, BJT, level-1 MOS and nested X calls. Use numeric parameters or named substitutions, continuation lines and supported .MODEL cards. Unsupported directives, external includes, recursive expansion and unrecognized model parameters fail explicitly. Inspect is a catalog operation. Require successful expansion and reference tests before trusting a particular library. Limits include 1 MiB source, 128 definitions, 16 nesting levels and 2048 expanded elements. No imported control script is executed. Publish a successful transient to Waves using `scope` with the complete result, signal, index and expectedRevision. Subscribe to `openscad://scope` for cursor changes.
* [assembly](examples/board-assembly.json) maps each placement by footprint or an explicit packages object keyed by placement ID or part name. Supported families are TO_92, SOT23, DIP_8 and CHIP_0805. Select minimum, nominal or maximum. Inspect checks the board, drilled holes and placed package solids with OCCT. Review mappingValid, backendAvailable, checksPerformed, conflicts and valid. Without OCCT only mapping can be checked. For export change action to step and supply `--output board.step` or use Export STEP after a successful readback. Copper traces and planes are excluded. These are parameterized package envelopes and pins, with a limited library.

## Throughput and verification

[batch](examples/batch.json) runs 1–64 ordered read-only jobs in a single process. Supply an array named requests containing name and arguments per item. Results preserve order with a combined payload budget of 4 MiB. Inputs reopen per job. There is no snapshot isolation across jobs. Nested batches, writes and publication are rejected. Errors identify the zero-based job. For repeated interactive calls, keep an MCP session open.

Build and test using [the native instructions](NATIVE.md). CTest includes the subcircuit comparison when Node and ngspice are discovered. It sends only a fixed synthetic RC deck to ngspice. Run `node tests/batch-benchmark.cjs OLD NEW DIR divider.eda.json` from agent with two CLI paths and the same divider fixture. Keep single-request timing separate from batch timing.
