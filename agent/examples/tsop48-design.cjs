// ESP32-S3 reader and programmer for TSOP48 flash, with a serial port for routers.
// Used by build-board.cjs.
//
// The socket takes the usual TSOP48 to DIP48 adapter. NAND (x8) and parallel NOR (in byte mode) share it:
//   37 is VCC for both. 12 is VCC of a NAND and RESET# of a NOR, which has to be high.
//   27 and 46 are VSS of a NOR and open on an x8 NAND. 47 is BYTE#, held low by a resistor, because some
//   NAND makers want it left alone. 16 bit NAND has data lines on these pins and must not be used.
//   36 is VSS of a NAND and DQ11 of a NOR, which floats in byte mode.
//   13 is VSS of a NAND and A21 of a NOR. This is the only pin that needs the jumper JP1.
// Address lines that fall on free pins of a NAND come from two shift registers, which are switched off
// (high impedance) for a NAND. Pins that both kinds use are wired to the ESP32 directly.
const sym = (library, name, parent) => ({library, name, parent});
const land = (library, name) => ({library, name});
const header = (rows, symbol) => ({symbol: sym("Connector_Generic", symbol),
  land: land("Connector_PinHeader_2.54mm", `PinHeader_${rows}_P2.54mm_Vertical`), height: 8.5});

exports.name = "tsop48";
exports.library = {
  R: {symbol: sym("Device", "R"), land: land("Resistor_SMD", "R_0603_1608Metric"), height: 0.55},
  C: {symbol: sym("Device", "C"), land: land("Capacitor_SMD", "C_0603_1608Metric"), height: 0.9},
  LED: {symbol: sym("Device", "LED"), land: land("LED_SMD", "LED_0603_1608Metric"), height: 0.8},
  USB_C: {symbol: sym("Connector", "USB_C_Receptacle_USB2.0_16P"),
    land: land("Connector_USB", "USB_C_Receptacle_HRO_TYPE-C-31-M-12"), height: 3.31},
  ESD: {symbol: sym("Power_Protection", "USBLC6-2SC6", "USBLC6-2P6"), land: land("Package_TO_SOT_SMD", "SOT-23-6"), height: 1.45},
  PTC: {symbol: sym("Device", "Polyfuse_Small"), land: land("Fuse", "Fuse_1206_3216Metric"), height: 1.1},
  LDO: {symbol: sym("Regulator_Linear", "AP7361C-33E", "SPX2920M3-3.3_SOT223"), land: land("Package_TO_SOT_SMD", "SOT-223-3_TabPin2"), height: 1.8},
  // The antenna hangs over the board edge, so its wide clearance zone needs no room on the board.
  ESP32: {symbol: sym("RF_Module", "ESP32-S3-WROOM-1"), land: land("RF_Module", "ESP32-S3-WROOM-1"), height: 3.25,
    courtyard: [-9.75, -13, 9.75, 13.45], dropHoles: true},
  SR: {symbol: sym("74xx", "74HC595"), land: land("Package_SO", "SOIC-16_3.9x9.9mm_P1.27mm"), height: 1.75},
  LIMIT: {symbol: sym("Power_Management", "TPS22917DBV"), land: land("Package_TO_SOT_SMD", "SOT-23-6"), height: 1.45, name: "TPS2553DBV",
    pins: {1: {name: "IN", type: "power_in"}, 2: {name: "GND", type: "power_in"}, 3: {name: "EN", type: "input"},
      4: {name: "~{FAULT}", type: "open_collector"}, 5: {name: "ILIM", type: "passive"}, 6: {name: "OUT", type: "power_out"}}},
  SHIFT: {symbol: sym("Logic_LevelTranslator", "SN74LVC1T45DBV"), land: land("Package_TO_SOT_SMD", "SOT-23-6"), height: 1.45},
  NMOS: {symbol: sym("Transistor_FET", "2N7002", "Q_NMOS_GSD"), land: land("Package_TO_SOT_SMD", "SOT-23"), height: 1.1},
  KEY: {symbol: sym("Switch", "SW_Push"), land: land("Button_Switch_SMD", "SW_Push_1P1T_XKB_TS-1187A"), height: 1.5},
  DIP48: {symbol: sym("Connector_Generic", "Conn_02x24_Counter_Clockwise"), land: land("Package_DIP", "DIP-48_W15.24mm_Socket"), height: 8.5},
  HDR2X4: header("2x04", "Conn_02x04_Odd_Even"),
  HDR1X3: header("1x03", "Conn_01x03"),
  HDR1X5: header("1x05", "Conn_01x05"),
  HOLE: {symbol: sym("Mechanical", "MountingHole_Pad"), land: land("MountingHole", "MountingHole_3.2mm_M3_Pad"), height: 0.1},
};

