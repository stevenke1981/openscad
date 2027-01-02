// ESP32-S3 motor starter for a single phase motor of 220 V and up to 10 A. Used by build-board.cjs.
//
// K2 and K3 switch both wires of the motor, each with its own output of the controller. U5 measures the current
// for the overload protection and finds welded contacts. The loop of the STOP button carries the supply of both
// coils, so it works without the firmware. Vibration and rotation sensors tell whether the motor turns.
// K1 is held while the motor runs, so a stop, a fault and a loss of supply all release it.
//
// The board has two zones. Everything left of x = 93.5 is low voltage, and so are the coils of K2 and K3, which
// get their supply along the top edge. U4, U5, K2 and K3 stand in both zones. The inner planes end at `planeArea`,
// which only the KiCad board knows: the agent draws planes over the whole board, so NEVER make Gerber files from
// project.json.
const base = require("./tsop48-design.cjs");
const {library, orders} = base;
const sym = (lib, name, parent) => ({library: lib, name, parent});
const land = (lib, name) => ({library: lib, name});
const pin = (name, type = "passive") => ({name, type});

exports.name = "motor";
exports.library = {
  ...Object.fromEntries(["R", "C", "LED", "USB_C", "ESD", "PTC", "LDO", "ESP32", "KEY", "HOLE"].map(id => [id, library[id]])),
  // KiCad has no symbol of this part. The pins are those of data sheet DS11811, table 1.
  ACCEL: {symbol: sym("Sensor_Motion", "KXTJ3-1057"), land: land("Package_LGA", "LGA-12_2x2mm_P0.5mm"), height: 0.7, name: "LIS2DW12",
    pins: {1: pin("SCL", "input"), 2: pin("~{CS}", "input"), 3: pin("SA0", "input"), 4: pin("SDA", "bidirectional"), 5: pin("NC"),
      6: pin("GND", "power_in"), 7: pin("RES"), 8: pin("GND", "power_in"), 9: pin("VDD", "power_in"), 10: pin("VDD_IO", "power_in"),
      11: pin("INT2", "output"), 12: pin("INT1", "output")}},
  NFET: {symbol: sym("Transistor_FET", "AO3400A", "Q_NMOS_GSD"), land: land("Package_TO_SOT_SMD", "SOT-23"), height: 1.1},
  CLAMP: {symbol: sym("Diode", "BAT54S"), land: land("Package_TO_SOT_SMD", "SOT-23"), height: 1.1},
  DIODE: {symbol: sym("Diode", "1N4148W", "1N4001"), land: land("Diode_SMD", "D_SOD-123"), height: 1.35},
  RELAY: {symbol: sym("Relay", "SANYOU_SRD_Form_C"), land: land("Relay_THT", "Relay_SPDT_SANYOU_SRD_Series_Form_C"), height: 15.8},
  BUZZER: {symbol: sym("Device", "Buzzer"), land: land("Buzzer_Beeper", "Buzzer_12x9.5RM7.6"), height: 9.5},
  POWER: {symbol: sym("Converter_ACDC", "HLK-5M12", "HLK-PM01"), land: land("Converter_ACDC", "Converter_ACDC_Hi-Link_HLK-5Mxx"), height: 18},
  BUCK: {symbol: sym("Converter_DCDC", "R-78E5.0-0.5"), land: land("Converter_DCDC", "Converter_DCDC_RECOM_R-78E-0.5_THT"), height: 10.5, name: "K7805-1000R3"},
  // 4 kV between coil and contacts, UL motor rating 2 HP at 250 V. Pins as in the data sheet of the type without pin 6.
  RELAY_AC: {symbol: sym("Relay", "G2RL-1A-E", "Relay_SPST-NO"), land: land("Relay_THT", "Relay_SPST_RAYEX-L90AS"), height: 20.2, name: "HF105F-1"},
  CURRENT: {symbol: sym("Sensor_Current", "ACS758xCB-050B-PFF", "ACS756xCB-050B-PFF"), land: land("Sensor_Current", "Allegro_CB_PFF"), height: 8},
  // Body 21.5 x 5.5 mm with wires.
  FUSE: {symbol: sym("Device", "Fuse"), land: land("Resistor_THT", "R_Axial_DIN0617_L17.0mm_D6.0mm_P30.48mm_Horizontal"), height: 8},
  MOV: {symbol: sym("Device", "Varistor"), land: land("Varistor", "RV_Disc_D12mm_W4.5mm_P7.5mm"), height: 16},
  SCHOTTKY: {symbol: sym("Diode", "SS34", "SB120"), land: land("Diode_SMD", "D_SMA"), height: 2.3},
  BULK: {symbol: sym("Device", "C_Polarized"), land: land("Capacitor_SMD", "CP_Elec_6.3x5.4"), height: 5.6},
  TERM2: {symbol: sym("Connector", "Screw_Terminal_01x02"),
    land: land("TerminalBlock_Phoenix", "TerminalBlock_Phoenix_PT-1,5-2-5.0-H_1x02_P5.00mm_Horizontal"), height: 10},
  TERM3: {symbol: sym("Connector", "Screw_Terminal_01x03"),
    land: land("TerminalBlock_Phoenix", "TerminalBlock_Phoenix_PT-1,5-3-5.0-H_1x03_P5.00mm_Horizontal"), height: 10},
};

