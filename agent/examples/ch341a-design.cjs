// CH341A USB programmer and UART adapter: parts, nets and placement. Used by build-board.cjs.
// Facts about U1 come from the WCH datasheet CH341DS1 version 2D: VCC and V3 tied for 3.3 V supply,
// 12 MHz crystal, 0.47 uF from RSTI to VCC, ACT# pulled low by 2 kOhm forces the parallel and
// synchronous serial mode (PID 5512H), otherwise open SCL and SDA select the UART (PID 5523H).
// The serial transmitter needs TEN# low.
const sym = (library, name, parent) => ({library, name, parent});
const land = (library, name) => ({library, name});
const R = {symbol: sym("Device", "R"), land: land("Resistor_SMD", "R_0603_1608Metric"), height: 0.55};
const C = {symbol: sym("Device", "C"), land: land("Capacitor_SMD", "C_0603_1608Metric"), height: 0.9};
const LED = {symbol: sym("Device", "LED"), land: land("LED_SMD", "LED_0603_1608Metric"), height: 0.8};
const header = (rows, symbol) => ({symbol: sym("Connector_Generic", symbol),
  land: land("Connector_PinHeader_2.54mm", `PinHeader_${rows}_P2.54mm_Vertical`), height: 8.5});

exports.name = "ch341a";
exports.library = {
  R, C, LED,
  USB_C: {symbol: sym("Connector", "USB_C_Receptacle_USB2.0_16P"),
    land: land("Connector_USB", "USB_C_Receptacle_HRO_TYPE-C-31-M-12"), height: 3.31},
  ESD: {symbol: sym("Power_Protection", "USBLC6-2SC6", "USBLC6-2P6"), land: land("Package_TO_SOT_SMD", "SOT-23-6"), height: 1.45},
  LDO: {symbol: sym("Regulator_Linear", "AP2112K-3.3", "AP2204K-1.5"), land: land("Package_TO_SOT_SMD", "SOT-23-5"), height: 1.45},
  CH341A: {symbol: sym("Interface_USB", "CH341A"), land: land("Package_SO", "SOIC-28W_7.5x17.9mm_P1.27mm"), height: 2.65},
  XTAL: {symbol: sym("Device", "Crystal_GND24"), land: land("Crystal", "Crystal_SMD_3225-4Pin_3.2x2.5mm"), height: 0.8},
  PTC: {symbol: sym("Device", "Polyfuse_Small"), land: land("Fuse", "Fuse_1206_3216Metric"), height: 1.1},
  DIP8: {symbol: sym("Connector_Generic", "Conn_02x04_Counter_Clockwise"), land: land("Package_DIP", "DIP-8_W7.62mm_Socket"), height: 5},
  HDR2X4: header("2x04", "Conn_02x04_Odd_Even"),
  HDR1X3: header("1x03", "Conn_01x03"),
  HDR1X4: header("1x04", "Conn_01x04"),
  HDR1X6: header("1x06", "Conn_01x06"),
  HDR1X7: header("1x07", "Conn_01x07"),
  HOLE: {symbol: sym("Mechanical", "MountingHole_Pad"), land: land("MountingHole", "MountingHole_3.2mm_M3_Pad"), height: 0.1},
};