const G = "0", V = "V33", F = "VF";
const two = lib => (ref, value, x, y, rotation, a, b, use) => ({ref, lib, value, x, y, rotation, nets: {1: a, 2: b}, use});
const r = two("R"), c = two("C");
const led = (ref, value, x, y, rotation, k, a, use) => ({ref, lib: "LED", value, x, y, rotation, nets: {1: k, 2: a}, use});

// Socket pin n is net Pn unless listed here. The first column of the adapter is pins 1-24.
const socket = {12: F, 13: "P13", 27: G, 36: G, 37: F, 46: G};
const unused = [34, 39];  // DQ10 and DQ12 float in byte mode and are open on most NAND.
const socketNets = {}, free = [];
for (let n = 1; n <= 48; n++) if (unused.includes(n)) free.push(String(n)); else socketNets[n] = socket[n] ?? "P" + n;

// ESP32-S3 GPIO to net. GPIO45 and GPIO46 must be low at reset, so nothing may pull them up.
const gpio = exports.gpio = {1: "UTX", 2: "URX", 43: "LEDG", 44: "SCS0", 42: "RSTG", 41: "P26", 40: "P28", 39: "P29", 38: "P30",
  37: "P19", 36: "P31", 35: "P18", 45: "P17", 48: "P32", 47: "P16", 21: "P33", 14: "P15", 13: "P35", 12: "SER", 11: "SCK",
  10: "RCK", 9: "P38", 3: "P11", 46: "FEN", 8: "P9", 18: "P40", 17: "P8", 16: "P41", 15: "P7", 7: "P42", 6: "P43", 5: "P44", 4: "SROE", 0: "BOOT"};
const moduleNets = {1: G, 2: V, 3: "EN", 40: G, 41: G, 13: "DM", 14: "DP"};
const moduleGpio = {4: 4, 5: 5, 6: 6, 7: 7, 8: 15, 9: 16, 10: 17, 11: 18, 12: 8, 15: 3, 16: 46, 17: 9, 18: 10, 19: 11, 20: 12, 21: 13,
  22: 14, 23: 21, 24: 47, 25: 48, 26: 45, 27: 0, 28: 35, 29: 36, 30: 37, 31: 38, 32: 39, 33: 40, 34: 41, 35: 42, 36: 44, 37: 43, 38: 2, 39: 1};
for (const [pin, io] of Object.entries(moduleGpio)) moduleNets[pin] = gpio[io];

const pinX = n => 12.8 + 2.54 * (n <= 24 ? n - 1 : 48 - n);
const pull = (ref, n, net = F) => r(ref, 10000, +pinX(n).toFixed(2), 16.9, 90, net, "P" + n, net === F ? "Socket pull-up" : "Write protect on by default");

