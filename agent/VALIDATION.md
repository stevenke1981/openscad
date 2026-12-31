# Field sweeps, device models and board verification

Use an existing writable workspace. From the agent directory, run the following commands. The input files are examples with synthetic design data.

```sh
openscad-agent --root work help
openscad-agent --root work doctor
openscad-agent --root work foundry --input examples/foundry.json
openscad-agent --root work bsimdc --input examples/bsimdc.json
openscad-agent --root work sparsefem --input examples/sparsefem.json
openscad-agent --root work gpufdtd --input examples/gpufdtd.json
openscad-agent --root work multigpu --input examples/multigpu.json
openscad-agent --root work bga --input examples/bga.json
openscad-agent --root work globalroute --input examples/globalroute.json
openscad-agent --root work cam --input examples/cam.json
openscad-agent --root work motion --input examples/motion.json
```

Use the same names and JSON arguments with MCP `tools/call` after `tools/list`. In the Qt engineering workbench select a tool and inspect its example or load your request. Run preview with Space. Check the plot and the JSON tab before applying any change. Subscribe to project changes, reread the live snapshot after a notification and rerun affected previews against the new revision. Read-only previews do not publish edits. An invalid check exits with 3, a malformed request with 1. Check the result even if transport succeeded.

## Device and process checks

Keep model files in an authorized local workspace. Supply a virtual file map, entry point, corner, model, width and length to `foundry`. Use metres for geometry or SPICE suffixes on card fields. Model selection uses drawn dimensions. For supported coefficients the model is specialized at the selected dimensions using

```text
Leff = L - 2 LINT
Weff = W - 2 WINT
il = scale / Leff
iw = scale / Weff
value = base + Lbase il + Wbase iw + Pbase il iw
```

The default BINUNIT=1 selects scale 1e-6. BINUNIT 0 or 2 selects 1. Explicit base values are required. See [coefficient list](pdkdeck/pdkdeck.cc) and the [BSIM4 model manual](https://www.simetrix.co.uk/supplementary/Docs/BSIM4/BSIM4_Manual.pdf#page=179). Re-select after changing dimensions. The specialized card must not be reused as a scalable library. Check diagnostics and nativeCompatible before passing the selected model to `bsimdc` or a `compact` transistor with modelEngine set to bsimdc.

The native four-terminal calculation includes reduced short-channel, narrow-width, junction charge, temperature and gate-body leakage terms. Compare a bias sweep with an independent simulator before relying on it. Full BSIM3/4, encrypted decks, noise, NQS, complete gate leakage, GIDL and foundry qualification remain open. No vendor data is bundled.

## Field analysis

Use `gpufdtd {"action":"devices"}` for the OpenCL inventory. The Windows backend requires double precision. Select cpu, auto or opencl with backend. A deviceIndex is zero-based. Inspect the reported backend. The sparse FEM path runs complex CSR matrix-vector products on the GPU and keeps assembly and iterative solver control on the CPU. Small meshes can be slower with OpenCL.

FDTD defaults to PEC. The gradedLoss boundary adds polynomial electrical conductivity near the grid faces on both backends. Leave space between the absorber and sources, probes and board. Compare late probe energy against PEC and refine the grid. targetReflection sets a design parameter. It does not guarantee a measured reflection coefficient. The layer is not a matched CPML.

Use `multigpu` for 1 to 128 independent gpufdtd or sparsefem jobs with unique ids. Omit backend and deviceIndex in job arguments. Jobs share the detected devices in deterministic order. Check fallbackUsed and each row's valid, device and backend. With no device, fallback cpu must be explicit. A worker failure stays visible in its row. The scheduler does not split a single mesh across devices.

## Routing and manufacturing

The `bga` example maps zero-based rows and columns to nets. Up to 1,024 mapped balls can escape via a dogbone and stacked L1–L2 and L2–L3 microvias. Check all requested pins, the returned board and its DRC. This is local escape. Use `globalroute` separately for board connections. It compares bounded candidate orders using indexed obstacles and congestion cost. Existing copper is fixed. Verify connectivity and the selected board against independent fabrication rules.

Pass inline gerber or a workspace .gbr path to `cam`. Supply fileFunction to enforce layer identity and optional reference text to compare object order, attributes, polarity and geometry. A successful syntax-only read has compared=false. The supported [Gerber](https://www.ucamco.com/en/gerber) subset follows the X2 exporter with millimetre 4.6 coordinates, circular apertures, linear paths, regions and flashes. Unsupported artwork must be checked separately. Neither self-readback nor an ordered comparison establishes equivalence to a fabrication house CAM system.

## Mechanical clearance

Use `motion` with a finished PCB stack and fixed and moving solids. Specify motion.partId, keyframes in samples, subdivisions from 1 through 16 and toleranceMm as the combined uncertainty. Poses use mm and Euler degrees with linear interpolation. Review static checks and per-sample intersections, common volumes, closest distances and lower bounds after tolerance and kernel allowance. A non-positive bound fails. With the OCCT backend and action step, a passing check exports the final pose after STEP reread. Missing geometry support cannot produce a verified STEP. continuousMotionProven remains false. A collision between samples can be missed.

## CLI timing

Run `node tests/stream-alternating.cjs OLD_EXE NEW_EXE work` with two Release builds on an idle host. The test alternates ordering, checks equivalent results and reports 20 samples per workload. Each sample sends 36 compact-analysis frames. The persistent stream reuses up to eight byte-identical, successful, eligible inline frames with an aggregate 8 MiB payload cap. Sequence numbers always advance. File-dependent and hardware-dependent results are excluded. Measure your actual working set before sizing a batch.
