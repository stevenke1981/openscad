# Motor guard for 110 and 220 V

A 149 x 62 mm, four layer ESP32-S3 board for a single phase AC motor of about 1 HP. It runs on 110 to 220 V itself and switches the motor by a contactor:

- at most 30 minutes of running, then 15 minutes of rest before the next start
- off when the current stays too high for 5 s
- off when the motor stands although it has power
- counts every stop, and gives an alarm by lamp, sound and relay contact

**Checked on the computer only. No board has been made, and nothing was tested with mains voltage, a contactor or a motor.** See [Checks](#checks).

## Danger

**The right part of the board carries 110 to 220 V. Touching it can kill.**

- The mains side has to be wired and checked by an electrician, in a closed box. Nobody may touch the board while the breaker is on, also not the keys. Lead keys and lamps to the outside or use a box with insulated pushers.
- Switch the breaker off before opening the box. At 220 V both wires can be live, so use a two pole breaker.
- Plastic screws and spacers for the two holes in the mains zone. At least 8 mm between metal and everything in that zone, also below the board.
- Keep the wires of J2, J3 and J4 away from mains wires, and fix them.
- Set up and test over USB with the breaker **off**. USB alone runs everything but the contactor.
- This board is no safety device and no emergency stop. It has no approval.

## Wiring

```
                     +---- J6 L
L ---- breaker ------+                      J5 left ---- A1 contactor coil A2 ---- J5 right
N ---- breaker ------+---- J6 N
                     |
                     +---- contactor, both wires ---- overload relay ---- motor
```

- **Contactor:** coil for 110 or 220 V AC, the same voltage as at J6, with at most 1 A at pull-in. Motor rating (AC-3) for 1 HP: 22 to 25 A at 110 V, 12 A at 220 V. The name plate of the motor decides.
- **Overload relay:** set to the current on the name plate, with its normally closed contact in series with the coil. It stays the main protection against too much current, this board is the second. A three pole relay needs the current through all three poles in series.
- **Example for 1 HP at 220 V, 60 Hz**, from the selection table of the Shihlin catalogue: contactor S-P11 with an AC 220 V coil (55 VA at pull-in), and overload relay TH-P12 with the 6.5 A heater (5 to 8 A), or the 9 A heater (7 to 11 A) when the name plate says more than 7.5 A. Not the PP type, which is for three phases. Not tested with this board.
- The middle screws of J5 and J6 stay empty. The frame of the motor and a metal box have to be earthed, with their own wire and not by way of this board.
- The fuse F2 is for the board and the coil only. It is soldered in, and when it blows something is broken.
- Clip the current transformer around **one** of the two motor wires, behind the contactor.

## Protection

- **START switches on, START again switches off.** POWER shows that the contactor gets its supply, and blinks while the motor has to rest.
- **30 minutes, then 15 minutes of rest.** Switching off and on again gives no extra time: only a whole rest of 15 minutes starts the 30 minutes again. Without power to the board, the rest starts from the beginning. The time needs no sensor and no learning.
- **Too much current:** more than 1.5 times the highest current seen while learning, for 5 s. The motor then has to rest too. `trip 20` sets 20 A instead. Without learning and without `trip` this is off.
- **A motor that stands** although it has power goes off after 3 s, or after 10 s from START. This needs learning.
- The motor never starts alone. After a loss of supply, somebody has to press START.
- If the motor still runs 30 s after it was switched off, the alarm sounds and cannot be muted: the contacts may have welded. Switch off at the breaker. This needs learning.

## How it senses

Use one or more of the three. All channels that were learned have to say "runs", so a broken belt is a stop although the motor still draws current.

| Channel | Connection | Good for |
|---|---|---|
| Vibration | U3 on the board. Works only when the box is fixed to the motor or its frame | Extra check, when the box shakes with the motor |
| Current | J3: clip-on current transformer with current output, 100 A : 50 mA (SCT-013-000), up to about 30 A | **The main channel for an AC motor.** Around one insulated wire, never around the whole cable |
| Rotation | J2: 5 V, SIG, GND for a Hall switch or NPN proximity sensor with open collector | Shafts, belts and fans |

- Do not use transformers with a voltage output (SCT-013-030 and similar).
- A proximity sensor for 12 to 24 V needs its own supply. Connect its GND and its NPN output here. PNP outputs do not fit.
- The four metal mounting holes are connected to GND of the low voltage side.

## Use

1. With the breaker off, connect USB and check the settings with `status`. Disconnect USB, close the box, and switch the breaker on.
2. Green and red blink in turn: nothing is learned yet.
3. **Learn.** The motor is off and stands. Hold SET for 3 s. Red flickers for 6 s, then green blinks slowly.
4. Press START, let the motor reach its speed, and press SET. Green flickers for 11 s, then stays on.
5. Test it before use: with `limit 1` and `rest 1`, the motor has to go off after one minute, and START has to be refused for another minute. Then set `limit 30` and `rest 15` again.

| Lamp | Meaning |
|---|---|
| Green | Motor runs |
| Green, red blinks | Motor runs, **but it has stopped since somebody last looked** |
| Red | Motor stands or was switched off by the board. SET or START clears it. At a stop or too much current the buzzer sounds until then, at the end of the time for 3 s |
| Red blinks | Motor is off, and it has stopped by itself since somebody last looked |
| Red flickers | The vibration sensor does not answer, or the motor runs without power |

- A stop counts after 3 s. `time 10` changes it to 10 s. The motor counts as running again after 1 s. A rotation sensor needs more time at low speed: a stop shows when a pulse is later than twice the learned gap.
- Press SET to acknowledge. The count stays.
- Relay J4: RUN to COM is closed while the motor runs. STOP to COM is closed at a stop, without power, and before learning. 30 V and 1 A at most.
- Learn with the heaviest normal load, or the motor may be switched off at that load. Learn again after changing the load.
- No stop is recorded while the board itself has no power.

## USB serial port

Any terminal program, any speed. Commands end with Enter:

| Command | Use |
|---|---|
| `status`, `log` | One line with state, stops, times and values. `log` repeats it every second |
| `learn`, `next`, `cancel` | Learning as with the key |
| `ack`, `clear` | Acknowledge. Set the count and times to zero |
| `time 3` | Seconds until a stop counts, 0.5 to 600 |
| `limit 30` | Minutes of running between two rests, 0.1 to 1440. 0 for no limit |
| `rest 15` | Minutes of rest, 0 to 1440 |
| `trip 20` | Amperes that switch off after 5 s, 0.5 to 30. 0 for 1.5 times the learned current |
| `off` | Motor off. There is no command to start it |
| `cut on`, `cut off` | Switch off a motor that stands |
| `contactor on`, `contactor off` | Whether J5 is used |

## Firmware

ESP-IDF 5.5.3, in an ESP-IDF terminal:

```
cd firmware
idf.py set-target esp32s3
idf.py -p COM5 flash
```

For the first time hold SET, press RESET, then release SET. `motor-firmware.bin` is the same firmware as one image: `esptool --chip esp32s3 -p COM5 write_flash 0x0 motor-firmware.bin`.

## Checks

- Agent: no ERC or DRC violations, no open nets.
- KiCad 10.0.9: no errors and no unconnected items in `kicad-drc.json`. Its 84 warnings are 79 missing library paths, 4 silkscreen lines of the module and the USB receptacle at the board edge, and the name of D5 on a line.
- `motor.kicad_dru` lets KiCad check the distances on every copper layer: at least 8 mm from mains to everything else, and 3 mm between mains nets. Both hold. The screws of J5 and J6 that stay empty are 2.4 mm from their neighbours. This is a check of copper, no proof that a standard is met.
- Pins of the LIS2DW12, both relays and the buzzer were compared with the data sheets of their makers.
- Firmware: compiles with ESP-IDF 5.5.3. `ctest -R agent-motor` runs its decision code with made up motors: short and long stops, stops at power on, a broken belt, a failed sensor, learning without a difference, the end of the time with and without working sensors, a rest that is cut short, also by loss of supply, too much current, a jammed motor, and a welded contactor.
- Not checked: anything with mains voltage, insulation, heat, surges, radio noise, real motors and contactors, the smallest vibration and current it can tell, the sensor drivers on real hardware, electrical noise near a motor or inverter, the buzzer and relay, USB. Wi-Fi is not used.

## Files

| File | Content |
|---|---|
| `motor-gerber.zip` | Gerber and drill files, exported by KiCad |
| `bom.csv`, `placement.csv` | Parts with order numbers, and positions with KiCad angles |
| `motor.kicad_pcb`, `.kicad_pro`, `.kicad_dru` | KiCad board and its rules for mains |
| `motor.step`, `*.png` | 3D model and pictures, without the three keys, for which KiCad has no model |
| `motor-firmware.bin` | Firmware image for address 0 |
| `firmware/`, `test/` | Firmware and its test |

- There is no `project.json` here on purpose. The `eda` tool draws the inner planes over the whole board, also below the mains parts, so Gerber files made from its project would be dangerous. Use the files of this folder only. `../board-kicad.cjs` ends the planes at the low voltage side.
- The pictures show F2 as a resistor and K2 in orange, for lack of better models.
- The contactor, the overload relay, the current transformer and the rotation sensor are not in `bom.csv`.
- Check part angles in the preview of the assembly house before ordering.