exports.parts = [
  {ref: "U1", lib: "ESP32", value: "ESP32-S3-WROOM-1-N16", x: 42, y: 55.25, rotation: 0, overhang: true, use: "Controller, USB, Wi-Fi", nets: moduleNets},
  {ref: "J1", lib: "USB_C", value: "USB-C", x: 3.75, y: 47, rotation: 270, overhang: true, use: "USB 2.0 device port",
    nets: {A1: G, A12: G, B1: G, B12: G, SH: G, A4: "VBUS", A9: "VBUS", B4: "VBUS", B9: "VBUS", A5: "CC1", B5: "CC2",
      A6: "DP", B6: "DP", A7: "DM", B7: "DM"}, open: ["A8", "B8"]},
  r("R1", 5100, 12.5, 48.25, 0, "CC1", G, "USB-C sink, CC1"),
  r("R2", 5100, 12.5, 40.75, 0, "CC2", G, "USB-C sink, CC2"),
  {ref: "D1", lib: "ESD", value: "USBLC6-2SC6", x: 13.5, y: 44.5, rotation: 0, use: "USB ESD protection",
    nets: {1: "DM", 6: "DM", 3: "DP", 4: "DP", 2: G, 5: "VBUS"}},
  {ref: "F1", lib: "PTC", value: "1 A hold", x: 11.5, y: 51.5, rotation: 0, use: "Resettable fuse for VBUS", nets: {1: "VBUS", 2: "V5"}},
  c("C1", 1e-5, 14.9, 55.5, 90, G, "V5", "Regulator input"),
  {ref: "U2", lib: "LDO", value: "AP7361C-33E", x: 21, y: 55, rotation: 0, use: "3.3 V regulator", nets: {1: "V5", 2: G, 3: V}},
  c("C2", 1e-5, 17.85, 50.1, 180, G, V, "Regulator output"),
  c("C3", 1e-5, 27.2, 57.5, 90, G, V, "Supply reserve of U1"),
  c("C4", 1e-7, 30, 59.2, 0, G, V, "U1 decoupling"),
  c("C5", 1e-5, 30, 57.5, 0, G, V, "U1 supply"),
  r("R3", 10000, 30, 55.8, 0, V, "EN", "Reset pull-up"),
  c("C6", 1e-6, 30, 54.1, 0, G, "EN", "Reset delay"),
  {ref: "SW1", lib: "KEY", value: "RESET", x: 25, y: 48, rotation: 0, use: "Reset", nets: {1: "EN", 2: G}},
  led("LED1", "yellow-green", 18.5, 40.8, 0, G, "LED1A", "3.3 V present"),
  r("R4", 1000, 21.9, 40.8, 180, V, "LED1A", "LED1 current"),
  {ref: "SW2", lib: "KEY", value: "BOOT", x: 59.5, y: 57.5, rotation: 0, use: "Firmware download mode", nets: {1: "BOOT", 2: G}},
  r("R5", 10000, 55.5, 44, 0, "BOOT", V, "BOOT pull-up"),
  led("LED2", "yellow-green", 56.5, 52.6, 180, G, "LED2A", "Activity"),
  r("R6", 1000, 59.9, 52.6, 180, "LEDG", "LED2A", "LED2 current"),

  // Socket and its supply.
  {ref: "J2", lib: "DIP48", value: "TSOP48 ADAPTER", x: 12.8, y: 20.26, rotation: 90, use: "Takes a 1:1 TSOP48 to DIP48 ZIF adapter",
    nets: socketNets, open: free},
  {ref: "JP1", lib: "HDR1X3", value: "PIN 13", x: 40.74, y: 12.2, rotation: 90, use: "1-2 NAND (ground), 2-3 NOR (A21)", nets: {1: G, 2: "P13", 3: "A21"}},
  {ref: "U5", lib: "LIMIT", value: "TPS2553DBV", x: 37.5, y: 7.6, rotation: 0, use: "Current limited switch for the flash supply",
    nets: {1: V, 2: G, 3: "FEN", 4: "FAULT", 5: "ILIM", 6: F}},
  r("R7", 100000, 42.5, 5, 0, "ILIM", G, "Current limit"),
  r("R8", 100000, 33.9, 11.7, 0, G, "FEN", "Flash supply off by default"),
  c("C7", 1e-6, 33.4, 9.6, 0, G, V, "U5 input"),
  c("C8", 1e-5, 42.5, 8.4, 0, F, G, "U5 output"),
  c("C9", 1e-7, 40.74, 16.9, 90, G, F, "Socket pin 12"),
  c("C10", 1e-7, 40.74, 38.9, 90, F, G, "Socket pin 37"),
  led("LED3", "yellow-green", 30, 7.4, 0, G, "LED3A", "Flash supply on"),
  r("R9", 1000, 30, 5.6, 0, F, "LED3A", "LED3 current"),
  led("LED4", "red", 33.8, 7.4, 180, "FAULT", "LED4A", "Flash supply overload"),
  r("R10", 1000, 33.8, 5.6, 180, V, "LED4A", "LED4 current"),
  pull("R11", 7), pull("R12", 8), pull("R13", 9), pull("R14", 10), pull("R15", 11), pull("R16", 14), pull("R17", 15), pull("R18", 18),
  {...pull("R19", 19, G)},
  r("R20", 10000, 68.68, 39.1, 90, "P26", F, "Socket pull-up"),
  r("R21", 10000, 63.6, 39.1, 90, "P28", F, "Socket pull-up"),
  r("R36", 10000, 15.34, 39.1, 90, "P47", G, "BYTE# low"),
  r("R37", 1000, 42.5, 6.7, 0, F, G, "Discharges the flash supply"),

  // Address lines on pins that are free on a NAND.
  {ref: "U3", lib: "SR", value: "74HC595", x: 19.2, y: 10.5, rotation: 270, use: "NOR address A10-A15, A16, A-1",
    nets: {15: "P48", 1: "P45", 2: "P6", 3: "P5", 4: "P4", 5: "P3", 6: "P2", 7: "P1", 8: G, 9: "CHAIN", 10: V, 11: "SCK", 12: "RCK", 13: "SROE", 14: "SER", 16: V}},
  {ref: "U4", lib: "SR", value: "74HC595", x: 65, y: 10.5, rotation: 270, use: "NOR address A0-A5, A20, A21",
    nets: {15: "P10", 1: "P25", 2: "P24", 3: "P23", 4: "P22", 5: "P21", 6: "P20", 7: "A21", 8: G, 10: V, 11: "SCK", 12: "RCK", 13: "SROE", 14: "CHAIN", 16: V}, open: ["9"]},
  c("C11", 1e-7, 27.3, 10.5, 90, G, V, "U3 decoupling"),
  c("C12", 1e-7, 73, 10.5, 90, G, V, "U4 decoupling"),
  r("R22", 10000, 52, 9.6, 0, V, "SROE", "Shift registers off by default"),

  // SPI flash by clip or cable. Shares clock and data with the shift registers and DQ0 of the socket.
  {ref: "J3", lib: "HDR2X4", value: "SPI 25xx", x: 80.2, y: 31, rotation: 0, use: "SPI flash by SOIC-8 clip",
    nets: {1: "SCS", 2: F, 3: "SDO", 4: "SHOLD", 5: "SWP", 6: "SCLK", 7: G, 8: "SDI"}},
  r("R23", 33, 75.6, 31.6, 0, "SCS0", "SCS", "SPI CS series"),
  r("R24", 33, 75.6, 29.8, 0, "P29", "SDO", "SPI data series"),
  r("R25", 33, 75.6, 28, 0, "SCK", "SCLK", "SPI clock series"),
  r("R26", 33, 75.6, 26.2, 0, "SER", "SDI", "SPI data series"),
  r("R27", 10000, 75.6, 24.4, 0, F, "SCS", "CS# high"),
  r("R28", 10000, 75.6, 22.6, 0, F, "SHOLD", "HOLD# high"),
  r("R29", 10000, 75.6, 20.8, 0, F, "SWP", "WP# high"),

  // Serial port. The target side runs from JP2: 3.3 V of this board or the supply of the router.
  {ref: "J4", lib: "HDR1X5", value: "ROUTER UART", x: 84.3, y: 52, rotation: 0, use: "Serial console and reset of a router",
    nets: {1: G, 2: "TXD", 3: "RXD", 4: "VREF", 5: "TRST"}},
  {ref: "JP2", lib: "HDR1X3", value: "LEVEL", x: 79.6, y: 52, rotation: 0, use: "1-2 3.3 V, 2-3 level from VREF", nets: {1: V, 2: "VT", 3: "VREF"}},
  {ref: "U6", lib: "SHIFT", value: "SN74LVC1T45DBV", x: 71, y: 53, rotation: 0, use: "Transmit level shifter", nets: {1: V, 2: G, 3: "UTX", 4: "TXB", 5: V, 6: "VT"}},
  {ref: "U7", lib: "SHIFT", value: "SN74LVC1T45DBV", x: 71, y: 47.6, rotation: 0, use: "Receive level shifter", nets: {1: V, 2: G, 3: "URX", 4: "RXB", 5: G, 6: "VT"}},
  c("C13", 1e-7, 67.2, 54, 90, G, V, "U6 decoupling"),
  c("C14", 1e-7, 71, 56, 0, G, "VT", "U6 target side decoupling"),
  c("C15", 1e-7, 67.2, 48.6, 90, G, V, "U7 decoupling"),
  c("C16", 1e-7, 71, 50.3, 0, G, "VT", "U7 target side decoupling"),
  r("R30", 10000, 64.6, 51, 90, "UTX", V, "Idle level until the firmware runs"),
  r("R31", 100, 75.7, 51.6, 0, "TXB", "TXD", "Transmit series"),
  r("R32", 100, 75.7, 46.6, 180, "RXD", "RXB", "Receive series"),
  r("R33", 100000, 75.7, 48.4, 180, "VT", "RXB", "Receive idle level"),
  {ref: "Q1", lib: "NMOS", value: "2N7002", x: 71, y: 43.4, rotation: 0, use: "Open drain reset for the router", nets: {1: "RSTG", 2: G, 3: "TRST0"}},
  r("R34", 100000, 67.2, 43.4, 90, G, "RSTG", "Reset released by default"),
  r("R35", 100, 75.7, 43.4, 0, "TRST0", "TRST", "Reset series"),

  ...[[4, 4], [84, 4], [4, 58], [84, 58]].map(([x, y], i) => ({ref: "H" + (i + 1), lib: "HOLE", value: "M3", x, y, rotation: 0,
    use: "Mounting hole, grounded", nets: {1: G}, bom: false})),
];

