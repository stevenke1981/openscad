# Motor starter for 220 V

A 185.5 x 62 mm, four layer ESP32-S3 board that switches and protects a single phase AC motor of about 1 HP. The motor connects to the board. No contactor and no overload relay are needed besides it:

- two relays switch both wires of the motor, and every start tests them for welded contacts
- overload protection with the current of the name plate, like the dial of an overload relay
- START and STOP buttons outside the box. STOP cuts the coils without any software
- at most 30 minutes of running, then 15 minutes of rest before the next start
- off when the motor stands although it has power
- counts every stop, and gives an alarm by lamp, sound and relay contact

**Checked on the computer only. No board has been made, and nothing was tested with mains voltage or a motor.** See [Checks](#checks).

## Limits

- **10 A for the motor.** That fits 1 HP at 220 V, which is 5 to 8 A. It does not fit 1 HP at 110 V, which is about 16 A. The board works at 110 V too, for motors up to 10 A.
- Order the board with 2 oz copper on the outer layers for more than 7 A. By the IPC-2221 formula, the narrowest single layer trace (4 mm) gets about 11 K warmer at 7 A and 26 K at 10 A with 1 oz.
- The two relays have a UL motor rating of 2 HP at 250 V. They are no contactor by IEC 60947-4-1, and the overload protection has no approval. Where rules ask for an approved motor starter, use one.

## Danger

**The right part of the board carries 110 to 220 V. Touching it can kill.**

- The mains side has to be wired and checked by an electrician, in a closed box. Nobody may touch the board while the breaker is on, also not the keys. Use buttons outside, at J3 and J7.
- **The breaker is part of the protection.** Only it protects the motor wires against a short circuit. Two poles, 15 A, or what the electrician chooses.
- Switch the breaker off before opening the box. Relays that are off are no safe disconnection.
- Plastic screws and spacers for the two holes at the right edge. At least 8 mm between metal and everything in the mains zone, also below the board.
- Keep the wires of J2, J3, J4 and J7 away from mains wires, and fix them. Use buttons for mains voltage.
- Set up over USB with the breaker **off**. With USB alone the relays have no supply, and START is refused.
- The STOP button is no emergency stop.

## Wiring

```
L ---- two pole ---- J6 L        J5 left  ---- motor
N ---- breaker  ---- J6 N        J5 right ---- motor

J3  STOP button, normally closed. Without a button: a wire between the two screws
J7  START button, normally open. May stay empty
```

- The middle screws of J5 and J6 stay empty. At 220 V between two live wires, L and N are those two.
- The frame of the motor and a metal box have to be earthed, with their own wire and not by way of this board.
- The fuse F2 is for the board only. It is soldered in, and when it blows something is broken.

## Protection

- **Overload.** Send `motor 6.2` with the current of the name plate. It is 5 A until then, and 10 A at most. The board adds up the heat: 1.05 times this current runs for ever, 1.5 times goes off after about a minute when the motor is warm, and 7.2 times after 6 s when it is cold. Those are times of class 10 A. The heat is kept over a loss of supply.
- **Too much current for 5 s:** more than 1.5 times the highest current seen while learning, or 3 times `motor` without learning. `trip 20` sets 20 A instead.
- After both, the motor has to rest like after the full time.
- **Welded contacts.** At every start one relay closes half a second before the other, in turns. Current at that moment means that the other one has welded: the board switches off and refuses every start, until both relays were changed and somebody sent `repaired`. The good relay still switches the motor off meanwhile. If current flows after both were switched off, the alarm sounds and cannot be muted: switch the breaker off.
- **30 minutes, then 15 minutes of rest.** Switching off and on again gives no extra time: only a whole rest of 15 minutes starts the 30 minutes again. Without power to the board, the rest starts from the beginning.
- **A motor that stands** although it has power goes off after 3 s, or after 10 s from START. This needs learning.
- **START switches on, START again switches off.** POWER shows that the motor has power, and blinks while it has to rest. The motor never starts alone: not after a loss of supply, and not when STOP is released.

## How it senses

Use one or more of the three. All channels that were learned have to say "runs", so a broken belt is a stop although the motor still draws current.

| Channel | Connection | Good for |
|---|---|---|
| Vibration | U3 on the board. Works only when the box is fixed to the motor or its frame | Extra check, when the box shakes with the motor |
| Current | U5 on the board, up to about 35 A | **The main channel for an AC motor** |
| Rotation | J2: 5 V, SIG, GND for a Hall switch or NPN proximity sensor with open collector | Shafts, belts and fans |

- A proximity sensor for 12 to 24 V needs its own supply. Connect its GND and its NPN output here. PNP outputs do not fit.
- The four metal mounting holes are connected to GND of the low voltage side.

## Use

1. With the breaker off, connect USB, send `motor` with the current of the name plate, and check the settings with `status`. Disconnect USB, close the box, and switch the breaker on.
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
- Alarm relay J4: RUN to COM is closed while the motor runs. STOP to COM is closed at a stop, without power, and before learning. 30 V and 1 A at most.
- Learn with the heaviest normal load, or the motor may be switched off at that load. Learn again after changing the load.
- No stop is recorded while the board itself has no power.

- SET sits on the board, below the closed cover while the breaker is on. Use an insulated pusher through the cover, or the commands below over a USB cable that leaves the box.
- A beep at START and nothing more: the motor has to rest, STOP is open, or a relay has welded. `status` tells which.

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
| `motor 6.2` | Current on the name plate in amperes, 0.5 to 10, for the overload protection |
| `trip 20` | Amperes that switch off after 5 s, 0.5 to 35. 0 for 1.5 times the learned current, or 3 times `motor` without learning |
| `off` | Motor off. There is no command to start it |
| `cut on`, `cut off` | Switch off a motor that stands |
| `repaired` | Allows starts again after welded relays were changed |
| `relays on`, `relays off` | Off: something else switches the motor, and the board only watches |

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
- KiCad 10.0.9: no errors and no unconnected items in `kicad-drc.json`. Its 93 warnings are 89 missing library paths and 4 silkscreen lines of the module and the USB receptacle at the board edge.
- `motor.kicad_dru` lets KiCad check the distances on every copper layer: at least 8 mm from mains to everything else, and 3 mm between mains nets. Both hold. The screws of J5 and J6 that stay empty are at least 2.3 mm from their neighbours. The two ends of the current sensor U5, which have the same voltage, are 1 mm apart. This is a check of copper, no proof that a standard is met.
- Pins of the LIS2DW12, the relays, the 5 V converter and the buzzer were compared with the data sheets of their makers.
- Firmware: compiles with ESP-IDF 5.5.3. `ctest -R agent-motor` runs its decision code with made up motors: short and long stops, stops at power on, a broken belt, a failed sensor, learning without a difference, the end of the time with and without working sensors, a rest that is cut short, also by loss of supply, too much current, the trip times of the overload protection, a jammed motor, one and both relays welded, and the STOP loop.
- Not checked: anything with mains voltage, insulation, heat, surges, radio noise, real motors, the life of the relays, the smallest vibration and current it can tell, the sensor drivers on real hardware, electrical noise near a motor or inverter, the buzzer and relay, USB. Wi-Fi is not used.

## Files

| File | Content |
|---|---|
| `motor-gerber.zip` | Gerber and drill files, exported by KiCad |
| `bom.csv`, `placement.csv` | Parts with order numbers, and positions with KiCad angles |
| `motor.kicad_pcb`, `.kicad_pro`, `.kicad_dru` | KiCad board and its rules for mains |
| `motor.step`, `*.png` | 3D model and pictures. The 3D model lacks the three keys, K2, K3 and U5, for which KiCad has no model |
| `*.wrl` | Simple bodies of K2, K3 and U5 for the pictures |
| `motor-firmware.bin` | Firmware image for address 0 |
| `firmware/`, `test/` | Firmware and its test |

- There is no `project.json` here on purpose. The `eda` tool draws the inner planes over the whole board, also below the mains parts, so Gerber files made from its project would be dangerous. Use the files of this folder only. `../board-kicad.cjs` ends the planes at the low voltage side.
- The pictures show F2 as a resistor, for lack of a better model.
- The breaker, the buttons and the rotation sensor are not in `bom.csv`.
- Check part angles in the preview of the assembly house before ordering.