const G = "0", V = "V33";
const two = lib => (ref, value, x, y, rotation, a, b, use) => ({ref, lib, value, x, y, rotation, nets: {1: a, 2: b}, use});
const r = two("R"), c = two("C"), led = two("LED"), d = two("DIODE");

// Module pin to GPIO and net. Strapping pins other than the BOOT key stay free.
const signals = {12: [8, "LOOP"], 31: [38, "POWERB"], 17: [9, "CT"], 18: [10, "PULSE"], 19: [11, "SDA"], 20: [12, "SCL"], 21: [13, "POWERA"], 22: [14, "RELAY"], 23: [21, "BUZZ"],
  24: [47, "LEDR"], 25: [48, "LEDS"], 27: [0, "BOOT"],
  38: [2, "LEDP"], 39: [1, "START"]};
exports.gpio = Object.fromEntries(Object.values(signals));
const moduleNets = {1: G, 2: V, 3: "EN", 40: G, 41: G, 13: "DM", 14: "DP"};
for (const [number, [, net]] of Object.entries(signals)) moduleNets[number] = net;
const open = Array.from({length: 41}, (_, i) => String(i + 1)).filter(number => !moduleNets[number]);

// Supply, USB, module and keys are placed as on the TSOP48 board.
const same = ["J1", "R1", "R2", "D1", "F1", "C1", "U2", "C2", "C3", "C4", "C5", "R3", "C6", "SW1", "LED1", "R4", "SW2", "R5", "H1", "H2", "H3", "H4"];
const module_ = base.parts.find(p => p.ref === "U1");
const supplyOut = "V5";
exports.parts = [
  {...module_, value: "ESP32-S3-WROOM-1-N8", use: "Controller, USB, Wi-Fi", nets: moduleNets, open},
  ...base.parts.filter(p => same.includes(p.ref)).map(p => p.ref === "SW2" ? {...p, value: "SET", use: "Learn, acknowledge. Firmware download at reset"} :
    p.ref === "F1" ? {...p, nets: Object.fromEntries(Object.entries(p.nets).map(([pin, net]) => [pin, net === "V5" ? "VUSB" : net]))} : p),
  // The supply comes from the mains or from USB, never from one into the other.
  {ref: "D8", lib: "SCHOTTKY", value: "SS34", x: 10.9, y: 57.3, rotation: 90, use: "USB supply", nets: {1: "V5", 2: "VUSB"}},

  // Vibration. Close to a mounting hole, where the board follows the motor best.
  {ref: "U3", lib: "ACCEL", value: "LIS2DW12", x: 9, y: 14, rotation: 0, use: "Vibration sensor, I2C address 0x18",
    nets: {1: "SCL", 2: V, 3: G, 4: "SDA", 6: G, 7: G, 8: G, 9: V, 10: V}, open: ["5", "11", "12"]},
  c("C7", 1e-7, 9, 17, 0, G, V, "U3 decoupling"),
  c("C8", 1e-5, 9, 18.8, 0, G, V, "U3 supply"),
  r("R6", 4700, 9, 22, 0, "SCL", V, "I2C pull-up"),
  r("R7", 4700, 9, 23.8, 0, "SDA", V, "I2C pull-up"),

  // Rotation. Open collector. The series resistor and the clamp also survive 24 V by mistake.
  {ref: "J2", lib: "TERM3", value: "ROTATION", x: 14, y: 6.3, rotation: 0, use: "Hall or NPN proximity sensor", nets: {1: supplyOut, 2: "SENSE", 3: G}},
  r("R8", 4700, 18, 13.5, 90, "SENSE", V, "Pull-up for open collector sensors"),
  r("R9", 10000, 20.5, 13.5, 90, "SENSE", "PULSE", "Limits the current of a 24 V signal"),
  {ref: "D2", lib: "CLAMP", value: "BAT54S", x: 21, y: 18.5, rotation: 0, use: "Input clamp", nets: {1: G, 2: V, 3: "PULSE"}},
  c("C9", 1e-8, 24.2, 13.5, 90, G, "PULSE", "Pulse filter, 0.1 ms"),

  // STOP button, normally closed, in the supply of both motor relays. A wire instead when there is no button.
  {ref: "J3", lib: "TERM2", value: "STOP", x: 32.6, y: 6.3, rotation: 0, use: "STOP button, normally closed", nets: {1: "V12", 2: "COILV"}},
  r("R10", 10000, 31, 13.5, 90, "COILV", "LOOPA", "12 V to 3 V"),
  r("R11", 5100, 33.5, 13.5, 90, "LOOPA", "LOOP", "12 V to 3 V"),
  r("R12", 5100, 36, 13.5, 90, G, "LOOP", "12 V to 3 V"),
  c("C10", 1e-7, 38.5, 13.5, 90, G, "LOOP", "Filter"),
  {ref: "J7", lib: "TERM2", value: "START", x: 44.3, y: 6.3, rotation: 0, use: "START button, normally open", nets: {1: "STARTX", 2: G}},
  r("R24", 1000, 44, 13.5, 90, "STARTX", "START", "Protects the input"),
  // Motor current, filtered beside the controller.
  r("R13", 1000, 31, 18.5, 90, "CTIN", "CT", "ADC series"),
  c("C11", 1e-7, 34, 18.5, 90, G, "CT", "ADC filter, 1.6 kHz"),

  // Relay. Rest position: COM to NC.
  {ref: "J4", lib: "TERM3", value: "ALARM CONTACT", x: 56, y: 6.3, rotation: 0, use: "Relay contact, 30 V at most", nets: {1: "NO", 2: "COM", 3: "NC"}},
  {ref: "K1", lib: "RELAY", value: "SRD-05VDC-SL-C", x: 74, y: 21.5, rotation: 180, use: "Held while the motor runs",
    nets: {1: "COM", 2: "V5", 3: "NO", 4: "NC", 5: "COIL"}},
  d("D4", "1N4148W", 79, 22.6, 90, "V5", "COIL", "Coil discharge"),
  {ref: "Q1", lib: "NFET", value: "AO3400A", x: 80, y: 27.3, rotation: 90, use: "Relay driver", nets: {1: "RGATE", 2: G, 3: "COIL"}},
  r("R14", 100, 84.5, 30.2, 90, "RGATE", "RELAY", "Gate series"),
  r("R15", 10000, 84.5, 25.8, 90, G, "RGATE", "Relay off while the controller starts"),

  // Mains side: L - U5 - K2 - motor - K3 - N, and U4 behind F2.
  {ref: "J6", lib: "TERM3", value: "MAINS", x: 133, y: 6.3, rotation: 0, use: "Mains. The middle stays empty", nets: {1: "ACL", 3: "ACN"}, open: ["2"]},
  {ref: "J5", lib: "TERM3", value: "MOTOR", x: 156, y: 6.3, rotation: 0, use: "Motor, 10 A at most. The middle stays empty", nets: {1: "MOT1", 3: "MOT2"}, open: ["2"]},
  {ref: "F2", lib: "FUSE", value: "T1A 250V", x: 132.5, y: 21.5, rotation: 0, use: "Fuse of the board, ceramic. Not for the motor", nets: {1: "ACL", 2: "ACF"}},
  {ref: "RV1", lib: "MOV", value: "10D561K", x: 138.7, y: 16.3, rotation: 0, use: "Mains surge", nets: {1: "ACF", 2: "ACN"}},
  {ref: "RV2", lib: "MOV", value: "10D561K", x: 158, y: 15.5, rotation: 0, use: "Surge of the motor", nets: {1: "MOT1", 2: "MOT2"}},
  {ref: "U4", lib: "POWER", value: "HLK-5M12", x: 125.4, y: 10.3, rotation: 180, use: "Isolated supply, 12 V 0.45 A", nets: {1: "ACN", 2: "ACF", 3: G, 4: "V12"}},
  {ref: "U5", lib: "CURRENT", value: "ACS758LCB-050B", x: 90, y: 38.4, rotation: 270, use: "Motor current, isolated, 26.4 mV for each ampere",
    nets: {1: V, 2: G, 3: "CTIN", 4: "ACL", 5: "ACS"}},
  c("C17", 1e-7, 88, 38.5, 90, G, V, "U5 decoupling"),
  {ref: "C13", lib: "BULK", value: "100uF 16V", x: 82.2, y: 35.6, rotation: 180, use: "Output of U4", nets: {1: "V12", 2: G}},
  {ref: "U6", lib: "BUCK", value: "K7805-1000R3", x: 85.4, y: 11.25, rotation: 90, use: "12 V to 5 V", nets: {1: "V12", 2: G, 3: "V5A"}},
  c("C14", 1e-7, 76.2, 7.9, 0, "V12", G, "Input of U6"),
  c("C15", 1e-5, 76.2, 6, 0, "V5A", G, "Output of U6"),
  c("C16", 1e-5, 76.2, 4.1, 0, "V5A", G, "Output of U6"),
  {ref: "D7", lib: "SCHOTTKY", value: "SS34", x: 82.4, y: 41.3, rotation: 0, use: "Mains supply", nets: {1: "V5", 2: "V5A"}},
  ...[["K2", 129.5, "ACS", "MOT1"], ["K3", 157.6, "ACN", "MOT2"]].map(([ref, x, from, to], i) =>
    ({ref, lib: "RELAY_AC", value: "HF105F-1/012DT-1HSTF", x, y: 57.5, rotation: 270, use: "Motor, one wire each. Open at rest, also without supply",
      nets: {A1: "COILV", A2: "PCOIL" + "AB"[i], 14: from, 13: to}})),
  ...[["A", 49, 3], ["B", 53, 4]].flatMap(([id, y, q]) => [
    {ref: "Q" + q, lib: "NFET", value: "AO3400A", x: 89.6, y, rotation: 0, use: "Relay driver", nets: {1: "PGATE" + id, 2: G, 3: "PCOIL" + id}},
    d(q === 3 ? "D6" : "D9", "1N4148W", 95.5, y, 0, "COILV", "PCOIL" + id, "Coil discharge"),
    r(q === 3 ? "R20" : "R25", 100, 84.6, y + 0.5, 0, "POWER" + id, "PGATE" + id, "Gate series"),
    r(q === 3 ? "R21" : "R26", 10000, 84.6, y - 1.3, 0, "PGATE" + id, G, "Motor off while the controller starts")]),
  {...base.parts.find(p => p.ref === "SW2"), ref: "SW3", value: "START", x: 68.3, use: "Motor on and off",
    nets: Object.fromEntries(Object.entries(base.parts.find(p => p.ref === "SW2").nets).map(([k, v]) => [k, v === "BOOT" ? "START" : v]))},
  r("R22", 10000, 64, 50.6, 0, "START", V, "START pull-up"),
  c("C12", 1e-7, 64, 48.6, 0, "START", G, "Keeps noise away from START"),
  led("LED4", "yellow-green", 78, 45.1, 0, G, "LED4A", "Motor power is on"),
  r("R23", 1000, 74.4, 45.1, 0, "LEDP", "LED4A", "LED4 current"),

  // At the corners of the mains zone. Plastic screws and spacers only.
  ...[["H5", 4], ["H6", 58]].map(([ref, y]) => ({ref, lib: "HOLE", value: "M3 plastic", x: 181.5, y, rotation: 0, use: "Mounting hole", nets: {}, open: ["1"], bom: false})),

  {ref: "BZ1", lib: "BUZZER", value: "TMB12A05", x: 67, y: 37.7, rotation: 0, use: "Alarm sound", nets: {1: "V5", 2: "BZ"}},
  d("D5", "1N4148W", 60.5, 38.5, 90, "V5", "BZ", "Buzzer discharge"),
  {ref: "Q2", lib: "NFET", value: "AO3400A", x: 56.5, y: 36.5, rotation: 180, use: "Buzzer driver", nets: {1: "BGATE", 2: G, 3: "BZ"}},
  r("R16", 100, 52, 36.5, 0, "BUZZ", "BGATE", "Gate series"),
  r("R17", 10000, 52, 34.5, 0, G, "BGATE", "Buzzer off while the controller starts"),

  led("LED2", "green", 78, 52, 0, G, "LED2A", "Motor runs"),
  r("R18", 1000, 74.4, 52, 0, "LEDR", "LED2A", "LED2 current"),
  led("LED3", "red", 78, 48.5, 0, G, "LED3A", "Motor stands or has stopped before"),
  r("R19", 1000, 74.4, 48.5, 0, "LEDS", "LED3A", "LED3 current"),
];
for (const p of exports.parts) if (p.ref === "LED2") p.value = "yellow-green";