exports.board = {width: 88, height: 62, thickness: 1.6, layers: 4, clearance: 0.15,
  rules: {minTrace: 0.15, minDrill: 0.3, minAnnular: 0.13, minVia: 0.6, minEdge: 0.3, minHoleGap: 0.25}};
exports.classes = [{id: "power", nets: ["VBUS", "V5", "VF"], minWidth: 0.3}];
// USB pair by hand near the receptacle, as on the CH341A board.
const usb = (id, net, layer, points, width = 0.2) => ({id, net, layer, width, points});
exports.traces = [
  usb("usb_dp_rows", "DP", 1, [[7.795, 47.25], [6.6, 47.25], [6.6, 46.25], [7.795, 46.25]]),
  usb("usb_dp_in", "DP", 1, [[7.795, 46.25], [9.6, 46.25], [11.2, 44.65], [11.2, 43.9], [11.55, 43.55], [12.3625, 43.55]]),
  usb("usb_dp_esd", "DP", 1, [[12.3625, 43.55], [14.6375, 43.55]]),
  usb("usb_dm_rows", "DM", 1, [[7.795, 47.75], [9.1, 47.75], [9.1, 46.75], [7.795, 46.75]]),
  usb("usb_dm_in", "DM", 1, [[9.1, 46.75], [11.0625, 46.75], [12.3625, 45.45]]),
  usb("usb_dm_esd", "DM", 1, [[12.3625, 45.45], [14.6375, 45.45]]),
];
// The holes of the thermal pad in the KiCad footprint are so close that they cut islands out of the
// supply plane. Six wider spaced vias join its nine fields to ground instead.
exports.vias = [-2.2, -0.8].flatMap((x, i) => [1.06, 2.46, 3.86].map((y, k) =>
  ({id: "heat" + (3 * i + k), net: G, x: +(42 + x).toFixed(2), y: +(55.25 - y).toFixed(2), diameter: 0.6, drill: 0.3})));
