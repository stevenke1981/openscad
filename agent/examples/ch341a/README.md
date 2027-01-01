# CH341A USB programmer and UART board

Output of `build-board.cjs` and `board-kicad.cjs` for `ch341a-design.cjs`. 64 x 40 mm, four layers, 3.3 V logic.

**Checked on the computer only. No board has been made or tested.** The agent reports no ERC or DRC violations. KiCad 10.0.9 reports no errors and no unconnected items in `kicad-drc.json`. Its 44 warnings are 42 missing library paths and 2 silkscreen lines of the USB receptacle at the board edge.

| File | Content |
|---|---|
| `ch341a-gerber.zip` | Gerber and drill files, exported by KiCad |
| `bom.csv`, `placement.csv` | Parts with order numbers, and positions with KiCad angles |
| `ch341a.kicad_pcb`, `ch341a.kicad_pro` | KiCad board |
| `project.json` | Project of the `eda` tool |
| `ch341a.step`, `*.png` | 3D model and pictures |

- JP1 selects PROG (SPI and I2C) or UART. Reconnect USB after a change.
- Flash chips for 1.8 V are not supported.
- Check part angles in the preview of the assembly house, and the stock of the CH341A before ordering.
- KiCad has no 3D model of the TYPE-C-31-M-12. The STEP file and pictures show a similar receptacle. The pads are those of the TYPE-C-31-M-12.
