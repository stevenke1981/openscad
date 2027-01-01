# Native EDA tools 1.6

## Open the workspace

The C++17 host adds **Window → EDA Studio** only in GUI builds configured with
`-DENABLE_EDA_STUDIO=ON`. The dock can float or attach to the main window.
Build the C++23 agent separately with a compatible dynamic Qt 6 SDK, compiler
ABI and runtime. Install its `openscad-eda-panel` module beside the OpenSCAD
executable, including the platform extension. The loader uses the application
directory and a fixed interface ID. No workspace controls the plugin search path.
The host and plugin exchange Qt objects only. The headless tools do not link Qt.

```sh
cmake -S agent -B build/agent -DOPENSCAD_AGENT_QT=ON -DBUILD_TESTING=ON
cmake --build build/agent --config Release
ctest --test-dir build/agent -C Release --output-on-failure --no-tests=error
cmake --install build/agent --config Release --prefix build/eda-install
cmake -S . -B build/host -DENABLE_EDA_STUDIO=ON -DUSE_QT6=ON
cmake --build build/host --config Release
```

The second configure needs the normal OpenSCAD build dependencies and populated
submodules. See [Live Studio](LIVE.md) for OCCT, ngspice and Qt runtime setup.
Select an existing workspace on first use, or set `OPENSCAD_EDA_ROOT` for that
process. You can also use `openscad-eda-qt --root DIR`. The first live read
creates a divider if the directory is empty. To use an existing project, call
`live` with `{"action":"init","project":...}` before opening the UI.
Use one workspace per document. Dock visibility changes preserve edits.
While docked, **Components** toggles the inspector so the plot or board can
use the full dock width. A small dock scrolls. Float it for the expanded view.

## Route a board

In **Board layout**, click Start route, click its source pad, add bends and finish on
a same-net pad. Choose the layer and width in mm. Backspace removes a bend and Escape cancels the draft. For a layer change, place at least one bend
and enable **Via** with a different destination layer.
Preview, read the DRC and apply. Cancel abandons the draft. Undo and redo
are revisioned. A conflicting commit requires a fresh preview.

Use the identical tool names and JSON arguments in MCP `tools/call`, CLI
`openscad-agent --root DIR TOOL --input FILE` or C++
`studio::dispatch({{"tool",name},{"arguments",args}})`. The last takes only
inline inputs. Use `Session::call` for workspace paths, publication and live state.

* `boardroute` expects a project with 2–8 layers and disconnected pads. Set `viaInPad` to false to keep vias off the surface mount pads of their own net.
  Try the [four-layer example](examples/boardroute.json). Supply `action` (preview or apply), `expectedRevision` and `project`
  or a flat JSON `path`. Optional `nets` and `layers` restrict search.
  Lengths are in mm. Defaults are grid 1, width 0.6, diameter 1.2, drill 0.6
  and viaCost 5. Inspect trace geometry, through vias, per-net metadata and
  final DRC. The deterministic search is bounded. Existing copper is fixed.
  Ordering and grid choice can prevent finding a feasible route. An already
  connected board has no batch to apply.
* `diffpair` takes positive and negative trace IDs and nets, centerline,
  width, edge gap, layer and maximum length skew in mm. Look at both
  lengths, skew and measured minimum gap. Endpoints must match real pads.
  This is a single-layer geometric pair with mitered bends. It does not solve
  impedance, match electrical delays, add tuning meanders or certify SI.
  The [example](examples/diffpair.json) uses a signal and return to test geometry.
* Preview is read-only. For a saved project, use apply with a fresh output
  filename. For a shared workspace subscribe to `openscad://live`, obtain
  the current project, preview against its revision and send the returned
  `changes` to `live preview` and then `live apply` with the same
  `expectedRevision`. Recompute after conflicts. Never copy only a newer
  revision into an old edit.

## Simulate and share a waveform

Use `device` with action `list`, `expand` or `simulate`. To expand a BJT,
provide name, model and c/b/e. For MOS use d/g/s with bulk tied to source.
Optional W and L use lowercase keys `w`, `l` in metres. Both default to 10 µm.
Try the [device example](examples/device.json). Simulation uses the [transient input](examples/transient.json) plus
`"action":"simulate"` and catalog IDs in place of generic model names.
Inspect `models`, `assumptions`, adaptive step counts and residuals before use.
The onsemi and AOS entries are [local fits to public data](vendor/SOURCES.md).
BJT junction capacitances are linear and Early voltage controls output slope.
MOS models include channel length modulation, series resistors and fixed
parasitic capacitances. They omit self-heating and voltage-dependent charge.
A failed solve has no usable waveform.

In **Waves**, load a saved transient JSON file or follow the live channel.
Select a current or voltage, zoom, scroll and click the plot to read a sample.
Time is in seconds, with display scaling. The shared cursor snaps to a
zero-based sample index. Local zoom and scroll stay local.

```sh
openscad-agent --root DIR help
openscad-agent --root DIR doctor '{"requireDrawing":true,"requireSpice":true}'
openscad-agent --root DIR boardroute --input agent/examples/boardroute.json
openscad-agent --root DIR device --input agent/examples/device.json
openscad-agent --root DIR diffpair --input agent/examples/diffpair.json
openscad-agent --root DIR device '{"action":"list"}'
openscad-agent --root DIR scope '{"action":"read"}'
openscad-agent --root DIR mcp
```

Subscribe to `openscad://scope` before reading. A missing resource reads as
null. The scope tool returns an empty marker with starting revision 0. Publish the complete transient result as
`result` alongside `action: "publish"`, `expectedRevision`, `signal: "V(drain)"`
and optional `index`. Samples require increasing finite time and consistent
voltages and currents. The saved channel must fit in 1 MiB. A selection such as
`{"action":"select","expectedRevision":1,"index":5,"signal":"I(rc)"}`
returns the updated waveform and cursor. The Qt widget also publishes
selections when following live data. Read the latest resource after notifications.
Polling can coalesce updates. The scope revision is independent of board undo.
Never edit the reserved `.openscad-scope.json` or live staging files manually.

## Package models

```sh
openscad-agent precision '{"action":"list"}'
openscad-agent precision '{"action":"inspect","packageId":"DIP8_LM358P","variant":"maximum"}'
openscad-agent --root DIR precision '{"action":"step","packageId":"TO92_2N3904"}' --output to92.step
```

Inspect the source, measurement assumptions, selected dimensions and footprint.
Use `minimum`, `nominal` or `maximum` to explore the modeled envelope.
For mounting, supply a project and matching `placementId`. Check availability,
fit and STEP readback before using the geometry. For mounted parts,
`drills_mm` gives cutter centres and diameters in board coordinates.
TO-92 uses an elliptic body and round pins. DIP uses round pins and
rectangular shoulders. SOT23 tabs and 0805 end caps are simplified. These are simplified parametric
solids, with no manufacturer CAD certification or independent tolerance stack.
SOT23 is available standalone. The current board library lacks its matching
footprint. The optional OCCT backend is required for STEP. Without it the
catalog and inspection still work. There is no mesh fallback.
