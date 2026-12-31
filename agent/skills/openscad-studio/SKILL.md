---
name: openscad-studio
description: Operate EDA Studio through the OpenSCAD Agent CLI or MCP. Use for interactive schematic changes, PCB trace previews, reusable parts, nonlinear DC and OCCT solid checks.
---

# Studio project workflow

For shared workspaces, interactive route tools, transistor transients and drilled STEP, follow [openscad-live](../openscad-live/SKILL.md).

1. Run help and doctor. Check electronics.studio, editor, routing, catalog, nonlinear and mechanical individually. Never treat native geometry or an STL as proof of STEP support.
2. Start with studio demo or open a trusted snapshot with studio open. To edit visually launch openscad-eda-studio in a terminal and open the full private loopback URL. Save the project and component library separately. Keep the URL out of logs.
3. Read editor view and routing view. Use stable IDs and explicit pin, junction or port endpoints. Changes to schematic coordinates do not rewire nets. Use catalog search and instantiate against the selected library and project revisions. Review footprint and pin mapping. Add missing wires to the proposed batch.
4. Use preview with expectedRevision. Review the proposed changes, electrical connectivity, ERC and DRC before apply. For a trace verify net, layer, width and every bend in mm. On a false valid result or stale revision, stop publication and refresh. Apply only the authorized batch to a new filename. Read the saved result. Undo/redo use eda on the latest immutable snapshot.
5. For nonlinear DC derive the components from the inspected design, record any added diode and specify is and n. Check residuals. Never fill a failed sweep. For a verified envelope STEP require mechanical status available, stepRoundtrip true, valid solids and successful import. Report all geometric approximations.
6. In MCP use the same tool names and JSON, subscribe to openscad://session and verify publication notifications. This channel tracks file publications, independent of the project and library revisions. See [examples and limits](../../STUDIO.md).
