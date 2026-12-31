---
name: openscad-native
description: Use the OpenSCAD Qt dock, whole-board or differential routing, vendor transistor simulation, shared waveform cursors and precision package STEP tools.
---

# Native workspace operations

1. Run help and doctor. Check electronics.boardroute, diffpair, device, precision, scope and live. Confirm Qt runtime with a launch when a dock is needed. Use an explicit existing root. Initialize a custom project before its first live read.
2. Subscribe to openscad://live and openscad://scope and read each snapshot independently. Preserve revision numbers. Read again on updates or reconnect.
3. Inspect routing view, board layers and pad nets. Preview boardroute for incomplete multilayer designs or diffpair with two distinct nets, exact pad endpoints, width, gap, layer and maxSkew. Check DRC, changes, via count, measured gap and skew. Apply reviewed changes through live at the preview revision. Recompute stale edits. Verify readback.
4. List device models and inspect expansion assumptions. Use device simulate with SI units. Verify residuals, timestep statistics and convergence, then publish its tran result via scope with a selected V(node) or I(part). Select by sample index and verify the cursor returned from the resource. Never manufacture missing samples.
5. List precision packages. Check source, variant and matching footprint. For STEP require the OCCT backend, valid fit and a successful solid roundtrip. Use a new output filename. Report approximation and provenance.
6. See [Native EDA tools](../../NATIVE.md) for commands and limits. Do not edit the workspace protocol files directly.