exports.board = {...base.board, width: 185.5};
exports.classes = [{id: "power", nets: ["VBUS", "VUSB", "V5", "V5A", "V12", "COILV"], minWidth: 0.3}, {id: "contact", nets: ["NO", "NC", "COM"], minWidth: 1}, {id: "mains", nets: ["ACL", "ACS", "ACF", "ACN", "MOT1", "MOT2"], minWidth: 1.5}];
// Mains by hand: at least 3 mm between its own nets, and far from the rest. Motor current on both outer layers
// where no other net crosses.
const wire = (id, net, layers, width, points) => layers.map(layer => ({id: `${id}_${layer}`, net, layer, width, points}));
exports.traces = [...base.traces,
  ...wire("ac_l_in", "ACL", [1], 2.5, [[133, 6.3], [132.2, 10.5]]),
  ...wire("ac_l", "ACL", [1], 4.4, [[131.9, 11.5], [131.9, 23]]),
  ...wire("ac_l_up", "ACL", [1, 4], 4.4, [[131.9, 23], [131.9, 27.3], [128, 31.2], [111.4, 31.2]]),
  ...wire("ac_s", "ACS", [1, 4], 4.4, [[111.4, 41.2], [120.6, 39.76]]),
  ...wire("ac_m1", "MOT1", [1], 4, [[138.4, 42.3], [138.4, 36], [156.5, 27], [156.5, 11.5]]),
  ...wire("ac_m1_down", "MOT1", [4], 4, [[156.5, 15.5], [156.5, 11.5]]),
  ...wire("ac_m1_mov", "MOT1", [1, 4], 2.5, [[156.5, 15.5], [158, 15.5]]),
  ...wire("ac_m1_out", "MOT1", [1, 4], 2.5, [[156.5, 11.5], [156, 6.3]]),
  ...wire("ac_m2", "MOT2", [1, 4], 3.6, [[166.5, 42.3], [169, 38], [169, 12]]),
  ...wire("ac_m2_mov", "MOT2", [1, 4], 2.5, [[169, 13.7], [165.5, 13.7]]),
  ...wire("ac_m2_out", "MOT2", [1, 4], 2.5, [[169, 12], [166, 6.3]]),
  ...wire("ac_n_in", "ACN", [1, 4], 2.5, [[143, 6.3], [144.9, 11.5]]),
  ...wire("ac_n_low", "ACN", [1], 4, [[144.9, 11.5], [144.9, 14]]),
  ...wire("ac_n", "ACN", [4], 4, [[144.9, 11.5], [144.9, 30], [148.7, 39.76]]),
  ...wire("ac_n_supply", "ACN", [4], 1.5, [[144.9, 11.35], [126.4, 11.35], [125.4, 10.3]]),
  ...wire("ac_f", "ACF", [4], 1.5, [[163, 21.5], [152.2, 21.5], [150.7, 20]]),
  ...wire("ac_f_over", "ACF", [1], 1.5, [[150.7, 20], [141.2, 20], [138.7, 17.5], [138.7, 16.3]]),
  ...wire("ac_f_supply", "ACF", [4], 1.5, [[138.7, 16.3], [125.4, 16.3]]),
  // Coils, along the top edge: at least 8 mm from mains.
  ...wire("coil_v", "COILV", [1], 0.5, [[93.85, 49], [93.85, 59], [162.7, 59], [162.7, 54.96]]),
  ...wire("coil_v_a", "COILV", [1], 0.5, [[134.6, 59], [134.6, 54.96]]),
  ...wire("coil_a", "PCOILA", [4], 0.5, [[100, 49], [100, 54.2], [102.3, 56.5], [122.9, 56.5], [124.4, 54.96]]),
  ...wire("coil_a_out", "PCOILA", [1], 0.5, [[97.15, 49], [100, 49]]),
  ...wire("coil_b_out", "PCOILB", [1], 0.5, [[97.15, 53], [98.5, 53]]),
  ...wire("coil_b", "PCOILB", [4], 0.5, [[98.5, 53], [98.5, 57], [100.5, 59], [148.5, 59], [152.5, 54.96]]),
];
exports.planeArea = [0.3, 0.3, 93.5, 61.7];
exports.vias = [...base.vias, {id: "ac_f", net: "ACF", x: 150.7, y: 20, diameter: 1.4, drill: 0.7},
  {id: "coil_a", net: "PCOILA", x: 100, y: 49, diameter: 0.6, drill: 0.3}, {id: "coil_b", net: "PCOILB", x: 98.5, y: 53, diameter: 0.6, drill: 0.3}];
