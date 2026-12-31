---
name: openscad-advanced
description: Verify guided-wave dispersion, PDK corners and intrinsic MOS DC, route HDI fanouts, produce a Gerber layer and check a material stack against STEP housing using the OpenSCAD Agent CLI or MCP.
---

# Inspect and publish engineering results

1. Run `openscad-agent --root DIR help` and `openscad-agent --root DIR doctor`. Inspect MCP tools/list and [requests and limits](../../ADVANCED.md). Use an isolated workspace and retain the unmodified design.
2. Subscribe to openscad://live and openscad://scope, then read both revisions. Keep electrical net assignments in the project. Preview any proposed edits against the observed revision.
3. Run maxwell for a supported mode. Record geometry, frequency limits, complex impedance, loss and cutoff. Check passive S-parameters and an air or zero-length reference. Decline extrapolation to arbitrary PCB discontinuities.
4. Select a named pdk model and corner. Inspect normalizedCard using bsim. Only pass model to compact if nativeCompatible is true. Check KCL, KVL and current polarity. Compare the reduced DC results to an independent reference and report the discrepancy. Stop on unsupported syntax or non-convergence.
5. Check escape pin names, net map, direction, positions and DRC. Match actual project pads before passing traces and vias to hdi. Preview, inspect every layer span and validate the combined changes. Apply reviewed changes via live using expectedRevision. Re-read after conflicts or undo. Publish waveform data through scope with its own revision.
6. Preview zones with explicit clearances, thermal and island settings. Verify retained area and connectivity before exporting a new .gbr. Inspect stackup separately with the actual bottom-to-top layer list and housing transform. Require a working backend, valid solids, no interference and STEP round-trip success before exporting a new .step. Save the layer report alongside the geometry.
7. Use batch or stream for repeated read-only jobs. Check sequence, errors and valid on every reply. Report missing backends, partial model coverage and unverified fabrication assumptions explicitly.
