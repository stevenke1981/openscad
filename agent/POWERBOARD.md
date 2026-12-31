# P4 · 5 V USB-C to 3.3 V carrier

The 56 × 36 × 1.6 mm carrier is for a small low-voltage load. It uses an [Adafruit 4090 breakout](https://www.adafruit.com/product/4090) mounted parallel to the PCB on a straight 1×8 male header at 2.54 mm pitch. Provide mechanical support for the module before repeatedly inserting a cable. The case study omits this support. The module contains the receptacle and two CC pull-downs. Orient the socket toward the left edge, components facing up. From bottom to top the holes are CC2, SBU1, D+, D−, CC1, SBU2, VBUS and GND. Only the top two holes connect to the carrier. See the [manufacturer's pin labels](https://cdn-shop.adafruit.com/970x728/4090-06.jpg). Do not fit extra CC resistors. There is no PD controller or data connection on the carrier.

## Build and verify

Use a new directory under an existing parent. From the repository root on Windows, run

```powershell
$cli = "build/agent/openscad-agent.exe"
& $cli --root build/agent help
& $cli --root build/agent doctor
& $cli --root build/agent powerboard --input agent/examples/powerboard.json
node agent/examples/build-power.cjs $cli P4 agent/examples/powerboard.json ngspice
```

Use the actual local ngspice executable name or absolute path. Omitting it skips the additional operating-point comparison. The builder requires an OCCT-enabled executable. The design, generated fabrication directory, pins, BOM, position table, simulation deck, verification report, SVG assembly and plane sheets and OpenSCAD preview share one request. Open assembly.scad and switch showCase, showLid or bare to inspect the assembly. The case is a clearance study with cable slots.

Qt Engineering → USB-C power board provides the same inputs and enables fabrication for the example. Use Space to preview. Inspect the result before using Export board to save a new JSON file including the X2 and drill strings. Set fabrication to false for a smaller preview.

For MCP use tools/list then tools/call with name powerboard and the same arguments. Subscribe to openscad://session before specifying a new output name such as rail.json. An output publication increments the workspace revision. Preview alone leaves the project unchanged. A failed mechanical check blocks fabrication data. A requested output may still contain diagnostic JSON. The CLI returns 3 for an invalid design and 1 for malformed parameters.

| Parameter | Range | Default |
|---|---|---|
| inputV | 4.75–5.25 V | 5 |
| loadMa | 0–80 mA external load | 50 |
| ledOhm | 680–3300 Ω | 1000 |
| lidHeightMm | 2–40 mm from PCB top | 14 |
| fabrication | Include the eight X2 and two drill files | false |
| requireOcct | Require a checked enclosure | false |

For an electrical-only build, check caseFit.checksPerformed separately. Require OCCT for mechanical acceptance. A 6 mm lid is a negative test. Exact OCCT solids include a board with all 28 drills, the shell walls and simplified component envelopes. Clearance must exceed 0.2 mm. This excludes connector insertion forces, tolerances, wire bends, solder joints and mounting hardware.

## Parts and assembly

- U1 is [Microchip MCP1700-3302E/TO](https://ww1.microchip.com/downloads/en/DeviceDoc/MCP1700-Data-Sheet-20001826F.pdf). Form its TO-92 leads to 2.54 mm pitch without crossing. With the flat face towards the lower board edge, pins 1–3 from left to right are GND, VIN and VOUT. Confirm package and pinout before assembly.
- C1 and C2 are nonpolar radial ceramic capacitors with 2.54 mm pitch and 2.2 µF nominal capacitance. Check for at least 1 µF effective capacitance under bias, temperature and tolerance. Choose bodies within the documented boxes. R1 uses 10 mm lead pitch. D1 is a low-current red 3 mm LED. Place the anode at A and cathode at K.
- J2 pin 1 supplies 3.3 V and pin 2 is GND. TP1, TP2 and TP3 are bare plated probe points for VBUS, output and GND. Mounts are four 3.2 mm non-plated holes at (4,4), (52,4), (4,32), (52,32) mm. Position data describes lead-row centres in top view. J1 uses the header centre as its placement anchor.
- L1 carries VBUS, 3.3 V and the LED branch. L2 is GND and L3 is 3.3 V. L4 carries ground returns. Board thickness is nominal. Ask the fabricator to confirm the stack, finished holes, mask polarity and copper clearances in an independent CAM viewer. No stencil is required for the through-hole carrier.
- Before applying power check pin orientation, solder bridges and continuity. Use a current-limited 5 V supply and verify TP1 and TP2 relative to TP3 before connecting a load. Do not drive the output externally. This prototype has no separate fuse, reverse-power protection or TVS. It has not been fabricated or USB-compliance tested.

## Electrical model

The native MNA model evaluates an operating point with the pass-element voltage drop fixed at the chosen input minus 3.3 V, an assumed 0.15 Ω incremental output resistance, 1.6 µA nominal bias, a 1.9 V fixed LED drop and a constant-current load. Use a new request when varying the supply. The generated SPICE circuit implements this DC equivalent. C1 and C2 are open at DC. The two solver results verify the same equations. This does not characterize startup, loop stability, thermal limits, dropout or transient protection. Validate the actual BOM and power limits on hardware.
