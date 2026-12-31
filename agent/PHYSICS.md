# PCB fields, model selection and manufacturing

OpenSCAD Agent 1.10 exposes eight independent C++23 entry points through the same Studio dispatcher. The OpenSCAD host remains C++17. In the Qt Engineering panel choose a tool and **Run**. Start from its editable example. Project-aware tools can take a snapshot of the live design. Editing the input and running an analysis does not change project history.

## Reproduce a run

Use an existing, isolated output directory. Run these commands from the directory containing this file with the agent binary on PATH.

```text
openscad-agent --root DIR help
openscad-agent --root DIR doctor
openscad-agent --root DIR boardem --input examples/boardem.json
openscad-agent --root DIR process --input examples/process.json
openscad-agent --root DIR planes --input examples/planes.json
openscad-agent --root DIR finish --input examples/finish.json
```

Replace the tool and example basename together for the other commands. The same JSON works with MCP `tools/call`. Use `tools/list` for the schema. Subscribe to `openscad://session` to observe published artifacts. Inspect the returned revision before the next write. To share MOS samples publish the result through `scope` with signal `I(d)`. The live design, artifact session and waveform have separate revisions. Use `path` for a workspace project in place of `project`, or for a flat .lib file in place of `card` in process. CLI flags do not enable arbitrary path access through MCP.

## Electromagnetics

* [fdtd](examples/fdtd.json) advances a six-component Yee grid with PEC walls. Cell dimensions are mm, conductivity is S/m, frequencies are Hz and probe time is seconds. Use an interior electric source, an electric probe and a slice component. Material boxes use zero-based half-open cell coordinates. Later boxes replace earlier values. The CFL safety fraction must be positive and at most 1. Limits include 100,000 cells, 16 million cell steps and 512 probe frequencies. The DFT integrates the time signal. Its magnitude depends on excitation and time window. It is not a calibrated port S-parameter.
* [fem](examples/fem.json) assembles first-order Nédélec edges on six tetrahedra per structured cell. It solves complex frequency-domain Maxwell systems in a rectangular PEC enclosure. Give a mesh, dimensions in mm and frequencies in Hz. Material boxes must be disjoint. A source selects a nearby free edge with a nonzero component along its axis. Inspect each residual. The numeric Z slice is for the largest sweep response. Check `validation.applicable` before using the lossless homogeneous cavity reference. The dense solver has a 512-edge limit and a cubic work budget. Peak error also depends on sweep spacing.
* [boardem](examples/boardem.json) derives a simulation from an expanded PCB or a project, method, dielectric properties and solver settings. The adapter derives material boxes and cell dimensions. Use `airCells` to separate the substrate from the top and bottom walls. Inspect the metal voxel count and repeat with a finer mesh. A thin trace or via may be missed at coarse resolution. The adapter assumes evenly spaced copper layers and ideal conductors. Board contours, plane pours, packages and roughness need separate models.

These are small closed-domain solvers. They do not provide absorbing boundaries, adaptive meshing, radiation compliance or production SI/PI qualification. Background reading includes [Yee lattice sampling](https://meep.readthedocs.io/en/latest/Yee_Lattice/) and [finite elements for Maxwell equations](https://webapps.math.uci.edu/~chenlong/226/FEMMaxwell.pdf).

## Device selection and circuit solution

[process](examples/process.json) selects literal .model cards by .lib/.endl corner, name and numeric geometry bins. W and L are metres. Both bounds are inclusive. Ambiguous matches fail. Includes are rejected. Inspect warnings, model.nativeCompatible and bsimWarnings separately. The external inspector and normalized card preserve TOXE for BSIM4. A source that supplies both TOX and TOXE is ambiguous and is rejected.

[mos](examples/mos.json) sweeps VGS or VDS and reports current in A, derivatives in S and approximate terminal charge in C. In [compact](examples/compact.json), set the M device's model to the entire selected model object, copy w and l, and set modelEngine to `mos`. Optional tempC is in degrees Celsius. Omitting the engine retains the previous calculation. Check KCL, KVL and the load line.

The native engine implements a reduced intrinsic subset of LEVEL 49 (TOX) and 54 (TOXE). Both require VTH0 and U0. It lacks full junction and leakage currents, non-quasi-static and transient charge equations, noise and statistical corners. nativeCompatible checks input vocabulary only. Compare with [ngspice](https://ngspice.sourceforge.io/docs/ngspice-46-manual.pdf) for each model and operating point.

## Board preparation

* [fanout](examples/fanout.json) maps BGA pads to top-layer dogbones, L1–L2 blind and L2–L3 buried vias at the same XY. Inspect board, summary and DRC before routing on L3. Search is bounded and greedy. An exhausted candidate set fails the request. Verify drill, plating, registration and stack rules with the fabricator.
* [planes](examples/planes.json) sorts up to 32 zones by decreasing priority then ascending unique id. Earlier outlines reserve their entire area, including voids. The larger clearance wins between different nets. Same-net tiles connect at shared edges and through pads, traces and vias within actual layer spans. A pad anchors a component. An isolated via cannot keep floating copper. Minimum area applies locally before cross-layer connectivity. Set removeIslands to false per zone to retain floating areas intentionally. areaMm2 sums retained polygon areas across layers, excluding separately flashed board artwork. Select layer for one .gbr output.
* [finish](examples/finish.json) takes the same zones plus a project and physical layers. Specify nominal circular mask clearances and explicit silk polylines. Inspect openings, strokes, thermal counts and solid volumes. Use action `step` and a .step output for checked export with OCCT23. No font layout, stencil, minimum web compensation or fabrication certification is provided.

## Repeatable checks

Run CTest with `--no-tests=error --output-on-failure`. The physics test exercises process → mos → compact, changes a library file, compares batch and individual results and rejects an empty Gerber export. The transport test compares CLI results to MCP, including export notifications.

Use batch or stream for repeated computations. One successful pure inline result is retained within each batch. File-backed requests reopen their inputs. Each result counts toward the 4 MiB budget. To measure ten requests per sample with output equality checks, run the following from the agent source directory. The second command requires the divider project in DIR.

```text
node tests/stream-benchmark.cjs OLD_EXE NEW_EXE DIR --compact
node tests/stream-benchmark.cjs OLD_EXE NEW_EXE DIR divider.eda.json
```