exports.planeNets = base.planeNets;
exports.routes = [["V12", 0.5], ["VBUS", 0.4], ["DP", 0.2], ["DM", 0.2], ["COM", 1.2], ["NO", 1.2], ["NC", 1.2], ["VUSB", 0.5], ["V5A", 0.5], ["V5", 0.5], ["COILV", 0.5], ["COIL", 0.3], ["PCOILA", 0.3], ["PCOILB", 0.3], ["BZ", 0.3]];

const item = (maker, mpn, lcsc) => ({maker, mpn, lcsc});
exports.orders = {...orders, LED3: orders.LED4, LED4: orders.LED,
  ESP32: item("Espressif", "ESP32-S3-WROOM-1-N8", "C2913198"),
  ACCEL: item("STMicroelectronics", "LIS2DW12TR", "C189624"),
  NFET: item("Alpha & Omega", "AO3400A", "C20917"),
  CLAMP: item("Nexperia", "BAT54S,215", "C47546"),
  DIODE: item("Semtech", "1N4148W", "C81598"),
  RELAY: item("Songle", "SRD-05VDC-SL-C", "C35449"),
  BUZZER: item("Huaneng", "TMB12A05", "C96093"),
  POWER: item("Hi-Link", "HLK-5M12", "C209908"),
  RELAY_AC: item("Hongfa", "HF105F-1/012DT-1HSTF", "C5312114"),
  BUCK: item("YLPTEC", "K7805-1000R3", "C2992391"),
  CURRENT: item("Allegro", "ACS758LCB-050B-PFF-T", "C73426"),
  FUSE: item("Littelfuse", "0215001.MXEP", "C178837"),
  MOV: item("Hongzhi", "10D561K", "C113236"),
  SCHOTTKY: item("MDD", "SS34", "C8678"),
  BULK: item("KNSCHA", "RVT100UF16V67RV0016", "C2887276"),
  TERM2: item("Cixi Kefa", "KF301-5.0-2P", "C474881"),
  TERM3: item("Cixi Kefa", "KF301-5.0-3P", "C474882"),
  4700: require("./ch341a-design.cjs").orders[4700],
  1e-8: item("FH", "0603B103K500NT", "C57112"),
};
exports.order = p => exports.orders[p.ref] ?? exports.orders[p.lib] ?? exports.orders[p.value];
exports.models = base.models;
// Bodies for the pictures, where KiCad has no model: x1, y1, x2, y2 in the frame of the footprint, bottom, top, color.
exports.boxes = {
  RELAY_AC: [[-3.9, -10.6, 9.8, 8.8, 0.3, 20, "0.9 0.9 0.88"], [9.8, -13.1, 27.7, 14.1, 0.3, 20, "0.9 0.9 0.88"]],
  CURRENT: [[-5.2, -18.1, 9, -4.1, 0.5, 7.5, "0.1 0.1 0.1"], [-7.6, -24, 1.4, -18.1, 0.3, 1.8, "0.8 0.8 0.8"], [2.4, -24, 11.4, -18.1, 0.3, 1.8, "0.8 0.8 0.8"]],
};
exports.show = base.show;
exports.kicadRules = base.kicadRules;
const isMains = item => ["ACL", "ACS", "ACF", "ACN", "MOT1", "MOT2"].map(net => `${item}.NetName == '${net}'`).join(" || ");
// ACL and ACS are the two ends of the 0.1 mOhm inside U5.
exports.kicadDru = `(version 1)
(rule "mains to everything else" (condition "(${isMains("A")}) && !(${isMains("B")})") (constraint clearance (min 8mm)))
(rule "empty terminal between mains" (condition "(${isMains("A")}) && (B.NetName == 'unconnected-(J5-Pad2)' || B.NetName == 'unconnected-(J6-Pad2)')") (constraint clearance (min 2.3mm)))
(rule "between mains nets" (condition "(${isMains("A")}) && (${isMains("B")}) && A.NetName != B.NetName") (constraint clearance (min 3mm)))
(rule "ends of the current sensor" (condition "(A.NetName == 'ACL' && B.NetName == 'ACS') || (A.NetName == 'ACS' && B.NetName == 'ACL')") (constraint clearance (min 0.9mm)))
`;
exports.lines = [[100.5, 50, 119.5, 50], [141.3, 50, 147.6, 50], [169.4, 50, 177, 50], [177, 50, 177, 0.8]];
exports.labels = [
  ["MOTOR STARTER", 33, 33, 1.6], ["DANGER", 171.8, 26, 1.3], ["L", 133, 12, 1], ["N", 141.4, 12, 1], ["MAINS", 137.2, 12, 0.9], ["MOTOR 10A", 161, 11.6, 0.8],
  ["T1A 250V CERAMIC", 148, 25.6, 0.8],
  ["RESET", 25, 44.3, 0.8], ["SET", 59.5, 54, 0.8], ["START/OFF", 68.3, 54, 0.8], ["POWER", 82.6, 45.1, 0.8], ["RUN", 81.2, 52, 0.7], ["STOP", 81.5, 48.5, 0.7],
  ["5V", 14, 11.6, 0.8], ["SIG", 19, 11.1, 0.7], ["GND", 24.6, 11.1, 0.8], ["STOP", 35.5, 11.2, 0.9], ["START", 48, 11.2, 0.9],
  ["RUN", 56, 11.6, 0.8], ["COM", 61, 11.6, 0.8], ["STOP", 66, 11.6, 0.8],
];
exports.refs = {C5: null, R3: [27.2, 55.3], C6: [27.2, 54.1], U3: [5.9, 15.2], C7: [5.9, 17], C8: [5.9, 18.8], R6: [5.9, 22], R7: [5.9, 23.8],
  R8: [17.7, 16.2], R9: [20.6, 16.2], C9: [24.2, 16.2], R17: [52, 33], C12: [64, 47.2], J2: [10, 9.6], D5: null, Q3: null, F1: [14.7, 51.6],
  J3: [28.2, 9.6], J7: [51.6, 11.2], J4: [70.4, 9.6], J6: [147.9, 6.3], J5: [171, 6.3], C14: [72.9, 7.9], C15: [72.9, 6], C16: [72.9, 4.1], C13: [77.3, 31.2],
  U4: [107, 13], F2: [136.4, 23.8], RV1: [151, 14.4], RV2: [171.6, 14.4], R20: null, R21: null, R25: null, R26: null,
  R10: [30.8, 16.2], R11: [33.4, 16.2], R12: [36, 16.2], C10: [38.7, 16.2], R24: [44.3, 16.2]};
