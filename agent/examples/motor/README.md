# Motor run monitor

An 88 x 62 mm, four layer ESP32-S3 board that tells whether a motor has been running all the time. It counts every stop, keeps the count without power, and gives an alarm by lamp, sound and relay contact.

**Checked on the computer only. No board has been made, and the firmware has never run on an ESP32 or beside a motor.** See [Checks](#checks).

**No mains voltage may come onto this board**, neither at the terminals nor at the relay. It is not a safety device: do not use it to protect people.

## How it senses

Use one or more of the three. All channels that were learned have to say "runs", so a broken belt is a stop although the motor still draws current.

| Channel | Connection | Good for |
|---|---|---|
| Vibration | U3 on the board. Screw the board to the motor or its frame with the hole next to U3, on insulating spacers | Any motor that shakes noticeably |
| Current | J3: clip-on current transformer with current output, 100 A : 50 mA (SCT-013-000), up to about 15 A | AC motors. Clip it around **one** insulated conductor, never around the whole cable |
| Rotation | J2: 5 V, SIG, GND for a Hall switch or NPN proximity sensor with open collector | Slow shafts, belts, fans, DC motors |

- A current transformer does not see DC. Use vibration or rotation for DC motors.
- Do not use transformers with a voltage output (SCT-013-030 and similar).
- A proximity sensor for 12 to 24 V needs its own supply. Connect its GND and its NPN output here. PNP outputs do not fit.
- The mounting holes are connected to GND.

## Use

1. Power the board by USB-C, 5 V. Green and red blink in turn: nothing is learned yet.
2. **Learn.** The motor stands. Hold SET for 3 s. Red flickers for 6 s, then green blinks slowly.
3. Start the motor, let it reach its speed, and press SET. Green flickers for 11 s, then stays on.
4. Test it: switch the motor off and see the alarm.

| Lamp | Meaning |
|---|---|
| Green | Motor runs |
| Green, red blinks | Motor runs, **but it has stopped since somebody last looked** |
| Red | Motor stands. The buzzer sounds until SET is pressed |
| Red flickers | The vibration sensor does not answer |

- A stop counts after 3 s. `time 10` changes it to 10 s. The motor counts as running again after 1 s. A rotation sensor needs more time at low speed: a stop shows when a pulse is later than twice the learned gap.
- Press SET to acknowledge. The count stays.
- Relay J4: RUN to COM is closed while the motor runs. STOP to COM is closed at a stop, without power, and before learning. 30 V and 1 A at most.
- Learn again after moving the board or changing the load. Vibration from a machine nearby can look like a running motor: use current or rotation there.
- No stop is recorded while the board itself has no power. If the motor stands when power returns, that counts as a stop.

## USB serial port

Any terminal program, any speed. Commands end with Enter:

| Command | Use |
|---|---|
| `status`, `log` | One line with state, stops, times and values. `log` repeats it every second |
| `learn`, `next`, `cancel` | Learning as with the key |
| `ack`, `clear` | Acknowledge. Set the count and times to zero |
| `time 3` | Seconds until a stop counts, 0.5 to 600 |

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
- KiCad 10.0.9: no errors and no unconnected items in `kicad-drc.json`. Its 60 warnings are 56 missing library paths and 4 silkscreen lines of the module and the USB receptacle at the board edge.
- Pins of the LIS2DW12, the relay and the buzzer were compared with the data sheets of their makers.
- Firmware: compiles with ESP-IDF 5.5.3. `ctest -R agent-motor` runs its decision code with made up motors: short and long stops, stops at power on, a broken belt, a failed sensor, and learning without a difference.
- Not checked: real motors, the smallest vibration and current it can tell, the sensor drivers on real hardware, electrical noise near a motor or inverter, the buzzer and relay, USB. Wi-Fi is not used.

## Files

| File | Content |
|---|---|
| `motor-gerber.zip` | Gerber and drill files, exported by KiCad |
| `bom.csv`, `placement.csv` | Parts with order numbers, and positions with KiCad angles |
| `motor.kicad_pcb`, `motor.kicad_pro` | KiCad board |
| `project.json` | Project of the `eda` tool, made by `../build-board.cjs ../motor-design.cjs` |
| `motor.step`, `*.png` | 3D model and pictures, without the two keys, for which KiCad has no model |
| `motor-firmware.bin` | Firmware image for address 0 |
| `firmware/`, `test/` | Firmware and its test |

- The current transformer and the rotation sensor are not in `bom.csv`.
- Check part angles in the preview of the assembly house before ordering.
