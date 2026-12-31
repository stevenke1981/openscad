# Field, device, layout and fabrication tools

Open the engineering workbench in the OpenSCAD panel or standalone Qt application. Select a tool, load an example, review the JSON and run it. A result is a preview until you explicitly apply a change or save an artifact. Keep the same project revision in the GUI and MCP client. Refresh the live snapshot after a change notification. Use the current revision when publishing a waveform or changing a project.

From the agent directory, with an existing scratch directory named work, try

```sh
openscad-agent --root work help
openscad-agent --root work doctor
openscad-agent --root work foundry --input examples/foundry.json
openscad-agent --root work bsimdc --input examples/bsimdc.json
openscad-agent --root work sparsefem --input examples/sparsefem.json
openscad-agent --root work gpufdtd --input examples/gpufdtd.json
openscad-agent --root work globalroute --input examples/globalroute.json
openscad-agent --root work dfm --input examples/dfm.json
openscad-agent --root work x2 --input examples/x2.json
openscad-agent --root work ecadfit --input examples/ecadfit.json
```

MCP tools/list describes the same arguments. Pass an example object as arguments in tools/call. A CLI exit of 3 signals a completed check with invalid results. Inspect issues before continuing. A failed request exits with 1. Check the returned backend and validity even when the transport succeeds. Keep confidential models on a trusted local host.

## Electrical analysis

* **foundry** resolves a virtual directory of text files supplied through `files`. Name the entry, corner, model and instance width and length in metres. Use inspect to examine available cards before select. The selector supports a subset of library directives, parameter expressions, size bins and a deterministic seeded variation. A shared model can be referenced at several corners. A percent perturbation is a sensitivity experiment. It has no calibrated process distribution or correlation. Encrypted decks, proprietary extensions and arbitrary control programs are outside this interface.
* **bsimdc** accepts the selected model, W/L, temperature, bias and a sweep. Review current and charge at all four terminals, capacitances and assumptions. Optional `junction` supplies ad/as in square metres and pd/ps in metres. The native model extends the reduced mos channel with short and narrow channel corrections, diffusion junctions and selected leakage terms. Use `modelEngine` set to `bsimdc` on M devices in compact for a DC circuit. Compare against the actual device's reference deck. Native support excludes full BSIM3/4 equations, NQS, GIDL, noise and vendor qualification.
* **sparsefem** builds a bounded complex vector Maxwell system in a closed PEC cavity. The first-order edge elements use a Jacobi-preconditioned BiCGSTAB solver on CPU. Set mesh counts per axis from 2 to 32, up to 2304 cells and 20000 edges, subject to an additional work budget. Check the explicit relative residual at every frequency. Increase maxIterations within the budget or split a frequency sweep if needed. A solver failure returns an error without a partial field.
* **gpufdtd** accepts the Yee grid from fdtd. Use `{"action":"devices"}` to inspect local OpenCL availability. Choose backend cpu, auto or opencl. Explicit opencl requires a suitable Windows GPU and driver. The GPU path is bounded to two million cells and one billion cell steps. CPU fallback has lower limits. Compare small grids on both backends and repeat with finer spacing. The two field tools model a bounded volume. Open-region radiation and broadband port extraction require further work.
* **boardem** accepts gpufdtd or sparsefem as method in addition to fdtd and fem. Board dimensions are mm. The tool supplies materials and physical dimensions to the simulation. Check voxel counts, layer resolution and PEC features against the drawing before interpreting results.

## Board review and artifacts

* **globalroute** accepts an expanded board and explicit pad pairs with stable connection IDs. Specify terminal layers for plated pads when needed. The search compares bounded routing orders with layer changes and checks the final board. Review failed alternatives and every new via and trace. Invalid requests must leave the original layout intact. Supply stack and fabrication constraints separately for review.
* **dfm** checks an expanded board or project with multilayer DRC and process limits in mm. Inspect the returned rules and supply your fabricator's limits. Drill aspect estimates assume evenly spaced layers. Minimum mask web and legend checks use circular pad openings and stroke geometry. Defaults are examples. Verify copper zones, registration, vias, plating and tooling with your fabricator.
* **x2** writes one artwork at a time. Choose kind copper, mask, paste, silk or profile and a one-based layer. Supply polygon zones explicitly for copper. The rectangular profile follows the stroke centre. Mask indicates openings with negative file polarity. Add `"output":"top.gbr"` for a workspace file. Check TF, TA and TO attributes, nets and pin coordinates, then examine the complete output set in a CAM viewer. See the [Gerber Layer Format specification](https://www.ucamco.com/files/downloads/file_en/456/gerber-layer-format-specification-revision-2024-05_en.pdf). This exporter covers a subset. Separate drill, BOM and placement files are still needed for assembly.
* **ecadfit** starts from the finished OCCT23 board. Supply uniquely identified parts as centred boxes in mm or STEP solids. Set translation in mm and rotation in degrees. Inspect board-to-part and part-to-part common volumes. Touching faces alone do not indicate overlap. Require a clean check and STEP roundtrip before saving with action step and a .step output. A missing exact backend returns unavailable. Mechanical clearance tolerances and motion analysis require separate validation.

Use batch for read-only jobs and stream for repeated newline-delimited batches. A session can reuse the serialized result of the last successful byte-identical frame for selected pure inline operations. Files, hardware-dependent requests and failures are excluded. Each response retains its own sequence. Run the production, stream and studio transport tests when extending this list.
