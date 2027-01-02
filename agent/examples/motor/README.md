# Motor run monitor

An 88 x 62 mm, four layer ESP32-S3 board that tells whether a motor has been running all the time. It counts every stop, keeps the count without power, gives an alarm by lamp, sound and relay contact, and switches the motor off when its time is up.

**Checked on the computer only. No board has been made, and the firmware has never run on an ESP32 or beside a motor.** See [Checks](#checks).

**No mains voltage may come onto this board**, neither at the terminals nor at the relay. It is not a safety device and no emergency stop: do not use it to protect people.

## Motor power

The board switches the coil of a contactor, and the contactor switches the motor:

```
24 V DC + ---- J5 ---- J5 ---- A1 contactor coil A2 ---- 24 V DC -
mains ---- breaker ---- contactor ---- overload relay ---- AC motor
```

- Use a contactor with a 24 V DC coil of at most 1 A, and with a motor rating (AC-3) for the voltage and current of the motor. Its coil needs a diode or another suppressor.
- The overload relay protects the motor from too much current. This board does not. Put the normally closed contact of the overload relay in the coil circuit.
- **The mains side has to be wired by an electrician**, in an enclosure, apart from this board. The frame of the motor has to be earthed.
- Single phase motors need both wires switched: live and neutral at 110 V, and both lives where 220 V comes from two lives. Three phase motors need all three phases switched.
- A three pole overload relay on a single phase motor needs the current through all three poles in series, or it may trip as for a lost phase. Set it to the current on the name plate.
- Above 15 A, change R10 to 47 ohm for up to about 33 A, and learn again. The current shown is then 0.47 of the real one.

How it works:

- **START switches on, START again switches off.** POWER shows that the contactor gets its supply.
- **The motor goes off after 30 minutes.** Change it with `limit <minutes>` at the USB port, 0.1 to 1440. The time counts from START, whatever the sensors say, and also before learning.
- A motor that was learned and stands although it has power goes off too: after 3 s, or after 10 s from START. `cut off` changes this to an alarm only.
- The motor never starts alone. After a loss of supply, somebody has to press START.
- If the motor still runs 30 s after it was switched off, the alarm sounds and cannot be muted: the contacts may have welded. Switch off at the breaker.
- `contactor off` makes the board a monitor only, for a motor that is switched elsewhere.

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

1. Power the board by USB-C, 5 V and at least 0.5 A. Green and red blink in turn: nothing is learned yet.
2. Set the time: `limit 30`.
3. **Learn.** The motor is off and stands. Hold SET for 3 s. Red flickers for 6 s, then green blinks slowly.
4. Press START, let the motor reach its speed, and press SET. Green flickers for 11 s, then stays on.
5. Test it: set `limit 1`, press START and see that the motor goes off after one minute. Open the breaker while the motor runs and see the alarm.

| Lamp | Meaning |
|---|---|
| Green | Motor runs |
| Green, red blinks | Motor runs, **but it has stopped since somebody last looked** |
| Red | Motor stands or was switched off by the board. SET or START clears it. At a stop the buzzer sounds until then, at the end of the time for 3 s |
| Red blinks | Motor is off, and it has stopped by itself since somebody last looked |
| Red flickers | The vibration sensor does not answer, or the motor runs without power |

- A stop counts after 3 s. `time 10` changes it to 10 s. The motor counts as running again after 1 s. A rotation sensor needs more time at low speed: a stop shows when a pulse is later than twice the learned gap.
- Press SET to acknowledge. The count stays.
- Relay J4: RUN to COM is closed while the motor runs. STOP to COM is closed at a stop, without power, and before learning. 30 V and 1 A at most.
- Learn again after moving the board or changing the load. Vibration from a machine nearby can look like a running motor: use current or rotation there.
- No stop is recorded while the board itself has no power.

## USB serial port

Any terminal program, any speed. Commands end with Enter:

| Command | Use |
|---|---|
| `status`, `log` | One line with state, stops, times and values. `log` repeats it every second |
| `learn`, `next`, `cancel` | Learning as with the key |
| `ack`, `clear` | Acknowledge. Set the count and times to zero |
| `time 3` | Seconds until a stop counts, 0.5 to 600 |
| `limit 30` | Minutes until the motor goes off, 0.1 to 1440. 0 for no limit |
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
- KiCad 10.0.9: no errors and no unconnected items in `kicad-drc.json`. Its 71 warnings are 67 missing library paths and 4 silkscreen lines of the module and the USB receptacle at the board edge.
- Pins of the LIS2DW12, the relay and the buzzer were compared with the data sheets of their makers.
- Firmware: compiles with ESP-IDF 5.5.3. `ctest -R agent-motor` runs its decision code with made up motors: short and long stops, stops at power on, a broken belt, a failed sensor, learning without a difference, the end of the time with and without working sensors, a jammed motor, and a welded contactor.
- Not checked: real motors and contactors, the smallest vibration and current it can tell, the sensor drivers on real hardware, electrical noise near a motor or inverter, the buzzer and relay, USB. Wi-Fi is not used.

## Files

| File | Content |
|---|---|
| `motor-gerber.zip` | Gerber and drill files, exported by KiCad |
| `bom.csv`, `placement.csv` | Parts with order numbers, and positions with KiCad angles |
| `motor.kicad_pcb`, `motor.kicad_pro` | KiCad board |
| `project.json` | Project of the `eda` tool, made by `../build-board.cjs ../motor-design.cjs` |
| `motor.step`, `*.png` | 3D model and pictures, without the three keys, for which KiCad has no model |
| `motor-firmware.bin` | Firmware image for address 0 |
| `firmware/`, `test/` | Firmware and its test |

- The contactor, its 24 V supply, the current transformer and the rotation sensor are not in `bom.csv`.
- Check part angles in the preview of the assembly house before ordering.
