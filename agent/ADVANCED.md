# OpenSCAD Agent 1.9 engineering tools

These C++23 modules use one request per tool across the CLI, MCP and Qt Engineering workbench. The C++17 host and EDA project format stay unchanged. The project owns connectivity and revision history. An exported shape or Gerber file cannot change either.

## Run from the repository root

Use an existing private workspace DIR. Installed examples are under share/openscad-agent/examples. A CLI input filename supplies the request. Paths inside the request are workspace basenames. Publications require a new filename.

```text
openscad-agent --root DIR help
openscad-agent --root DIR doctor
openscad-agent --root DIR maxwell --input agent/examples/maxwell.json
openscad-agent --root DIR pdk --input agent/examples/pdk.json
openscad-agent --root DIR compact --input agent/examples/compact.json
openscad-agent --root DIR escape --input agent/examples/escape.json
openscad-agent --root DIR hdi --input agent/examples/hdi.json
openscad-agent --root DIR zones --input agent/examples/zones.json --output top.gbr
openscad-agent --root DIR stackup --input agent/examples/stackup.json
```

Inspect the JSON even on nonzero exit. Code 1 reports an input or execution error, 2 indicates a failed doctor check and 3 reports invalid geometry, DRC or an unavailable optional backend. Doctor exercises each embedded example. Check electronics.stackup.backendAvailable before asking for STEP. For build instructions see [the standalone project](README.md).

## Dispersion and impedance

`maxwell` solves one mode in a homogeneous section between identical air ports. Use `tem` for ideal parallel plates of width a and separation b with edge fringing neglected, or `te10` for a rectangular guide with broad dimension a. Dimensions are in mm. Use 1–4096 increasing frequencies in Hz above the air port cutoff. With the exp(+jωt) convention the relative permittivity is ε∞ + Δε/(1+jωτ) − jσ/(ωε₀). Supply τ in ps and conductivity in S/m. The passive propagation root yields attenuation in Np/m and phase in rad/m.