// Net 0 is ground. Part: [reference, library, value, x, y, rotation, nets by pin, text for the BOM].
const G = "0", V = "V33";
const r = (ref, value, x, y, rotation, a, b, use) => ({ref, lib: "R", value, x, y, rotation, nets: {1: a, 2: b}, use});
const c = (ref, value, x, y, rotation, a, b, use) => ({ref, lib: "C", value, x, y, rotation, nets: {1: a, 2: b}, use});
exports.parts = [
  {ref: "J1", lib: "USB_C", value: "USB-C", x: 3.75, y: 20, rotation: 270, overhang: true, use: "USB 2.0 device port",
    nets: {A1: G, A12: G, B1: G, B12: G, SH: G, A4: "VBUS", A9: "VBUS", B4: "VBUS", B9: "VBUS", A5: "CC1", B5: "CC2",
      A6: "DP", B6: "DP", A7: "DM", B7: "DM"}, open: ["A8", "B8"]},
  r("R1", 5100, 12.5, 21.25, 0, "CC1", G, "USB-C sink, CC1"),
  r("R2", 5100, 12.5, 13.75, 0, "CC2", G, "USB-C sink, CC2"),
  {ref: "D1", lib: "ESD", value: "USBLC6-2SC6", x: 13.5, y: 17.5, rotation: 0, use: "USB ESD protection",
    nets: {1: "DM", 6: "DM", 3: "DP", 4: "DP", 2: G, 5: "VBUS"}},
  {ref: "F1", lib: "PTC", value: "500 mA hold", x: 11.5, y: 24.5, rotation: 0, use: "Resettable fuse for VBUS", nets: {1: "VBUS", 2: "V5"}},
  c("C1", 10e-6, 9.5, 28, 90, "V5", G, "Regulator input"),
  {ref: "U2", lib: "LDO", value: "AP2112K-3.3", x: 13.25, y: 28.5, rotation: 0, use: "3.3 V regulator",
    nets: {1: "V5", 2: G, 3: "V5", 5: V}, open: ["4"]},
  c("C2", 10e-6, 17, 28.5, 90, G, V, "Regulator output"),
  r("R4", 1000, 9.5, 31.75, 0, V, "LEDP", "Power LED current"),
  {ref: "LED1", lib: "LED", value: "yellow-green", x: 9.5, y: 33.5, rotation: 0, use: "3.3 V present", nets: {1: G, 2: "LEDP"}},
  {ref: "U1", lib: "CH341A", value: "CH341A", x: 26, y: 20, rotation: 0, use: "USB bridge",
    nets: {1: "ACT", 2: "RSTI", 5: "TXD", 6: "RXD", 7: "INT", 9: V, 10: "DP", 11: "DM", 12: G, 13: "XI", 14: "XO",
      15: "D0", 16: "D1", 17: "D2", 18: "D3", 19: "D4", 20: "D5", 21: "D6", 22: "D7", 23: "SDA", 24: "SCL", 26: "RST",
      27: "TEN", 28: V}, open: ["3", "4", "8", "25"]},
  c("C3", 1e-7, 34.5, 29.25, 0, V, G, "U1 VCC decoupling"),
  c("C4", 1e-7, 18, 20, 90, V, G, "U1 V3 decoupling"),
  c("C5", 4.7e-7, 18, 24.75, 90, "RSTI", V, "U1 power-up reset"),
  r("R6", 1000, 34.5, 27.25, 0, "TEN", G, "Enables the UART transmitter"),
  {ref: "Y1", lib: "XTAL", value: "12 MHz", x: 16.75, y: 11.75, rotation: 0, use: "U1 clock", nets: {1: "XO", 2: G, 3: "XI", 4: G}},
  c("C6", 3e-11, 16.75, 14.75, 0, G, "XI", "Crystal load"),
  c("C7", 3e-11, 16.75, 8.75, 180, G, "XO", "Crystal load"),
  {ref: "JP1", lib: "HDR1X3", value: "MODE", x: 15, y: 32.25, rotation: 90, use: "1-2 programmer, 2-3 UART with USB LED",
    nets: {1: "MODE", 2: "ACT", 3: "LEDA"}},
  r("R3", 2000, 14.5, 35, 0, G, "MODE", "Pulls ACT# low: programmer mode"),
  {ref: "LED2", lib: "LED", value: "red", x: 22.25, y: 35, rotation: 180, use: "USB configured in UART mode", nets: {1: "LEDA", 2: "LEDB"}},
  r("R5", 1000, 23.5, 33.25, 180, "LEDB", V, "USB LED current"),
  r("R7", 33, 35.5, 11.75, 0, "D0", "SCS", "SPI CS series"),
  r("R8", 33, 35.5, 15.5, 0, "D3", "SCK", "SPI clock series"),
  r("R9", 33, 35.5, 18, 0, "D5", "MOSI", "SPI MOSI series"),
  r("R10", 33, 35.5, 20.5, 0, "D7", "MISO", "SPI MISO series"),
  r("R11", 10000, 45.75, 5.25, 0, V, "WP", "WP# high"),
  r("R12", 10000, 46, 20.25, 180, "HOLD", V, "HOLD# high"),
  r("R13", 4700, 35.5, 22.75, 180, V, "SDA", "I2C pull-up"),
  r("R14", 4700, 35.5, 24.75, 180, V, "SCL", "I2C pull-up"),
  {ref: "J6", lib: "DIP8", value: "25xx SPI", x: 42, y: 17, rotation: 0, use: "DIP-8 socket for 25xx SPI flash",
    nets: {1: "SCS", 2: "MISO", 3: "WP", 4: G, 5: "MOSI", 6: "SCK", 7: "HOLD", 8: V}},
  c("C8", 1e-7, 52, 20.25, 0, V, G, "J6 and J2 supply"),
  {ref: "J7", lib: "DIP8", value: "24xx I2C", x: 42, y: 32, rotation: 0, use: "DIP-8 socket for 24xx EEPROM",
    nets: {1: G, 2: G, 3: G, 4: G, 5: "SDA", 6: "SCL", 7: G, 8: V}},
  c("C9", 1e-7, 46, 35.5, 180, G, V, "J7 and J4 supply"),
  {ref: "J2", lib: "HDR2X4", value: "SPI", x: 55.5, y: 17, rotation: 0, use: "SPI to target or SOIC-8 clip",
    nets: {1: "SCS", 2: V, 3: "MISO", 4: "HOLD", 5: "WP", 6: "SCK", 7: G, 8: "MOSI"}},
  {ref: "J4", lib: "HDR1X4", value: "I2C", x: 56.5, y: 30.5, rotation: 0, use: "I2C to target", nets: {1: V, 2: G, 3: "SCL", 4: "SDA"}},
  {ref: "J3", lib: "HDR1X7", value: "UART", x: 26.25, y: 37.25, rotation: 90, use: "UART and supply to target",
    nets: {1: G, 2: "V5", 3: V, 4: "TXD", 5: "RXD", 6: "D6", 7: "D5"}},
  {ref: "J5", lib: "HDR1X6", value: "GPIO", x: 24, y: 2.75, rotation: 90, use: "Spare IO, second and third chip select",
    nets: {1: G, 2: "D1", 3: "D2", 4: "D4", 5: "INT", 6: "RST"}},
  ...[[4, 4], [60, 4], [4, 36], [60, 36]].map(([x, y], i) => ({ref: "H" + (i + 1), lib: "HOLE", value: "M3", x, y, rotation: 0,
    use: "Mounting hole, grounded", nets: {1: G}, bom: false})),
];

