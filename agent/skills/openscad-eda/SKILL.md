---
name: openscad-eda
description: Inspect, preview, edit and verify versioned circuits, PCB layouts and mechanical proposals through OpenSCAD Agent. Use for hierarchical connections, MNA sweeps, CSV cursors and manufacturing readback.
---

# Versioned electronic designs

1. Inspect `help` and `doctor`. Check `electronics.eda.ok` and `electronics.mna.ok` separately from external OpenSCAD and ngspice readiness. Obtain an existing trusted workspace root and a new output name.
2. Use `eda` with `{"action":"inspect","path":"divider.eda.json"}`. For a new design start with [the input fixture](../../examples/eda-create.json) and action create. Units are mm, degrees and electrical SI. Pin 1 is a, pin 2 is b. Never guess connections from shapes or duplicate them on placements.
3. Review connectivity, ERC, placement and DRC. Resolve unknown endpoints or net names in the source graph. Supply the revision of the selected file, independent of the MCP publication counter.
4. Run [preview](../../examples/eda-preview.json) with stable IDs. Show before and after, changes to nets, values, footprints, routes and findings. Dropping the proposal leaves the stored state unchanged. For PCB back-annotation target references by placement ID. To propose a board resize from generated SCAD use fit, then preview the returned proposal on the same project.
5. After authorization use the identical base and batch with action apply and a fresh output. Reopen and verify the saved revision and reports. On conflict reread the latest project and repeat review. Undo and redo also require the latest revision and a new filename. Check subscribed `openscad://session` notifications on publication.
6. Use solve or netlist on clean electrical topology. Report sample grid, solver, units and KCL/KVL residuals. Cross-check against `spice` when applicable. On a singular system or budget error report the failure without substituting data. Use csv with cursor or waveform for analysis.
7. Inspect pcb and case constraints before export. For a display mesh choose .glb, for parametric output use .scad. Use manufacture with a new filename stem for separate files or .json for a bundle. Use manufacture and verify for supported Gerber, drill and assembly files. Report mismatches. Do not imply manufacturing approval. For B-Rep envelopes and STEP readback check the [Studio skill](../openscad-studio/SKILL.md) and verify the mechanical backend.
8. To make a schematic symbol or footprint use `component`. Start with action template or import, run check, then export with a fresh output name. Report violations and warnings. Check the result with KiCad when `kicad-cli` is available, and do not claim it was opened otherwise. To put it into a project use `eda` action place with componentPath, connect, placement and route, then apply the returned changes. Add `model` with a `.SUBCKT` text to simulate the part and `height` or `mesh` for its 3D body. Without `model` say that the part is not simulated. See [component guide](../../COMPONENT.md).

See [EDA contract](../../EDA.md) for schemas, limitations and an end-to-end run.