exports.planeNets = [G, V];
exports.routes = [["VBUS", 0.4], ["DP", 0.2], ["DM", 0.2], ["V5", 0.5], ["CC1", 0.2], ["CC2", 0.2], ["VF", 0.3]];

// Grid and width to try for each net. Two thin traces fit between socket pins.
exports.grids = wide => wide > 0.2 ? [[0.25, wide], [0.15, wide]] : [[0.15, wide], [0.15, 0.15]];
const item = (maker, mpn, lcsc) => ({maker, mpn, lcsc});
const {orders: known, models, show} = require("./ch341a-design.cjs");
exports.orders = {
  ...Object.fromEntries(["USB_C", "ESD", "HDR1", "HDR2", "CAP", 33, 1000, 5100, 10000, 1e-7, 1e-5].map(key => [key, known[key]])),
  LED: known.LED1, LED4: known.LED2,
  ESP32: item("Espressif", "ESP32-S3-WROOM-1-N16", "C2913199"),
  PTC: item("Fuzetec", "FSMD100-1206R", "C220149"),
  LDO: item("Diodes Incorporated", "AP7361C-33E-13", "C500795"),
  SR: item("Nexperia", "74HC595D,118", "C5947"),
  LIMIT: item("Texas Instruments", "TPS2553DBVR", "C55266"),
  SHIFT: item("Texas Instruments", "SN74LVC1T45DBVR", "C7843"),
  NMOS: item("JSCJ", "2N7002", "C8545"),
  KEY: item("XKB Connection", "TS-1187A-B-A-B", "C318884"),
  DIP48: item("BXCONN", "PM-2.54-1*24-8.5-ZZ", "C53207430"),
  100: item("UNI-ROYAL", "0603WAF1000T5E", "C22775"),
  100000: item("UNI-ROYAL", "0603WAF1003T5E", "C25803"),
  1e-6: item("Samsung", "CL10B105KA8NNNC", "C29936"),
};
exports.extras = [
  {refs: ["(J2)"], value: "second row of J2", package_: "1x24 socket, 2.54 mm", ...exports.orders.DIP48, use: ["J2 needs two rows"]},
  {refs: ["(JP1)", "(JP2)"], value: "jumper", package_: "2.54 mm", ...exports.orders.CAP, use: ["Chip type, UART level"]},
];
exports.models = models;
exports.order = p => exports.orders[p.ref] ?? exports.orders[p.lib] ??
  (p.lib.startsWith("HDR2") ? exports.orders.HDR2 : p.lib.startsWith("HDR1") ? exports.orders.HDR1 : exports.orders[p.value]);
