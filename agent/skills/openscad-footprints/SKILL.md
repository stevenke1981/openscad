---
name: openscad-footprints
description: Inspect the fixed PCB footprint catalog and prepare board placements for the OpenSCAD agent. Use when selecting a footprint, laying out component bodies, or generating a BOM or fabrication set.
---

# OpenSCAD Footprints

Query `footprints` to inspect fixed, trusted footprint definitions. It accepts `{}` or an optional `id`; no ID returns the catalog, and a specific ID returns a one-item array.

```powershell
openscad-agent --root F:/openscad/workspace footprints
openscad-agent --root F:/openscad/workspace footprints '{"id":"AXIAL_10"}'
```

Current IDs are `AXIAL_10`, `HEADER_2`, `DO_35`, `TO_92`, `DIP_8`, and `CHIP_0805`. Review pin order, pad geometry, drill, and body bounds from the returned definition before placement.

Each board placement uses a unique non-empty `name`, a catalog `footprint` ID, center `x` and `y` in millimeters, `rotation` of 0, 90, 180, or 270 degrees counter-clockwise (default 0), and a `nets` array in catalog pin order with exactly one non-empty string per pin. Optional `value` must be a string. Example:

```json
{
  "width": 30,
  "height": 20,
  "placements": [
    { "name": "R1", "footprint": "AXIAL_10", "x": 10, "y": 10,
      "rotation": 0, "nets": ["VIN", "OUT"], "value": "10k" },
    { "name": "J1", "footprint": "HEADER_2", "x": 22, "y": 10,
      "rotation": 0, "nets": ["VIN", "GND"], "value": "2 pin" }
  ],
  "traces": [
    { "net": "VIN", "width": 0.5, "points": [[5, 10], [5, 5], [20.73, 5], [20.73, 10]] }
  ]
}
```

Pass the board to `pcb`; its placement expansion returns numbered pads such as `R1.1` and `R1.2` in catalog pin order, plus 3D bodies generated from fixed templates. The board result includes `expanded` pads, `bom`, `valid`, `violations` and bodies in the SCAD source. Explicit pads, traces, and circuit components pass through unchanged. Placement checks report body bounds and conservative body collisions; PCB checks the expanded copper and connectivity. Placement does not route traces.

For the full workflow use a routed board that also has electrical `components`, such as [assembly.json](../../examples/assembly.json). The placement-only example above has no circuit to export.

```powershell
openscad-agent --root F:/openscad/workspace pcb --input F:/openscad/design/board.json
openscad-agent --root F:/openscad/workspace bom --input F:/openscad/design/board.json --output parts.csv
openscad-agent --root F:/openscad/workspace netlist --input F:/openscad/design/board.json --output demo.cir
openscad-agent --root F:/openscad/workspace fabricate --input F:/openscad/design/board.json --output board
```

`--output` requests a new flat filename under the configured root and refuses collisions. Preserve reference designators, pin order, nets, orientation, and values. Review generated SCAD, BOM, netlist, and CAM files; preview success does not certify full DRC or manufacturer compatibility.

## Checks

- Look up any ID before using it. Reject unknown IDs and pin-count mismatches rather than guessing.
- Run `ctest --test-dir build/agent --output-on-failure` after building and report the current exit code and test count.
