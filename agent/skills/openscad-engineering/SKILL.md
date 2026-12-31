---
name: openscad-engineering
description: Preview multilayer pairs, tune trace length, size impedance, reroute movable copper, import SPICE subcircuits, publish waveforms and inspect OCCT board assemblies through OpenSCAD Agent.
---

# Engineering workbench

1. Use an existing isolated workspace. Run `openscad-agent --root DIR help` and `openscad-agent --root DIR doctor`. Check electronics entries for each requested operation and assembly.backendAvailable when solids are required. Inspect MCP tools/list for schemas. [Examples and limits](../../ENGINEERING.md) are relative to the installed documentation root.
2. Initialize a custom project before the first live read. Subscribe to openscad://live and openscad://scope, then read both. Keep board and scope revisions separate. A missing waveform starts at revision 0.
3. Start with preview using the current project and expectedRevision. For pairroute specify ordered interior transitions and one verified impedance profile per used layer. Check gap, skew, through vias and nominal target. Use impedance synthesize with widthStep for a proposed width. Verify fabrication assumptions separately.
4. For meander choose targetLength or matchTraceId and bound pitch and amplitude. For reroute explicitly identify movable traces and vias. Treat unlisted geometry as fixed. For single-layer shove preview bound the displacement. Reject any invalid or incomplete route. Review all changes including removals.
5. Apply only the reviewed changes to live with the original expectedRevision. Re-read the project on a notification or conflict. Never resubmit stale edits. A failed preview needs a corrected input. Keep offline JSON outputs separate.
6. Inspect a vendor library with subckt before expand or simulate. Confirm pin order, units, model assumptions and parameter overrides. Stop on unsupported syntax or failed convergence. Publish a complete transient with scope publish using the revision from before simulation. Check the signal and index in Waves.
7. Inspect assembly mappings and conflicts. Require backendAvailable, checksPerformed and valid before STEP. Use action step with a new output filename, then verify stepRoundtrip and the returned artifact. A mapping-only result cannot establish clearance.
8. For repeated analysis, use batch with 1–64 ordered read-only requests. Inspect each result and preserve its input index. Report revision, constraints, warnings, measurements, validation status and remaining uncertainty. Never run a library as an external script.
