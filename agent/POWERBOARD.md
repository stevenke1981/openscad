# P4 Rev B · Native USB-C 5 V input

[Build Rev A](#p4--5-v-usb-c-to-33-v-carrier) for the breakout version. Omitting revision selects A. Rev B changes board dimensions, connector, enclosure and drilling. Do not interchange the two manufacturing sets.

## Rebuild the protected carrier

Run from the repository root with a fresh destination and a local OCCT-enabled agent. Replace the ngspice path with the simulator on this host.

```powershell
$cli = "build/agent/openscad-agent.exe"
& $cli --root build/agent help
& $cli --root build/agent doctor
& $cli --root build/agent powerboard --input agent/examples/powerboard-b.json
node agent/examples/build-power.cjs $cli P4-B agent/examples/powerboard-b.json build/p0/Spice64/bin/ngspice_con.exe
```

The last command generates a STEP assembly, SCAD preview, top view, both inner layers, parts and drill tables, DC and transient decks, CSV curves, CAM audit and ten fabrication files. The builder requires STEP transfer and readback. Leaving off the simulator skips both ngspice checks. `design.json` omits inline STEP text, saved separately as `assembly.step`.

In Engineering choose **USB-C power board → Use Rev B** to keep current parameters, or load [the B example](examples/powerboard-b.json) for the 16 mm lid. Preview with Space. Export board saves JSON with the fabrication set. To export a STEP file directly use `"step":true,"fabrication":false`. The PCB preview plots output voltage and junction temperature. Inspect the JSON for sampled values and conflicts.

For MCP call `powerboard` with the same JSON. Subscribe to `openscad://session` before requesting an authorized new JSON `output`. A preview does not publish a change. An invalid output can contain diagnostics. Check `valid` and `caseFit.checksPerformed` before using results. `doctor` reports the B electrical and CAM probe as `electronics.powerboardB` and the OCCT capability as `electronics.powerboard.backendAvailable`.

| Rev B input | Meaning |
|---|---|
| revision | B. The Rev A input, load, LED and lid ranges below still apply. B defaults to a 16 mm lid. |
| ambientC | −20 to 85 °C, default 25 |
| assemblyToleranceMm | Total relative displacement budget between two objects, including dimensional uncertainty, 0–3 mm, default 0.35 |
| step | Return a validated STEP in caseFit.step, requires OCCT |
| auditFiles | Object mapping the ten exact fabrication filenames to file contents read from disk. Revalidate without requesting output files. |

## Fabrication and orientation

- 80 × 36 × **1.0 mm** four-layer carrier. Top view, origin lower left, L1 power, L2 GND, L3 3.3 V, L4 return. 0.45 mm traces, 0.19 mm nominal clearance rule. Four Ø3.2 mm NPTH mounts at (4,4), (76,4), (4,32), (76,32). Confirm the dielectric stack and stiffness with the fabricator.
- [Kycon KUSBV67X-TH-CS-6-BTR drawing A2](https://www.kycon.com/Pub_Eng_Draw/KUSBV67X-TH-CS-6-BTR.pdf), vertical, centred at (11,18), viewed from above. Left to right A1 GND, B9 VBUS, A5 CC1, B5 CC2, A9 VBUS, A12 GND. Two shell stakes bond to GND. Use separate 5.1 kΩ 1% resistors R2 and R3 to GND. No data or PD controller. [CC termination reference](https://www.ti.com/lit/ds/symlink/tps25862-q1.pdf).
- Six horizontal plated slots 0.80 × 0.50 and two vertical stakes 0.60 × 1.60 mm use G85. `Drill_mm` gives cutter width, slot columns include end radii. The carrier enlarges the contact lands to Ø1.00 mm for a 0.10 mm nominal ring at each end. Shell lands are 1.10 × 2.10 mm obrounds. A 1.30 mm nominal tail projects 0.30 mm below a 1.0 mm board. Verify finished slot sizes, plating, lead insertion and solder fill before assembly.
- J1 VBUS and TP1 feed F1 [Bourns MF-R025](https://www.bourns.com/docs/product-datasheets/mf-r.pdf). F1 feeds the cathode of D3 [Vishay P6KE6.8A](https://www.vishay.com/docs/88369/p6ke.pdf) and the anode of D2 [1N5817](https://www.vishay.com/docs/88525/1n5817.pdf). D3 band faces left, D2 band faces right towards VIN. D3 anode connects to GND. U1, C1/C2, D1, R1 and J2 use the Rev A values and orientations. Probe TP1 and TP2 relative to TP3.
- F1 is a resettable fuse with 250 mA hold and 500 mA trip ratings at 23 °C. These are not instantaneous limits. A current-limited output fault may never trip F1. D2 opposes backfeed to USB, with reverse leakage. Do not drive J2 externally. The TVS has 5.8 V stand-off and a 10.5 V clamp at 57.1 A. That clamp **exceeds the regulator rating**. There is no surge, ESD or sustained overvoltage qualification. No trip-time, reverse-current or surge waveform is inferred from the DC deck.

## Verification boundaries

The native transient integrates C1, C2, a unidirectional feed, LED and a bounded current servo in 10 ns steps. Supply ramps in 100 µs. The external load changes from zero at 1 ms. The transient must settle within 1 mV of the MNA operating point. The model assumes 1.5 Ω cold fuse resistance, 100 µA TVS leakage, 0.30 V Schottky drop, 0.18 V dropout headroom, 250 mA pass limit and 3 µs loop time. The ngspice behavioural deck integrates the same circuit independently and compares peak, load-step minimum and final voltage. Neither deck is a vendor macromodel. Thermal rise uses steady DC dissipation, TO-92 θJA of 92 °C/W from [DS20001826F](https://ww1.microchip.com/downloads/en/DeviceDoc/MCP1700-Data-Sheet-20001826F.pdf), and an assumed 30 s time constant. Measure actual temperatures, startup and load response on hardware.

The isolated reader in `powerboard/audit.cc` has no dependency on the existing CAM reader or Gerber generator. It checks the emitted metric X2 subset and G85 program against pad, track, layer, drill and plane data. It checks silk presence and exact file identity, not character recognition. Supplied artwork is revision-locked and byte-compared as well. Reformatting may fail this check. A separate fabricator CAM review is still required.

OCCT23 builds nominal B-Rep solids including the slotted board, connector shell and tongue, leads, formed packages, side openings and lid. It checks clearance to the shell, all part pairs and a 13 × 7 mm plug gauge through a 16 × 10 mm access opening. Worst clearance must exceed 0.20 mm. Socket fit separately assumes 0.05 mm radial registration. A 12 mm lid or a 0.85 mm assembly budget must fail. The access opening does not implement a sealed IP67 panel. These are dimensioned parametric approximations. Vendor-internal details, mating forces, gasket compression, actual fasteners, solder fillets, insertion depth and cable bends remain outside the model. Verify actual parts, tolerances and USB performance before fabrication.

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