Each sample reports complex permittivity, complex impedance in ohms, propagation and S11/S21 including repeated reflections. For TEM, line impedance includes b/a. TE gives the modal E/H ratio. Use this as an analytic reference under the stated boundary conditions. It excludes roughness, higher-mode excitation, fringing, discontinuities and 3D board radiation. For a quasi-static PCB cross section use [field](FRONTIER.md). See [Steer on parallel-plate waveguides](https://eng.libretexts.org/Bookshelves/Electrical_Engineering/Electronics/Microwave_and_RF_Design_II_-_Transmission_Lines_%28Steer%29/06%3A_Waveguides/6.03%3A_Parallel-Plate_Waveguide).

## Model selection and native circuit sweep

1. Give `pdk` inline card text or a workspace .lib path up to 256 KiB. Select a named corner when the file has .lib/.endl blocks. Select a model by name if several match. Global and corner .param values support bounded arithmetic, SI suffixes, references and numeric overrides of declared names. Continuations use a leading +. The parser rejects cycles, unsupported directives and external includes.
2. Inspect normalizedCard via `bsim` with action inspect and model.card. That backend has its own accepted fields. For native use check model.nativeCompatible and unsupportedNativeParameters. Copy the full returned model into the MOS element of the compact example. Never discard unrecognized fields to make a card run.
3. `compact` solves DC sweeps with voltage sources, resistors and four-terminal NMOS/PMOS devices, ground 0, W/L/TOX in metres and U0 in cm²/(V·s). Check every sample, branch sign, maximum KCL and KVL residual and iteration counts. Invalid, singular or non-converging circuits fail the request. A small residual measures numerical consistency only.
4. LEVEL 49 and 54 are accepted input tags for the **same reduced intrinsic BSIM3 DC equations**. They implement threshold body effect, smoothed gate overdrive, mobility reduction, velocity saturation and optional channel slope. See the [Berkeley BSIM3v3.3 manual](https://ngspice.sourceforge.io/external-documents/models/bsim330_manual.pdf#page=30). No full BSIM4 equations, geometry binning, dynamic charges, junctions, process certification, model encryption or complete vendor PDK execution. Compare transfer curves against a validated simulator before using them for design decisions. With NGSPICE_BIN set, tests/advanced.cjs reports the actual difference for a synthetic LEVEL 49 device.

## HDI and BGA

`escape` takes an expanded rectangular board, a zero-based BGA net map and via dimensions. Coordinates increase with column (+X) and row (+Y) from origin. Pins escape to the nearest side unless north, south, east or west is set. A straight L1 dogbone ends at a blind via to the requested inner layer. Inspect valid and violations. Up to 512 grid sites are accepted within the board limits of 256 traces and 1024 copper shapes.

`hdi` runs a bounded board search from pads and optional fanout endpoints. To connect the two tools, first match the physical pin positions and nets to existing EDA pads. Pass only the returned traces and vias in escape. This operation never creates schematic pins. The example uses two obstacles and a matching fanout. Examine fromLayer, toLayer, kind and the final report. The router reduces candidate through spans to the layers touched before the final check. Search can miss paths that require shorter vias during expansion. Fabricator rules for sequential lamination, stacked microvias, aspect ratio and via-in-pad filling require separate review.

Use preview with expectedRevision, then apply the reviewed changes through live with that same revision. A stale edit requires another preview. For an offline copy use action apply and a fresh .json output. An invalid preview cannot publish a project.

## Copper layer and material checks

`zones` accepts board or project, one net and layer, a simple polygon in mm and optional keepout polygons. Existing planes on that layer must be removed first. Thermal gap zero selects solid connections. Otherwise spokeWidth must be narrower than the pad. Foreign conductors are clipped using conservative polygonal clearance masks. Review areaMm2, regions and removedCount. Shared edges connect fill tiles. Point contact does not. With removeIslands, only a same-net pad or via centre anchors an island. Connections via remote tracks alone can be pruned. Set minAreaMm2 for the area threshold.

The .gbr output adds dark [Gerber G36/G37 regions](https://www.ucamco.com/files/downloads/file_en/456/gerber-layer-format-specification-revision-2024-05_en.pdf#page=41) on a 1 nm coordinate grid to the selected base copper layer. The area is the sum of retained fill regions, excluding separate flashes and tracks. The tool caps edge, event and region counts and rejects empty fill. It does not persist polygons, alter other manufacturing files, resolve competing pours or certify a CAM job.

`stackup` accepts project or path and up to 64 named layers ordered **bottom to top**. Supply kind, material and positive thicknessMm. Copper count must equal the board stack. L1 is the top copper foil. The sum of requested thicknesses defines the physical height. Supported kinds are copper, dielectric, adhesive, soldermask and silkscreen. The OCCT adapter places drilled copper artwork per layer with optional copper-tool pours, builds dielectric and adhesive cutouts plus nominal plating and places supported catalogue packages. Inspect layers, packageCoverage, shapeValid, checksPerformed and interferences. Material names live in the JSON report. The geometric STEP does not encode manufacturing material properties. Non-copper layers use full-board slabs with bores. Mask openings, silk patterns and the separate zones thermal artwork are outside this model.

Use housingPath for a workspace .step file or housingStep for inline STEP. CLI input files and workspace reads are limited to 1 MiB. The housing must contain valid solid geometry. Optional housingTransform uses degrees for rotationX/Y/Z (matrix Rx Ry Rz about the origin), then x/y/z translation in mm. Boolean common volumes detect interference. Surface contact alone is allowed. For STEP publication change action to step and supply a new .step output. Check stepRoundtrip.imported. Inspect clearances separately before release.

## Synchronization and performance

Start `openscad-agent --root DIR mcp` over stdio, discover tools/list and call tools/call with the same arguments. Subscribe to openscad://live and openscad://scope. Read the new revision on notification. In the Qt Engineering tab select a tool, load its input or example, then run preview. Use current live project for supported board operations. Publish changes via reviewed live edits and share voltage or current samples through scope. The native DC result has sweepUnit V. The Waves view follows increasing or decreasing source voltage and publishes cursor.sweep. Existing transient cursors keep time in seconds. File publication and a live project edit are separate operations.

For repeat analysis use `stream` with one JSON object per line, each containing requests as for batch. Preview and inspection are read-only. The CLI reopens validated EDA files and compares their complete contents. One result per frame can be reused for an identical path-only solve, inspect or netlist action. The next frame begins empty. Failed frames return an error with a sequence number. Check each result for validity. Reproduce transport, solver and readback checks with CTest and [the workflow skill](skills/openscad-advanced/SKILL.md).
