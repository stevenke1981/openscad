# ESP32-S3 TSOP48 programmer and router UART

A 88 x 62 mm, four layer board that reads and writes 3.3 V parallel flash in TSOP48, 25xx SPI flash by clip, and opens the serial console of a router.

**Checked on the computer only. No board has been made, and the firmware has never run on an ESP32 or with a real flash chip.** See [Checks](#checks).

## Parts of the board

| Part | Use |
|---|---|
| J1 | USB-C, power and data. The ESP32-S3 appears as a serial port |
| J2 | TSOP48 to DIP48 adapter, rows 15.24 mm apart |
| JP1 | Pin 13 of the socket: `NAND` or `NOR` |
| J3 | 25xx SPI flash. The columns are the two sides of the chip: CS, DO, WP, GND and 3V3, HLD, CLK, DI |
| J4 | Router: GND, TX, RX, VIO, RST. TX is the output of this board and goes to RX of the router |
| JP2 | UART level: `3V3`, or `VIO` to use the level the router puts on the VIO pin, 1.65 to 5.5 V |

The flash supply comes from a switch that limits it to about 0.23 to 0.30 A. LED3 shows that it is on, LED4 that it is overloaded.

## Supported chips

- NAND: x8, 3.3 V, one chip select. ONFI chips and common SLC ID codes are found automatically, others need `--geometry`.
- NOR: 29LV, 29GL and similar with a BYTE# pin, AMD commands and CFI, up to 8 MiB.
- SPI NOR: 3.3 V 25xx up to 64 MiB, for erase in 64 KiB blocks.

**Do not insert** 1.8 V chips, 16 bit NAND or NOR without BYTE# (pin 47 is VIO there).

## Before the first chip

1. **Check the adapter with a multimeter.** Socket pin n must reach pin n of the TSOP48. Some adapters count from the other half: on the Waveshare TSOP48 to DIP48, DIP pin 1 is chip pin 25. Such an adapter fits when it is turned by 180 degrees.
2. Set JP1 before the chip goes in.
3. Without a chip, run `info nand` and measure 3.3 V between pins 37 and 36 while LED3 is on.
4. Never power a router from this board. Use VIO only as the level input.
5. With an SPI clip, the router must be off, and the TSOP48 socket empty.

## Firmware

ESP-IDF 5.5.3, in an ESP-IDF terminal:

```
cd firmware
idf.py set-target esp32s3
idf.py -p COM5 flash
```

For the first time hold BOOT, press RESET, then release BOOT. `tsop48-firmware.bin` is the same firmware as one image: `esptool --chip esp32s3 -p COM5 write_flash 0x0 tsop48-firmware.bin`.

## Host tool

Needs Python 3.9 and `pip install pyserial`.

```
python host/tsop48.py --port COM5 info nand
python host/tsop48.py --port COM5 read nand dump.bin --twice
python host/tsop48.py --port COM5 write nand new.bin --backup before.bin
python host/tsop48.py --port COM5 write nor boot.bin --offset 0x0 --backup before.bin
python host/tsop48.py --port COM5 uart --baud 115200
python host/tsop48.py --port COM5 reset
```

- `write` and `erase` need `--backup FILE` or `--no-backup`. Everything written is read back and compared. Files are never overwritten.
- **NAND files hold page and spare bytes as stored.** The tool neither makes nor corrects ECC, so a plain firmware image without ECC does not boot. A few flipped bits are normal on NAND, so `--twice` and the check after writing may report them. `--allow-bits` accepts some.
- Blocks marked bad are never erased. Their data is left out, or moves to the next good block with `--skip-bad`. Which one a router expects depends on its boot loader. Some controllers put ECC in the first spare byte, which looks like a mark.
- Ctrl-] leaves the console.

## Rescue of a router

1. Connect GND, TX and RX, set the level with JP2, and start `uart`.
2. Power the router and stop its boot loader with the key it names. Load a working image as the router maker or OpenWrt describes for that model, often by TFTP.
3. If the boot loader is gone, read the flash twice, keep the dump, and write a repaired dump of the same unit. Dumps hold calibration data and the MAC address, so a dump of another unit is a last resort.

## Checks

- Agent: no ERC or DRC violations, no open nets.
- KiCad 10.0.9: no errors and no unconnected items in `kicad-drc.json`. Its 83 warnings are 79 missing library paths and 4 silkscreen lines of the module and the USB receptacle at the board edge.
- Firmware: compiles with ESP-IDF 5.5.3. Its flash and protocol code also runs against simulated NAND, NOR and SPI chips that are wired by the net list of this board. `ctest -R agent-tsop48` runs this with the real host tool.
- Not checked: real chips, signal quality, speed, supply noise, heat, USB, the UART level shifters, radio. The firmware does not use Wi-Fi.

## Files

| File | Content |
|---|---|
| `tsop48-gerber.zip` | Gerber and drill files, exported by KiCad |
| `bom.csv`, `placement.csv` | Parts with order numbers, and positions with KiCad angles |
| `tsop48.kicad_pcb`, `tsop48.kicad_pro` | KiCad board |
| `project.json` | Project of the `eda` tool, made by `../build-board.cjs ../tsop48-design.cjs` |
| `tsop48.step`, `*.png` | 3D model and pictures, without the two keys, for which KiCad has no model |
| `tsop48-firmware.bin` | Firmware image for address 0 |
| `firmware/`, `host/`, `test/` | Firmware, host tool, simulator |

- Few of the 1x24 sockets for J2 were in stock. Any 2.54 mm female header cut to 24 pins fits.
- Check part angles in the preview of the assembly house before ordering.
- KiCad has no 3D model of the TYPE-C-31-M-12. The STEP file and pictures show a similar receptacle.
