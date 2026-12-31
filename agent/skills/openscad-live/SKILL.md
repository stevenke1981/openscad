---
name: openscad-live
description: Coordinate OpenSCAD EDA Studio, Qt, CLI and MCP on a shared revisioned project. Use for shove, via insertion, autoroute, adaptive MOS/BJT transient analysis and drilled STEP verification.
---

# Shared EDA actions

1. Run help and doctor with the intended root. Check electronics.live, shove, layerchange, autoroute, transient, mechanical and qt individually. Check mechanical.available and mechanicalFit for STEP. A configured Qt target alone does not verify the runtime. Use a matching Qt SDK and an explicit screenshot probe when needed.
2. Choose a dedicated existing root. To seed a custom project call live with action init and the project before any GUI or read. Otherwise the first live read creates a divider. Launch openscad-eda-qt or openscad-eda-studio with --root DIR. Keep its loopback URL private. Use openscad-agent --root DIR mcp for stdio.
3. Subscribe to openscad://live before reading. On notification read the resource or call live read. Record project and revision together. Keep drafts local. Never edit the reserved files. Re-read after reconnects.
4. Call routing view. Verify pad nets and the board layer count. Use action preview and expectedRevision with the project. Choose shove with locked and maxPush, layerchange with a zero-based interior viaIndex and distinct one-based layers, or autoroute with same-net pad coordinates from and to. Use mm. Check valid, DRC, moved IDs, endpoints and layer assignments.
5. For approved edits pass the exact changes and expectedRevision to live preview and then live apply. Re-read and confirm the committed revision. If stale, inspect the intervening edits, regenerate and review the preview. Never update only the revision. Undo and redo require the current expectedRevision.
6. For transient use SI units, step, steps and explicit component terminals. Inspect adaptive.accepted, rejected, minDt, maxDt and residuals. Report convergence failures without interpolating missing samples. Compare with ngspice for the circuit of interest. Include the model limits.
7. For mechanical use detailed, optional mountingHoles and stepRoundtrip. Verify valid, solid_valid, imported_valid, solid_count and volume error before exporting a new STEP. Catalog primitives have nominal dimensions. Mechanical-only holes do not change manufacturing files.

See [commands, model parameters and limits](../../LIVE.md).
