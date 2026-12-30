---
name: openscad-models
description: Inspect fixed electronic device models for OpenSCAD agent circuit and PCB simulation. Use when choosing a supported diode, transistor, or op-amp model.
---

# OpenSCAD Simulation Models

Use `vendors` for five datasheet-based approximations or to validate a local numeric D/Q/M card. See [model selection](../../P1.md).

Query `models` before using fixed-model devices in a normalized netlist or ngspice run. It accepts `{}` or an optional type filter. The response is an object containing a `models` array of `{name,type,definition}` entries; matching is case-insensitive and returned model names are canonical.

```powershell
openscad-agent --root F:/openscad/workspace models
openscad-agent --root F:/openscad/workspace models '{"type":"D"}'
```

| Model ID | Type | Electrical terminal fields |
| --- | --- | --- |
| `DIODE` | `D` | `a`, `b` |
| `NPN` | `Q` | `c`, `b`, `e` |
| `PNP` | `Q` | `c`, `b`, `e` |
| `NMOS` | `M` | `d`, `g`, `s`, `bulk` |
| `PMOS` | `M` | `d`, `g`, `s`, `bulk` |
| `OPAMP` | `X` | `plus`, `minus`, `out` |

Use the returned `name` as a component's `model`. For example:

```json
{ "name": "D1", "type": "D", "model": "DIODE", "a": "in", "b": "out" }
```

Devices `R`, `C`, `L`, `V`, and `I` use `name`, `type`, `a`, `b`, and numeric `value`; other device types use their named terminal fields plus `model`. In a board-linked simulation, component terminals must map to physical footprint pads on the matching nets. Optional `pinMap` is an array of positive, 1-based physical pad numbers in electrical terminal order. For example, a MOS bulk tied to the source can use `pinMap: [1, 2, 3, 3]`.

Definitions are fixed and illustrative. Inspect the returned definition and do not imply vendor-specific accuracy or add arbitrary model parameters. The built-in `simulate` solver is limited to linear `R`, `C`, `I`, and `V` elements; use `netlist` and `spice` to run the fixed nonlinear models through the restricted ngspice path.

## Checks

- Use `help` if a built version exposes a different catalog.
- Reject unknown IDs or types with the tool's error; do not silently substitute a part.
- Run `ctest --test-dir build/agent --output-on-failure` after building. A catalog query does not verify a circuit solution.
