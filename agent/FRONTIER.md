# Field, delay, routing and board checks

OpenSCAD Agent 1.8 adds independent C++23 modules. The C++17 OpenSCAD host loads the optional Qt panel. Electrical connectivity comes from the EDA project. Dimensions use millimetres except SPICE quantities in SI and timing parameters in picoseconds.

## Try a design

Use an existing workspace DIR. Run these commands from the repository root. Replace the example paths with installed paths under share/openscad-agent/examples as needed. CLI input files supply requests. A request's path or output names a file inside DIR.

```text
openscad-agent --root DIR help
openscad-agent --root DIR doctor
openscad-agent --root DIR field --input agent/examples/field.json
openscad-agent --root DIR pairroute --input agent/examples/vias.json
openscad-agent --root DIR delay --input agent/examples/delay.json
openscad-agent --root DIR dense --input agent/examples/dense.json
openscad-agent --root DIR bsim --input agent/examples/bsim.json
openscad-agent --root DIR copper --input agent/examples/copper.json
```

The examples are independent fixtures. To connect the stages, follow [the end-to-end test](tests/frontier.cjs). Check CLI exit status and JSON valid before accepting any output. Exit 3 reports an invalid design or unavailable check. Inspect doctor.electronics and require the relevant backend. Set NGSPICE_BIN or pass --ngspice before the command for measurement. Use a build with OCCT23 for physical checks.

Open the EDA Studio dock or standalone Qt app, enter the engineering workbench, choose the operation and review the request. The example runs offline. Select the live project for a board preview. Review geometry and diagnostics before applying. Native route controls also select via type. Load a single .lib or .mod card for offline BSIM inspection.

For MCP use tools/list and tools/call with the same names and request objects. Subscribe to openscad://live and openscad://scope before reading them. Preview using the project and revision from live read. Pass only reviewed changes to live apply with that expectedRevision. On a notification or revision mismatch read again and regenerate the proposal. Undo and redo also require the current revision. A local preview or output file does not change the live board. Keep a single writer for a workspace.

## Signal path

* **field** solves a 2D electrostatic finite-volume grid with dielectric and vacuum fills. Use parallel_plate for an analytic control. For microstrip choose singleEnded or oddDifferential, setting gapMm for the pair. Inspect convergence, potential, impedanceOhm and delayPsPerMm. Refine the mesh and vary the air boundary until results stabilize. A small algebraic residual alone cannot prove discretization accuracy. The odd-mode conductors are driven at +1 and −1 V. Differential capacitance uses their 2 V difference. This quasi-TEM cross section excludes conductor thickness, roughness, losses, dispersion and 3D via fields. See [transmission line background](https://eng.libretexts.org/Bookshelves/Electrical_Engineering/Electronics/Fundamentals_of_Microwave_and_RF_Design_%28Steer%29/04%3A_Planar_Transmission_Lines/4.04%3A_Microstrip_Transmission_Lines).
* **pairroute** transitions use interior vertex index, destination layer and kind. **layerchange** also accepts kind. Layers are one-based. Stored vias have ascending inclusive fromLayer and toLayer. A through via spans 1 to N, a blind via touches exactly one outer layer and a buried via touches neither. Omitted legacy span fields denote through holes. The nominal impedance check in pairroute uses the existing closed-form profile. Evaluate field separately before adopting a stackup.
* **delay** takes the base IDs and nets of a routed pair. Supply layerPropagation for each traversed trace, calibrated viaDelayPs per layer interval and optional packageDelayPs per branch. Travel time sums length times psPerMm, traversed via intervals and package delay. Review skewAfterPs and DRC before accepting the serpentine edit. Supply separate inner-layer data. Use measurements or a suitable model for a different geometry.
* **dense** uses spatial indexing, existing connectivity, direct line checks and bounded multilayer A* with through vias. Existing blind and buried vias conduct only over their spans. Limits include a 0.5 mm minimum routing grid, one million layer cells and five million node expansions. The routed design must still fit the EDA project and DRC limits. The fixture has 400 pads on 101 nets. This deterministic search can fail on dense escape routing. Try different layer choices or grid settings and inspect the unresolved nets. Routing-only transactions allow up to 1,024 changes, other edits up to 128.

## Device and mechanical checks

* **bsim** accepts one numeric NMOS or PMOS .model card, including continuation lines. Supply model.card or a workspace path ending in .lib, .mod, .sp, .cir or .spice. Inspect parses the card offline. Measure runs a generated id_vg sweep with the configured ngspice executable. Use metres for w and l, volts for the sweep and check drain current sign. The test set covers levels 49, 14 and 54 with synthetic cards. Inspect success cannot establish backend parameter support. Reject diagnostics during measurement. Encrypted libraries, process corners and complete PDK decks are outside this interface. See [ngspice manual](https://ngspice.sourceforge.io/docs/ngspice-46-manual.pdf#page=168).
* **subckt** expands supported vendor subcircuits with local .param and bounded brace expressions using numeric literals, existing parameters, parentheses and + − × ÷. SPICE source is data. Unsupported expressions, unknown names and division by zero fail. BSIM sweeps and native subcircuit simulation have separate supported model sets.
* **copper** takes the project, optional copperThicknessMm and clearanceMm, polygon pours and an optional rectangular housing with width, height, depth, wall, base and lid. Inspect shapeValid, conductorsByLayer, clearanceConflicts, housingConflicts and violations. Action step requires a new .step output and valid geometry. Check stepRoundtrip.imported. This is a nominal mechanical check with uniform layer spacing. Verify stackup, plating, packages and tolerances with the fabricator. Request-local polygons affect the mechanical inspection only. They are not persisted as PCB zones or emitted as Gerber pours.
* **eda manufacture** separates blind and buried hits into drillLayers entries with fromLayer, toLayer and Excellon data. A file stem such as stack produces stack.L1-L2.drl for that span and stack.drl for full-depth hits. Keep all span files for verification. Confirm manufacturing sequence and allowed spans with the fabricator.

## Repeated analysis

CLI stream reads one compact batch request per line on stdin. Example line for a workspace containing divider.eda.json

```json
{"requests":[{"name":"eda","arguments":{"action":"solve","path":"divider.eda.json"}}]}
```

Read one flushed response per line. Check sequence, error and result.valid individually. Malformed lines return an error and the next line starts a fresh frame. EOF ends the session. Limits are 1 MiB per frame, 64 nested levels, 1–64 read-only jobs and a 4 MiB batch result budget. Inputs are reopened per request. Output publication, live edits and external simulation are excluded. Use batch directly over MCP. The [benchmark](tests/stream-benchmark.cjs) compares equal ten-solve workloads with validated results.