exports.board = {width: 64, height: 40, thickness: 1.6, layers: 4, clearance: 0.15,
  rules: {minTrace: 0.15, minDrill: 0.3, minAnnular: 0.13, minVia: 0.6, minEdge: 0.3, minHoleGap: 0.25}};
exports.classes = [{id: "power", nets: ["VBUS", "V5"], minWidth: 0.4}];
// USB pair by hand: the receptacle interleaves both contact rows, and U1 has the lines in the
// opposite order, so D- changes to the bottom layer once. Full speed, 12 Mbit/s.
const usb = (id, net, layer, points) => ({id, net, layer, width: 0.2, points});
exports.traces = [
  usb("usb_dp_rows", "DP", 1, [[7.795, 20.25], [6.6, 20.25], [6.6, 19.25], [7.795, 19.25]]),
  usb("usb_dp_in", "DP", 1, [[7.795, 19.25], [9.6, 19.25], [11.2, 17.65], [11.2, 16.9], [11.55, 16.55], [12.3625, 16.55]]),
  usb("usb_dp_out", "DP", 1, [[14.6375, 16.55], [20, 16.55], [20.25, 16.81], [21.35, 16.825]]),
  usb("usb_dp_esd", "DP", 1, [[12.3625, 16.55], [14.6375, 16.55]]),
  usb("usb_dm_rows", "DM", 1, [[7.795, 20.75], [9.1, 20.75], [9.1, 19.75], [7.795, 19.75]]),
  usb("usb_dm_in", "DM", 1, [[9.1, 19.75], [11.0625, 19.75], [12.3625, 18.45]]),
  usb("usb_dm_esd", "DM", 1, [[12.3625, 18.45], [16, 18.45]]),
  usb("usb_dm_cross", "DM", 4, [[16, 18.45], [18.9, 15.55], [19.5, 15.55]]),
  usb("usb_dm_out", "DM", 1, [[19.5, 15.55], [21.35, 15.555]]),
];
exports.vias = [[16, 18.45], [19.5, 15.55]].map(([x, y], i) => ({id: "usb_via" + i, net: "DM", x, y, diameter: 0.6, drill: 0.3}));
// Vias that would otherwise land in a solder pad: [net, pad centre, via]. The bottom copper follows below.
exports.escapes = [["INT", [21.35, 20.635], [22.95, 20.635]], ["RST", [30.65, 25.715], [29.05, 25.715]],
  ["D4", [30.65, 16.825], [29.05, 16.825]], ["SDA", [34.675, 22.75], [33.7, 22.75]], ["SCL", [34.675, 24.75], [33.7, 24.75]],
  ["MODE", [15.325, 35], [16.3, 35]], ["VBUS", [14.6375, 17.5], [15.85, 17.5]],
  ["VBUS", [7.795, 17.55], [10.35, 17.55]], ["CC2", [7.795, 18.25], [9.1, 18.25]], ["CC2", [11.675, 13.75], [10.7, 13.75]]];
