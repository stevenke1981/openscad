// ESP32-S3 monitor that tells whether a motor has been running all the time.
// Used by build-board.cjs.
//
// Three ways to sense: vibration with the accelerometer on the board, motor current with a clip-on current
// transformer, and rotation with a Hall or proximity sensor. No mains voltage comes onto the board.
// The relay is held while the motor runs, so a stop, a fault and a loss of supply all release it.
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
  TERM2: {symbol: sym("Connector", "Screw_Terminal_01x02"),
    land: land("TerminalBlock_Phoenix", "TerminalBlock_Phoenix_PT-1,5-2-5.0-H_1x02_P5.00mm_Horizontal"), height: 10},
  TERM3: {symbol: sym("Connector", "Screw_Terminal_01x03"),
    land: land("TerminalBlock_Phoenix", "TerminalBlock_Phoenix_PT-1,5-3-5.0-H_1x03_P5.00mm_Horizontal"), height: 10},
};

const G = "0", V = "V33";
const two = lib => (ref, value, x, y, rotation, a, b, use) => ({ref, lib, value, x, y, rotation, nets: {1: a, 2: b}, use});
const r = two("R"), c = two("C"), led = two("LED"), d = two("DIODE");

// Module pin to GPIO and net. Strapping pins other than the BOOT key stay free.
const signals = {17: [9, "CT"], 18: [10, "PULSE"], 19: [11, "SDA"], 20: [12, "SCL"], 21: [13, "POWER"], 22: [14, "RELAY"], 23: [21, "BUZZ"],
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
  ...base.parts.filter(p => same.includes(p.ref)).map(p => p.ref === "SW2" ? {...p, value: "SET", use: "Learn, acknowledge. Firmware download at reset"} : p),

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

  // Current transformer with a current output, 2000:1. The bias keeps the signal inside the ADC range.
  {ref: "J3", lib: "TERM2", value: "CT", x: 33, y: 6.3, rotation: 0, use: "Current transformer SCT-013-000", nets: {1: "CTIN", 2: "BIAS"}},
  r("R10", 100, 31, 13.5, 90, "CTIN", "BIAS", "Burden, 50 mV for each ampere"),
  r("R11", 10000, 33.5, 13.5, 90, "BIAS", V, "Bias divider"),
  r("R12", 5100, 36, 13.5, 90, "BIAS", G, "Bias divider"),
  c("C10", 1e-5, 38.5, 13.5, 90, "BIAS", G, "Bias filter"),
  r("R13", 1000, 31, 18.5, 90, "CTIN", "CT", "ADC series"),
  {ref: "D3", lib: "CLAMP", value: "BAT54S", x: 35, y: 18.5, rotation: 0, use: "Input clamp", nets: {1: G, 2: V, 3: "CT"}},
  c("C11", 1e-7, 38.5, 18.5, 90, G, "CT", "ADC filter, 1.6 kHz"),

  // Relay. Rest position: COM to NC.
  {ref: "J4", lib: "TERM3", value: "ALARM CONTACT", x: 56, y: 6.3, rotation: 0, use: "Relay contact, 30 V at most", nets: {1: "NO", 2: "COM", 3: "NC"}},
  {ref: "K1", lib: "RELAY", value: "SRD-05VDC-SL-C", x: 74, y: 21.5, rotation: 180, use: "Held while the motor runs",
    nets: {1: "COM", 2: "V5", 3: "NO", 4: "NC", 5: "COIL"}},
  d("D4", "1N4148W", 79, 22, 90, "V5", "COIL", "Coil discharge"),
  {ref: "Q1", lib: "NFET", value: "AO3400A", x: 80, y: 27.3, rotation: 90, use: "Relay driver", nets: {1: "RGATE", 2: G, 3: "COIL"}},
  r("R14", 100, 82.5, 31, 90, "RGATE", "RELAY", "Gate series"),
  r("R15", 10000, 84.5, 25.8, 90, G, "RGATE", "Relay off while the controller starts"),

  // Motor power. This relay switches the coil of a contactor outside. It is open at rest, also without supply.
  {ref: "J5", lib: "TERM2", value: "CONTACTOR", x: 44.5, y: 6.3, rotation: 0, use: "To the 24 V coil circuit of the contactor", nets: {1: "PNO", 2: "PCOM"}},
  {ref: "K2", lib: "RELAY", value: "SRD-05VDC-SL-C", x: 47.5, y: 29.5, rotation: 180, use: "Motor power, by way of a contactor",
    nets: {1: "PCOM", 2: "V5", 3: "PNO", 5: "PCOIL"}, open: ["4"]},
  d("D6", "1N4148W", 52, 25, 90, "V5", "PCOIL", "Coil discharge"),
  {ref: "Q3", lib: "NFET", value: "AO3400A", x: 52.3, y: 30.4, rotation: 90, use: "Relay driver", nets: {1: "PGATE", 2: G, 3: "PCOIL"}},
  r("R20", 100, 51.5, 20.2, 0, "POWER", "PGATE", "Gate series"),
  r("R21", 10000, 51.5, 18.2, 0, G, "PGATE", "Motor off while the controller starts"),
  {...base.parts.find(p => p.ref === "SW2"), ref: "SW3", value: "START", x: 68.3, use: "Motor on and off",
    nets: Object.fromEntries(Object.entries(base.parts.find(p => p.ref === "SW2").nets).map(([k, v]) => [k, v === "BOOT" ? "START" : v]))},
  r("R22", 10000, 64, 50.6, 0, "START", V, "START pull-up"),
  c("C12", 1e-7, 64, 48.6, 0, "START", G, "Keeps noise of the contactor away from START"),
  led("LED4", "yellow-green", 78, 45.1, 0, G, "LED4A", "Motor power is on"),
  r("R23", 1000, 74.4, 45.1, 0, "LEDP", "LED4A", "LED4 current"),

  {ref: "BZ1", lib: "BUZZER", value: "TMB12A05", x: 68.2, y: 37.7, rotation: 0, use: "Alarm sound", nets: {1: "V5", 2: "BZ"}},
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

exports.board = base.board;
exports.classes = [{id: "power", nets: ["VBUS", "V5"], minWidth: 0.3}, {id: "contact", nets: ["NO", "NC", "COM", "PNO", "PCOM"], minWidth: 1}];
exports.traces = base.traces;
exports.vias = base.vias;
exports.planeNets = base.planeNets;
exports.routes = [["VBUS", 0.4], ["DP", 0.2], ["DM", 0.2], ["COM", 1.2], ["NO", 1.2], ["NC", 1.2], ["PCOM", 1.2], ["PNO", 1.2], ["V5", 0.5], ["COIL", 0.3], ["PCOIL", 0.3], ["BZ", 0.3]];

const item = (maker, mpn, lcsc) => ({maker, mpn, lcsc});
exports.orders = {...orders, LED3: orders.LED4, LED4: orders.LED,
  ESP32: item("Espressif", "ESP32-S3-WROOM-1-N8", "C2913198"),
  ACCEL: item("STMicroelectronics", "LIS2DW12TR", "C189624"),
  NFET: item("Alpha & Omega", "AO3400A", "C20917"),
  CLAMP: item("Nexperia", "BAT54S,215", "C47546"),
  DIODE: item("Semtech", "1N4148W", "C81598"),
  RELAY: item("Songle", "SRD-05VDC-SL-C", "C35449"),
  BUZZER: item("Huaneng", "TMB12A05", "C96093"),
  TERM2: item("Cixi Kefa", "KF301-5.0-2P", "C474881"),
  TERM3: item("Cixi Kefa", "KF301-5.0-3P", "C474882"),
  4700: require("./ch341a-design.cjs").orders[4700],
  1e-8: item("FH", "0603B103K500NT", "C57112"),
};
exports.order = p => exports.orders[p.ref] ?? exports.orders[p.lib] ?? exports.orders[p.value];
exports.models = base.models;
exports.show = base.show;
exports.kicadRules = base.kicadRules;
exports.labels = [
  ["MOTOR RUN MONITOR", 15.2, 34, 1.4], ["NO MAINS VOLTAGE ON THIS BOARD", 15.2, 31.5, 0.85],
  ["RESET", 25, 44.3, 0.8], ["SET", 59.5, 54, 0.8], ["START/OFF", 68.3, 54, 0.8], ["POWER", 82.6, 45.1, 0.8], ["COIL 24V", 47, 11.3, 0.8], ["RUN", 82, 52, 0.9], ["STOP", 82.2, 48.5, 0.9],
  ["5V", 14, 11.6, 0.8], ["SIG", 19, 11.1, 0.7], ["GND", 24.6, 11.1, 0.8], ["CT", 35.5, 11.2, 0.9],
  ["RUN", 56, 11.6, 0.8], ["COM", 61, 11.6, 0.8], ["STOP", 66, 11.6, 0.8],
];
exports.refs = {C5: null, R3: [27.2, 55.3], C6: [27.2, 54.1], U3: [5.9, 15.2], C7: [5.9, 17], C8: [5.9, 18.8], R6: [5.9, 22], R7: [5.9, 23.8],
  R8: [17.7, 16.2], R9: [20.6, 16.2], C9: [24.2, 16.2], R10: [30.8, 16.2], R11: [33.4, 16.2], R12: [36, 16.2], C10: [38.7, 16.2], C11: [38.5, 21],
  R17: [52, 33], R21: [51.5, 16.8], C12: [64, 47.2], J2: [10, 9.6], J3: [29, 9.6], J4: [54.6, 13], J5: [41.6, 11.3]};
