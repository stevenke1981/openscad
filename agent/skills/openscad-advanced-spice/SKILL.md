---
name: openscad-advanced-spice
description: Configure ngspice AC sweeps, DC source sweeps, PULSE or SIN transient excitation in OpenSCAD Agent.
---

# OpenSCAD advanced spice

Start with `openscad-agent --root DIR help` and `doctor` in an existing local directory.
Use the same tool names with structured MCP arguments. Preview before writing new files.

Use `doctor` with `requireSpice` true. Start from `agent/examples/ac.json`, `dc.json`, `pulse.json` or `sine.json`. Preview via `netlist`, run `spice`, inspect returned samples, and use `waveform` for interactive plots. AC needs source `ac` magnitude and optional `phase` in degrees. Choose `dec`, `oct` or `lin` in `sweep.scale`. DC needs a voltage or current source name and signed step reaching stop. For transient waveforms supply every numeric field shown in the corresponding fixture with seconds and Hz. Never pass simulator commands, raw controls, or arbitrary file references. Check the actual time/frequency grid before comparing results.

See [P1](../../P1.md) for the complete CLI sequence and limitations.
Report the inputs, observed results, warnings and any failed checks.
