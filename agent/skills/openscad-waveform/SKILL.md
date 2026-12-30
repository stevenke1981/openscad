---
name: openscad-waveform
description: Plot AC Bode, DC sweep or transient results as an offline interactive HTML waveform viewer.
---

# OpenSCAD waveform

Start with `openscad-agent --root DIR help` and `doctor` in an existing local directory.
Use the same tool names with structured MCP arguments. Preview before writing new files.

Pass a circuit directly to `waveform` with ngspice configured, or pass a prior `spice` response with `analysis` and `samples`. Use `signals` such as `["v(out)","i(v1)"]` to choose initial traces and `title` to label the plot. Request a new `.html` output. Inspect amplitude, phase and cursor values. Zoom with the wheel, pan by dragging, press left/right arrows on the plot to step through samples, and Home to reset. Preserve the raw samples for quantitative reporting. Operating points have only one result and no sweep to plot.

See [P1](../../P1.md) for the complete CLI sequence and limitations.
Report the inputs, observed results, warnings and any failed checks.