exports.show = show;
// Text on the top silkscreen: [text, x, y, size, justify].
const column = (names, x, y, justify) => names.map((t, i) => [t, x, y - 2.54 * i, 0.7, justify]);
const stack = (lines, x, y, size, step) => lines.map((t, i) => [t, x, y - step * i, size]);
exports.labels = [
  // Between the ribs of the socket.
  ...stack(["ESP32-S3", "TSOP48", "PROGRAMMER"], 23, 31, 1.5, 2.6),
  ...stack(["3.3 V ONLY", "x8 NAND OR NOR", "SET JP1 FIRST"], 42.5, 30.5, 0.9, 2.2),
  ...stack(["SOCKET PIN n", "= TSOP PIN n", "CHECK ADAPTER"], 61.5, 30.5, 0.9, 2.2),
  ["1", 12.8, 17.9, 1], ["24", 71.2, 17.9, 1], ["25", 71.2, 37.9, 1], ["48", 11.7, 37.9, 1], ["RESET", 25, 44.3, 0.8], ["BOOT", 60, 54, 0.8],
  ["NAND", 37.4, 12.2, 0.8], ["NOR", 48.9, 12.2, 0.8], ["FLASH ON", 29.2, 2.7, 0.8], ["FAULT", 35, 2.7, 0.8],
  ...column(["CS", "DO", "WP", "G"], 78.7, 31, "right"), ...column(["3V3", "HLD", "CLK", "DI"], 84.3, 31, "left"),
  ...column(["G", "TX", "RX", "VIO", "RST"], 85.8, 52, "left"),
  ["UART", 84.2, 53.9, 0.8], ["3V3", 79.6, 54, 0.8], ["VIO", 79.6, 44.7, 0.8],
  ["SPI 25xx", 81.5, 33.2, 0.8], ["R23-29", 75.6, 33.3, 0.8],
];
// Places for the reference texts that would otherwise lie on a neighbour. null keeps a text off the board.
exports.refs = {C5: null, R3: [27.2, 55.3], C6: [27.2, 54.1], U6: [73.8, 54.4], C16: [67.4, 51.3], U7: [67.4, 46], Q1: [73.3, 44.6],
  R33: [75.7, 49.9], R32: [75.7, 45.1], R35: [75.7, 41.9], JP2: [78.8, 55.5], J4: null, J3: [86.2, 33.2],
  R23: null, R24: null, R25: null, R26: null, R27: null, R28: null, R29: null,
  R9: [30, 4.1], R10: [33.8, 4.1], LED4: null, C7: [30.7, 10.3], R37: [45.7, 6.7], R7: [42.5, 3.5], JP1: [44.5, 14.5],
  U3: [12.6, 10.5], U4: [58.3, 10.5]};
exports.kicadRules = {min_text_height: 0.7};
