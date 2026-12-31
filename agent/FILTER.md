# RC-01 · build a two-layer low-pass filter

Use this board to connect a low-impedance signal generator to a high-impedance input. J1 pin 1 drives R1. The far end of R1 feeds J2 pin 1 and C1 pin 1. Both pin 2 header connections and C1 pin 2 share the bottom ground trace. Pin 1 is the upper pad in the assembly drawing. There is no power regulator or protection circuit.

| Part | Nominal choice | Verify before ordering |
| --- | --- | --- |
| J1, J2 | Vertical 1×2 header, 2.54 mm pitch | 1 mm plated holes, 1.9 mm pads |
| R1 | 1 kΩ axial | 10 mm formed lead pitch, 0.8 mm holes |
| C1 | 100 nF nonpolar radial | 5 mm pitch, 0.8 mm holes |

Board size is 32 × 18 × 1.6 mm. Default trace width is 0.4 mm and design clearance is 0.25 mm. All placement coordinates are millimetres from the bottom left in top view. Rotation follows the pin 1 to pin 2 vector. The SCAD bodies approximate component envelopes. Confirm finished hole allowances, lead and body dimensions, voltage ratings, placement rotations, drill registration, mask polarity and profile with your chosen parts and board shop. Inspect the artwork in an independent CAM viewer before fabrication.

## Reproduce from the repository root

Use a fresh destination with an existing parent. Use your local executable paths.

```sh
node agent/examples/build-filter.cjs build/agent/openscad-agent.exe RC-01 agent/examples/filterboard.json ngspice
openscad-agent --root RC-01 wholeboard --input RC-01/reroute.json
```

Omit the final ngspice argument to skip the independent AC sweep. The builder uses Node core modules and invokes a fixed set of CLI commands. It rejects an existing directory. Inspect verification.json and assembly.svg. Open filter.scad in OpenSCAD and set bare=true to hide the parts. The fabrication directory contains top and bottom copper, top and bottom solder mask, top legend, a profile and plated Excellon drills. BOM and placement files describe manual through-hole assembly.

The standalone filterboard tool takes examples/filterboard.json via CLI --input, MCP tools/call or Qt preview. It returns board, components, in-memory files, timeConstantS, cutoffHz and voltageAtCutoff. Adjust resistanceOhm, capacitanceNf, inputV or traceWidthMm in a copy of the request. Footprint sizes remain fixed. Example generator outputs are derived from that same request. The builder checks copper geometry against the board, compares each exported layer with the in-memory output and checks hole centres and diameters. These are internal consistency checks.

The default time constant is 100 µs. For an ideal voltage source and no load, H(f) = 1 / (1 + j 2π f R C). The default cutoff is 1591.55 Hz, gain −3.0103 dB and phase −45°. The 3.3 V setting is a DC bias. AC analysis uses unit amplitude. With ngspice, ac.csv contains 81 frequencies over four decades and verification.json records the largest complex error versus the formula. A 50 Ω source adds series resistance and a load changes the transfer function.

The example requests removal of track_IN and locks track_OUT and track_GND. Review rerouted-preview.json separately. The fabrication set always describes the original verified board. A failed reroute returns the original copper. Do not mix the preview with production files.