exports.escapes.forEach(([net, pad, at], i) => {
  exports.traces.push({...usb("esc" + i, net, 1, [pad, at]), width: net === "VBUS" ? 0.4 : 0.2});
  exports.vias.push({id: "esc" + i, net, x: at[0], y: at[1], diameter: 0.6, drill: 0.3});
});
exports.traces.push(usb("sda_up", "SDA", 1, [[30.65, 21.905], [34.675, 22.75]]), usb("scl_up", "SCL", 1, [[30.65, 23.175], [34.675, 24.75]]),
  usb("int_under", "INT", 4, [[22.95, 20.635], [27.5, 20.635], [30.05, 18.085], [30.05, 6.86], [34.16, 2.75]]),
  usb("rst_under", "RST", 4, [[29.05, 25.715], [31, 23.765], [31, 8.45], [36.7, 2.75]]),
  usb("d4_under", "D4", 4, [[29.05, 16.825], [29.05, 5.32], [31.62, 2.75]]),
  usb("sda_under", "SDA", 4, [[33.7, 22.75], [34.45, 23.5], [39, 23.5], [39.4, 23.1], [48.34, 23.1], [49.62, 24.38]]),
  usb("scl_under", "SCL", 4, [[33.7, 24.75], [34.6, 25.65], [46, 25.65], [47.27, 26.92], [49.62, 26.92]]),
  usb("mode_under", "MODE", 4, [[16.3, 35], [16.3, 33.55], [15, 32.25]]),
  {...usb("vbus_under", "VBUS", 4, [[15.85, 17.5], [14.9, 16.55], [11.35, 16.55], [10.35, 17.55]]), width: 0.4},
  usb("cc2_under", "CC2", 4, [[9.1, 18.25], [9.1, 15.35], [10.7, 13.75]]));
// Ground and 3.3 V reach their inner planes by a via beside each surface pad. Then the other nets in
// this order, width in mm.
exports.planeNets = ["0", "V33"];
exports.routes = [["VBUS", 0.4], ["V5", 0.4], ["CC1", 0.2], ["CC2", 0.2], ["XI", 0.2], ["XO", 0.2]];

