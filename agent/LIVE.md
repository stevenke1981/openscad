# EDA Studio 1.5 · shared workspace

## Build and start

Build the standalone C++23 project. The OpenSCAD editor does not need to be rebuilt.
Qt is opt-in. For the native panel use Qt 6.4+ Widgets and, when building tests, Qt Test.
Match compiler, architecture and C runtime to the Qt distribution on Windows. Keep
its runtime DLLs, platform plugins and dependencies available when running the installed
launcher. Use a matching UCRT64 Qt for UCRT MinGW. The earlier [Studio guide](STUDIO.md)
describes the optional OpenCASCADE SDK and OCCT23Geometry packages.

```sh
cmake -S agent -B build/agent -DCMAKE_BUILD_TYPE=Release -DOPENSCAD_AGENT_QT=ON
cmake --build build/agent
ctest --test-dir build/agent --output-on-failure --no-tests=error
```

Run each process below in its own terminal. Use the same existing, dedicated, writable
directory for all three. The browser server only listens on loopback. Open its printed
URL locally and keep the token private. Without `--root` the browser stays in memory.
The Qt app requires a workspace. It has a component editor, schematic and PCB views,
preview/apply, revision status and undo/redo. To embed the same widget in a C++23
Qt host, link `OpenSCAD::EDAPanel`, include `qt/panel.h`, and parent a
`scadagent::qt::Panel(root, parent)`. No patch to the stock OpenSCAD menu is needed.

```sh
openscad-eda-qt --root work
openscad-eda-studio --root work
openscad-agent --root work mcp
```

## One document, multiple clients

* Run `openscad-agent help` and `openscad-agent --root work doctor`.
  Check `electronics.qt.built` separately. It reports compile configuration.
  `openscad-eda-qt --root work --screenshot preview.png` tests the Qt runtime.
* The first live read (including GUI startup) persists a divider demo. To start
  with your own saved project, call `live` with `{"action":"init","project": ...}`
  before opening either GUI. Init refuses to replace an existing document.
* The protocol owns `.openscad-live.json`, `.openscad-live.lock` and
  `.openscad-live.pending` under the root. Use a local filesystem supporting OS
  locks and atomic replacement. Never replace a running session's files directly.
  Back up the project separately. The history limit is 256 events and 900 KiB.
* Subscribe to `openscad://live` with MCP `resources/subscribe`. A
  `notifications/resources/updated` message indicates a new snapshot. Call
  `resources/read` for the raw project (null before initialization) or `live read`
  for full analysis. Notifications may coalesce. MCP checks every 100 ms, Qt every
  300 ms and the browser every 400 ms while idle. These are polling intervals, not
  delivery guarantees. The existing `openscad://session` tracks file publications.
* Run tools against the returned project. Their output files are separate snapshots.
  To change the shared document, take the preview's `changes` and original revision,
  then call `live preview` and `live apply`. Do not send a replacement project.
  Concurrent stale edits fail. Review the new state and replan. Preview never
  publishes. Undo and redo each advance the revision.

Example starting in an empty workspace, using a shell that accepts single-quoted JSON.

```sh
openscad-agent --root work live '{"action":"read"}'
openscad-agent --root work live '{"action":"preview","expectedRevision":0,"changes":[{"collection":"board","id":"outline","after":{"layers":2}}]}'
openscad-agent --root work live '{"action":"apply","expectedRevision":0,"changes":[{"collection":"board","id":"outline","after":{"layers":2}}]}'
openscad-agent --root work live '{"action":"undo","expectedRevision":1}'
openscad-agent --root work live '{"action":"redo","expectedRevision":2}'
```

## Route and verify

The browser PCB layout includes stackup, Shove, Layer change and Autoroute. Select
a trace, change the parameters, preview and check the entire change list before
applying. In Layer change click the board to place the via on a 0.5 mm grid, or edit
the path and interior index numerically. The first and last points stay on their
respective layers. Distances are mm. Copper layers start at 1.

The examples below use independent snapshots. Each preview targets the original
division circuit, except for the last which needs the two-layer snapshot. To create a
new output file use `action: apply` with `--output` and an unused JSON name.

```sh
openscad-agent --root work studio --output divider.json
openscad-agent --root work shove '{"action":"preview","path":"divider.json","expectedRevision":0,"id":"t2","net":"mid","width":0.5,"points":[[22,15],[24,20],[27,15]],"locked":["t3"],"maxPush":3}'
openscad-agent --root work autoroute '{"action":"preview","path":"divider.json","expectedRevision":0,"id":"t2","net":"mid","width":0.5,"from":[22,15],"to":[27,15],"grid":1}'
openscad-agent --root work eda '{"action":"apply","path":"divider.json","expectedRevision":0,"changes":[{"collection":"board","id":"outline","after":{"layers":2}}]}' --output two.json
openscad-agent --root work layerchange '{"action":"preview","path":"two.json","expectedRevision":1,"id":"t2","net":"mid","width":0.6,"points":[[22,15],[24,20],[27,15]],"viaIndex":1,"layer":1,"toLayer":2,"diameter":1.2,"drill":0.6}'
```

Shove has bounded propagation and explicit locked IDs. It can reject feasible
routes. Autoroute uses a deterministic single-layer A* search between two pads
on one net. The limits are 250,000 grid cells, 200,000 expansions and 25 million
obstacle work units. Increase the grid spacing if the search hits a limit.
Layer change inserts one through via and two traces in a single transaction.
There is no whole-board rip-up, blind/buried via or differential pair router.

## Adaptive analysis

```sh
openscad-agent --root work transient --input agent/examples/transient.json --output mos.json
```

The same input works as MCP arguments. In browser Analysis choose Adaptive transient.
Edit the local components array to add transistor models or use the array from the
[example](examples/transient.json). This simulation does not add symbols to the
two-terminal schematic. Choose a voltage and move the sample cursor, or save JSON.
The interval `step` is in seconds. Samples are at `step` through `steps * step`.
Internal backward Euler steps use Newton damping, step doubling and pulse breakpoints.
`uic` defaults to true (zero initial state). Set it false to compute a DC bias.
Inspect `adaptive` and `residuals`. If convergence fails there are no substitute
samples. Controls include `reltol`, `vntol`, `abstol` and `maxSubsteps`.

Supported devices are R, C, V, I, D, Q (NPN/PNP with c,b,e and is,bf,br), and M
(NMOS/PMOS with d,g,s and kp,vto,w,l). Bulk must equal source. Device currents
refer to the first terminal. The compact models omit parasitics, charge storage,
temperature dependence and vendor-specific effects. Use the existing ngspice
adapter for other device models and inductors.

## Mechanical detail

```sh
openscad-agent --root work mechanical '{"path":"divider.json","detailed":true,"mountingHoles":[{"x":3,"y":3,"diameter":2}],"stepRoundtrip":true}' --output assembly.step
```

The optional OCCT backend builds analytic solids for nominal catalog packages and
leads, subtracts through-pad, via and mounting cylinders from the PCB and compares
validity, volume and solid count after STEP import. Review `violations`,
`geometry_scope` and `step_roundtrip`. Mounting holes here are mechanical export
parameters. They do not modify Excellon, copper or the electrical project.
These are nominal models without manufacturer-specific details or tolerances.
