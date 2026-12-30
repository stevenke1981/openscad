---
name: openscad-spice
description: Import a restricted SPICE netlist, run operating point, AC, DC or transient analysis, and optionally compare with ngspice using the OpenSCAD agent. Use for circuit JSON, `.cir` files, board-linked simulation, or simulation result review.
---

# OpenSCAD SPICE

Use `spice` to validate and normalize a deliberately restricted SPICE subset, then run the normalized deck with ngspice. It never executes free-form simulator controls. Inputs can be a board/circuit JSON payload, a JSON object with a `netlist` string, or a `.cir` file passed as `spice --input FILE.cir`.

```powershell
openscad-agent --root F:/openscad/workspace netlist --input F:/openscad/design/board.json --output demo.cir
openscad-agent --root F:/openscad/workspace spice --input F:/openscad/workspace/demo.cir
openscad-agent --root F:/openscad/workspace spice '{"netlist":"P0 divider\nV1 IN 0 DC 5\nR1 IN MID 10k\nR2 MID 0 10k\n.op\n.end\n"}'
```

Netlists need a title, supported elements, `.op`, `.ac`, `.dc` or `.tran <step> <stop>`, and `.end`. Passive/source elements are `R`, `C`, `L`, `V`, and `I`. Fixed-model device forms are `D`, `Q`, `M`, and `X`; use definitions from `models` or `vendors`. Only built-in subcircuits are supported. The importer always reserializes accepted input to the safe structured subset. Unsupported controls, includes, continuation or behavioral syntax, and arbitrary simulator commands or model code must be rejected, not forwarded.

For JSON, circuit devices use `name`, `type`, numeric `value` for linear devices, and terminal fields: `a`/`b` for `R C L V I`; `a`/`b`/`model` for `D`; `c`/`b`/`e`/`model` for `Q`; `d`/`g`/`s`/`bulk`/`model` for `M`; `plus`/`minus`/`out`/`model` for `X`. Board-linked circuits also require footprint pad names and nets that match each component's terminals. Optional `pinMap` lists positive 1-based physical pads in electrical terminal order, such as `[1,2,3,3]` for a MOS bulk tied to source.

`netlist` returns normalized SPICE text, `analysis`, and node names; `--output demo.cir` writes the text to a new file. `spice` runs ngspice and returns `analysis`, `voltages`, and branch `currents`; sweeps and transient runs return the adaptive `samples` grid. `simulate` uses the agent's separate built-in solver and does not require ngspice. For JSON transient input, `step` and `steps` set the timestep and count; `uic` defaults to `true`, and `false` requests an initial DC operating point.

## Optional ngspice

`spice` requires a console executable selected with `--ngspice EXE`, `NGSPICE_BIN`, or `PATH`. Use `doctor '{"requireSpice":true}'` for strict readiness. The standalone runtime is optional and does not require changing global configuration. When comparing results, label which solver produced each result. ngspice-reported branch currents are not necessarily a current entry for every component.

## Limits and verification

- See [P1](../../P1.md) for sweep settings, waveform sources and numeric device cards. Never run `.control`, `.include`, arbitrary simulator commands, or user-supplied model code.
- Fixed model definitions are illustrative. The agent is not a general SPICE implementation and does not establish bench behavior, parasitics, thermal behavior, or manufacturer compliance.
- Preserve exact importer errors and generated normalized input for reproducibility. A successful parse is not proof the analysis is physically valid.
- Run the agent tests after building:

```powershell
ctest --test-dir build/agent --output-on-failure
```

Set `-DNGSPICE_TEST_EXECUTABLE=<absolute path to executable>` at CMake configure time for ngspice integration tests. Report whether those tests actually ran. The app runtime can be selected with `--ngspice`, `NGSPICE_BIN`, or `PATH` independently of the test setting.