// Orderable parts, by value or library id. Numbers were checked against distributor pages on 2027-01-02.
const item = (maker, mpn, lcsc) => ({maker, mpn, lcsc});
exports.orders = {
  CH341A: item("WCH", "CH341A", "C13517"),
  USB_C: item("Korean Hroparts", "TYPE-C-31-M-12", "C165948"),
  ESD: item("STMicroelectronics", "USBLC6-2SC6", "C7519"),
  LDO: item("Diodes Incorporated", "AP2112K-3.3TRG1", "C51118"),
  PTC: item("TECHFUSE", "nSMD050-24V", "C70076"),
  XTAL: item("YXC", "X322512MSB4SI", "C9002"),
  DIP8: item("CONNFLY", "DS1009-08AT1NX-0A2", "C72124"),
  LED1: item("Hubei KENTO", "KT-0603YG", "C2289"),
  LED2: item("Hubei KENTO", "KT-0603R", "C2286"),
  HDR1: item("BOOMELE", "2.54-1*40P (cut to length)", "C2337"),
  HDR2: item("BOOMELE", "2.54-2*40P (cut to length)", "C2333"),
  CAP: item("BOOMELE", "2.54 mm jumper cap", "C100114"),
  33: item("UNI-ROYAL", "0603WAF330JT5E", "C23140"),
  1000: item("UNI-ROYAL", "0603WAF1001T5E", "C21190"),
  2000: item("UNI-ROYAL", "0603WAF2001T5E", "C22975"),
  4700: item("UNI-ROYAL", "0603WAF4701T5E", "C23162"),
  5100: item("UNI-ROYAL", "0603WAF5101T5E", "C23186"),
  10000: item("UNI-ROYAL", "0603WAF1002T5E", "C25804"),
  3e-11: item("FH", "0603CG300J500NT", "C1658"),
  1e-7: item("YAGEO", "CC0603KRX7R9BB104", "C14663"),
  4.7e-7: item("Samsung", "CL10B474KA8NNNC", "C1623"),
  0.00001: item("Samsung", "CL10A106KP8NNNC", "C19702"),
};
// Order lines without a place on the board.
exports.extras = [{refs: ["(JP1)"], value: "jumper", package_: "2.54 mm", ...exports.orders.CAP, use: ["Mode selection"]}];
// KiCad ships no 3D model of this receptacle. A similar one, moved onto the contacts, stands in for pictures.
exports.models = {J1: ["Connector_USB.3dshapes/USB_C_Receptacle_GCT_USB4105-xx-A_16P_TopMnt_Horizontal.step", [0, 0.365, 0]]};
exports.order = p => exports.orders[p.ref] ?? exports.orders[p.lib] ??
  (p.lib.startsWith("HDR2") ? exports.orders.HDR2 : p.lib.startsWith("HDR1") ? exports.orders.HDR1 : exports.orders[p.value]);
exports.show = p => p.lib === "R" ? (p.value >= 1000 ? p.value / 1000 + "k" : p.value + "R")
  : p.lib === "C" ? (p.value < 1e-9 ? +(p.value * 1e12).toFixed(3) + "pF" : p.value < 1e-6 ? +(p.value * 1e9).toFixed(3) + "nF" : +(p.value * 1e6).toFixed(3) + "uF")
  : p.value;
// Text on the top silkscreen: [text, x, y, size, justify].
const below = (names, x, y) => names.map((t, i) => [t, x + 2.54 * i, y, 0.8]);
exports.labels = [
  ...below(["GND", "5V", "3V3", "TX", "RX", "RTS", "DTR"], 26.25, 39.2),
  ...below(["GND", "CS1", "CS2", "DO2", "INT", "RST"], 24, 4.9),
  ["PROG", 16.2, 30.2, 0.8], ["UART", 20.1, 30.2, 0.8],
  ...["CS", "DO", "WP", "GND"].map((t, i) => [t, 53.9, 17 - 2.54 * i, 0.8, "right"]),
  ...["3V3", "HLD", "CLK", "DI"].map((t, i) => [t, 59.6, 17 - 2.54 * i, 0.8, "left"]),
  ...["3V3", "GND", "SCL", "SDA"].map((t, i) => [t, 58.2, 30.5 - 2.54 * i, 0.8, "left"]),
  ["SPI", 45.8, 13.9, 0.8], ["25xx", 45.8, 12.5, 0.8], ["I2C", 45.8, 28.9, 0.8], ["24xx", 45.8, 27.5, 0.8],
  ["CH341A PROGRAMMER", 30, 7.3, 1.2], ["3.3 V LOGIC", 30, 9, 0.8],
];
// Places for the reference texts that would otherwise lie on a neighbour.
exports.refs = {R4: [7.5, 31.75], U2: [15, 26.5], C2: [18.7, 28.5], LED2: [19.2, 35], R6: [37.9, 27.25], R14: [38.7, 24.75],
  R13: [38.7, 22.75], R10: [38.7, 20.9], J6: [42, 19.35], J7: [42, 34.35], R12: [49.2, 20.25], C9: [46, 36.9], Y1: [13.3, 11.75]};
