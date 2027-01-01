"use strict";
// Custom parts with subcircuit models against ngspice. Each circuit is solved by OpenSCAD::Electrical
// and compared with two ngspice runs: a hand written deck that keeps the .SUBCKT and an X line, so
// ngspice does its own expansion, and the deck that the netlist action exports.
// node simmodel-crosscheck.cjs <openscad-electrical> <ngspice>
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const {spawnSync} = require("node:child_process");

const [, , exe, ngspiceProgram] = process.argv;
assert.ok(exe && ngspiceProgram, "simmodel-crosscheck.cjs <openscad-electrical> <ngspice>");
const OPTIONS = ".options reltol=1e-7 abstol=1e-15 vntol=1e-10";
const root = fs.mkdtempSync(path.join(os.tmpdir(), "simmodel-cross-"));

function call(file, args, options = {}) {
  const proc = spawnSync(file, args, {cwd: root, encoding: "utf8", timeout: 30000, windowsHide: true,
    maxBuffer: 16 * 1024 * 1024, ...options});
  if (proc.error) throw proc.error;
  assert.equal(proc.status, 0, `${path.basename(file)} exit ${proc.status}: ${proc.stderr}${proc.stdout}`.slice(0, 2000));
  return proc.stdout;
}
const electrical = request => JSON.parse(call(exe, [], {input: JSON.stringify(request)}));

function component(pins) {
  const property = key => ({key, x: 0, y: 0, rotation: 0, size: 1.27, hidden: true, extra: []});
  const land = (key, value, layer) => ({key, value, x: 0, y: 0, rotation: 0, layer, size: 1, thickness: 0.15,
    hidden: false, extra: []});
  return {format: "openscad.component/1", name: "Device", reference: "U", value: "Device", footprint: "",
    datasheet: "", description: "", keywords: "",
    symbol: {version: 20231120, hidePinNumbers: false, hidePinNames: false, pinNameOffset: 0.508, inBom: true,
      onBoard: true, excludeFromSim: false,
      pins: Array.from({length: pins}, (_, i) => ({number: String(i + 1), name: "P" + (i + 1), type: "passive",
        shape: "line", x: -7.62, y: -2.54 * i, rotation: 0, length: 2.54, hidden: false, unit: 1, style: 1,
        nameSize: 1.27, numberSize: 1.27, extra: []})),
      graphics: [], properties: ["Reference", "Value", "Footprint", "Datasheet", "Description"].map(property),
      extra: []},
    land: {version: 20240108, name: "Device", layer: "F.Cu", description: "", tags: "", attribute: "none",
      pads: [], graphics: [], properties: [land("Reference", "REF**", "F.SilkS"), land("Value", "Device", "F.Fab")],
      extra: []}};
}

// spec: {spice, name, ports, params, nets: [net of each port], parts: [[name, type, a, b, value, ac]]}
function project(spec) {
  const design = {sheets: [{id: "main"}], parts: [], junctions: [], wires: [], library: [{id: "m",
    component: component(spec.ports.length),
    model: {spice: spec.spice, name: spec.name, params: spec.params ?? {},
      pins: Object.fromEntries(spec.ports.map((port, i) => [String(i + 1), port]))}}]};
  const nets = [];
  const wire = (part, pin, net) => {
    let at = nets.indexOf(net);
    if (at < 0) {
      at = nets.push(net) - 1;
      design.junctions.push({id: "j" + at, sheet: "main", name: net});
    }
    design.wires.push({id: "w" + design.wires.length, sheet: "main", from: `pin:${part}.${pin}`,
      to: "junction:j" + at});
  };
  for (const [name, type, a, b, value, ac] of spec.parts) {
    design.parts.push({id: name, sheet: "main", name, type, value, ...(ac ? {ac} : {})});
    wire(name, 1, a);
    wire(name, 2, b);
  }
  design.parts.push({id: "U1", sheet: "main", name: "U1", type: "U", component: "m"});
  spec.nets.forEach((net, i) => wire("U1", i + 1, net));
  return electrical({action: "create", id: "cross", design}).project;
}

// Sources in series with the pins measure the current into each.
function handDeck(spec, card) {
  const lines = ["hand written", spec.spice.trim()];
  for (const [name, type, a, b, value, ac] of spec.parts)
    lines.push(`${name} ${a} ${b} ${type === "V" ? "DC " : ""}${value}${ac ? " AC " + ac : ""}`);
  spec.nets.forEach((net, i) => lines.push(`VP${i + 1} ${net} pin${i + 1} DC 0`));
  const params = Object.entries(spec.params ?? {}).map(([key, value]) => ` ${key}=${value}`).join("");
  lines.push(`X1 ${spec.nets.map((_, i) => "pin" + (i + 1)).join(" ")} ${spec.name}${params}`);
  lines.push(OPTIONS, card, ".end", "");
  return lines.join("\n");
}

function raw(deck, label) {
  fs.writeFileSync(path.join(root, label + ".cir"), deck);
  call(ngspiceProgram, ["-n", "-b", "-r", label + ".raw", label + ".cir"],
    {env: {...process.env, SPICE_ASCIIRAWFILE: "1"}});
  const [header, body] = fs.readFileSync(path.join(root, label + ".raw"), "utf8").split(/^Values:\s*$/m);
  const count = Number(/No\. Variables:\s*(\d+)/.exec(header)[1]);
  const points = Number(/No\. Points:\s*(\d+)/.exec(header)[1]);
  const names = header.split(/^Variables:\s*$/m)[1].trim().split(/\r?\n/)
    .map(line => line.trim().split(/\s+/)[1].toLowerCase());
  assert.equal(names.length, count);
  const values = body.trim().split(/\s+/);
  assert.equal(values.length, points * (count + 1), "incomplete ngspice raw file");
  return {points, read: name => {
    const column = names.indexOf(name);
    assert.ok(column >= 0, `ngspice result lacks ${name}, it has ${names}`);
    return Array.from({length: points}, (_, i) => {
      const [re, im = 0] = values[i * (count + 1) + 1 + column].split(",").map(Number);
      return [re, im];
    });
  }};
}

const complex = value => typeof value === "number" ? [value, 0] : [value.real, value.imag];
const card = analysis => {
  const sweep = analysis.sweep;
  if (!sweep) return ".op";
  return sweep.type === "dc" ? `.dc ${sweep.source} ${sweep.start} ${sweep.stop} ${sweep.step}`
    : `.ac lin ${sweep.points} ${sweep.start} ${sweep.stop}`;
};

// Largest difference in units of the tolerance: 1e-6 relative, 1e-7 V and 1e-10 A absolute.
function gap(mine, theirs, floor) {
  assert.equal(mine.length, theirs.length, "sample count differs");
  return Math.max(...mine.map(([re, im], i) => {
    const size = Math.hypot(theirs[i][0], theirs[i][1]);
    const error = Math.hypot(re - theirs[i][0], im - theirs[i][1]) / (floor + 1e-6 * size);
    assert.ok(Number.isFinite(error), "not a finite difference");
    return error;
  }));
}

function compare(spec, analysis, label) {
  const state = project(spec);
  const mine = electrical({action: "solve", project: state, ...analysis}).samples;
  const voltage = net => mine.map(row => complex(row.voltages[net]));
  const current = name => mine.map(row => complex(row.currents[name]));
  const nets = Object.keys(mine[0].voltages).filter(net => net !== "0");
  let worst = 0;
  const hand = raw(handDeck(spec, card(analysis)), label + "-hand");
  for (const net of nets) worst = Math.max(worst, gap(voltage(net), hand.read(`v(${net})`), 1e-7));
  spec.nets.forEach((_, i) => {
    worst = Math.max(worst, gap(current(`u1.${i + 1}`), hand.read(`i(vp${i + 1})`), 1e-10));
  });
  const exported = electrical({action: "netlist", project: state, ...analysis}).netlist;
  const ours = raw(exported.replace(/^\.end$/m, OPTIONS + "\n.end"), label + "-export");
  for (const net of nets) worst = Math.max(worst, gap(voltage(net), ours.read(`v(${net})`), 1e-7));
  worst = Math.max(worst, gap(current("v1"), ours.read("i(v1)"), 1e-10));
  assert.ok(worst < 1, `${label}: ${worst} times the tolerance`);
  return {points: mine.length, nets: nets.length, worst: Number(worst.toPrecision(2))};
}

const circuits = {
  divider: {name: "DIV", ports: ["IN", "OUT", "COM"], params: {RBOT: 2200}, nets: ["vin", "out", "0"],
    spice: ".SUBCKT DIV IN OUT COM PARAMS: RTOP=1k RBOT=1k\nR1 IN OUT {RTOP}\nR2 OUT mid {RBOT/2}\n" +
      "R3 mid COM {RBOT/2}\nC1 mid COM 100n\n.ENDS DIV\n",
    parts: [["V1", "V", "vin", "0", 5, 1], ["R9", "R", "out", "0", 4700]]},
  regulator: {name: "REG", ports: ["IN", "OUT", "COM"], params: {VSET: 2.5}, nets: ["vin", "out", "0"],
    spice: ".SUBCKT REG IN OUT COM PARAMS: VSET=3.3\nVREF ref COM DC {VSET}\nE1 drv COM ref OUT 1000\n" +
      "VS drv x 0\nRO x OUT 1\nF1 IN COM VS 1\nRQ IN COM 10k\nCO OUT COM 1u\n.ENDS REG\n",
    parts: [["V1", "V", "vin", "0", 5, 1], ["R1", "R", "out", "0", 100]]},
  sources: {name: "GH", ports: ["IN", "G", "H", "COM"], nets: ["in", "g", "h", "0"],
    spice: ".SUBCKT GH IN G H COM\nRS IN s 1k\nVS s COM 0\nG1 COM G IN COM 2m\nH1 H COM VS 500\n.ENDS\n",
    parts: [["V1", "V", "in", "0", 2, 1], ["R1", "R", "g", "0", 1000], ["R2", "R", "h", "0", 1000]]},
  diode: {name: "CLAMP", ports: ["A", "K"], nets: ["a", "0"],
    spice: ".SUBCKT CLAMP A K\nRS A i 10\nD1 i K DM\n.MODEL DM D(IS=2e-14 N=1.5)\n.ENDS\n",
    parts: [["V1", "V", "vin", "0", 5, 1], ["R1", "R", "vin", "a", 1000]]},
  npn: {name: "CE", ports: ["IN", "OUT", "VCC", "COM"], nets: ["in", "out", "vcc", "0"],
    spice: ".SUBCKT CE IN OUT VCC COM\nRB IN b 100k\nRC VCC OUT 2.2k\nQ1 OUT b e T1\nRE e COM 100\n" +
      ".MODEL T1 NPN(IS=1e-15 BF=150 BR=3 VAF=80)\n.ENDS\n",
    parts: [["V1", "V", "in", "0", 1.5, 1], ["V2", "V", "vcc", "0", 9], ["R1", "R", "out", "0", 47000]]},
  pnp: {name: "CE", ports: ["IN", "OUT", "VCC", "COM"], nets: ["in", "out", "vcc", "0"],
    spice: ".SUBCKT CE IN OUT VCC COM\nRB IN b 100k\nRC VCC OUT 2.2k\nQ1 OUT b e T1\nRE e COM 100\n" +
      ".MODEL T1 PNP(IS=1e-15 BF=150 BR=3 VAF=80)\n.ENDS\n",
    parts: [["V1", "V", "in", "0", -1.5, 1], ["V2", "V", "vcc", "0", -9], ["R1", "R", "out", "0", 47000]]},
};

// Device models with the parameters a vendor gives. Gradings are 0, so that the capacitances of
// ngspice are as constant as ours.
const ZENER = ".SUBCKT Z A K\nD1 A K DZ\n.MODEL DZ D(IS=3e-15 N=1.2 RS=4 BV=5.1 IBV=5m NBV=1.8 IKF=20m " +
  "CJO=200p M=0 TT=0)\n.ENDS\n";
// Breakdown, forward conduction past the knee current, and plain leakage.
const zener = volts => ({name: "Z", ports: ["A", "K"], nets: ["0", "k"], spice: ZENER,
  parts: [["V1", "V", "vin", "0", volts, 1], ["R1", "R", "vin", "k", 220]]});
circuits.zener = zener(8);
circuits.zenerForward = zener(-3);
circuits.zenerLeak = zener(3);

const GUMMEL = "(IS=7e-15 BF=220 BR=4 NF=1.01 NR=1.03 VAF=75 VAR=18 IKF=40m IKR=10m ISE=8e-15 NE=1.7 " +
  "ISC=3e-14 NC=1.8 RB=25 RC=1.2 RE=0.4 CJE=18p CJC=7p MJE=0 MJC=0 XTB=1.5 EG=1.11)";
const gummel = (type, sign, volts) => ({name: "AMP", ports: ["IN", "OUT", "VCC", "COM"],
  nets: ["in", "out", "vcc", "0"],
  spice: `.SUBCKT AMP IN OUT VCC COM\nRB IN b 4.7k\nRC VCC OUT 470\nQ1 OUT b COM QM\n.MODEL QM ${type}${GUMMEL}\n.ENDS\n`,
  parts: [["V1", "V", "in", "0", sign * volts, 1], ["V2", "V", "vcc", "0", sign * 9],
    ["R1", "R", "out", "0", 47000]]});
circuits.npnActive = gummel("NPN", 1, 0.75);
circuits.npnSaturated = gummel("NPN", 1, 4);
circuits.pnpActive = gummel("PNP", -1, 0.75);
circuits.pnpSaturated = gummel("PNP", -1, 4);

const level1 = (type, sign) => `.SUBCKT SW D G S B\nM1 D G S B NM W=200u L=2u\n.MODEL NM ${type}(LEVEL=1 ` +
  `KP=120u VTO=${sign * 1.2} LAMBDA=0.02 GAMMA=0.5 PHI=0.7 RD=1.5 RS=0.8 IS=2e-14 CGSO=4n CGDO=3n CGBO=2n ` +
  "CBD=20p CBS=25p MJ=0)\n.ENDS\n";
// A stage with the source above the bulk.
const stage = (type, sign) => ({name: "SW", ports: ["D", "G", "S", "B"], nets: ["d", "g", "s", "0"],
  spice: level1(type, sign),
  parts: [["V1", "V", "g", "0", sign * 3, 1], ["V2", "V", "vdd", "0", sign * 5],
    ["R1", "R", "vdd", "d", 100], ["R2", "R", "s", "0", 47]]});
// The drain driven to both sides of the source: the channel reversed and the body diode.
const drain = (type, sign, volts) => ({name: "SW", ports: ["D", "G", "S", "B"], nets: ["d", "g", "0", "0"],
  spice: level1(type, sign),
  parts: [["V1", "V", "vin", "0", sign * volts, 1], ["V2", "V", "g", "0", sign * 3],
    ["R1", "R", "vin", "d", 100]]});
circuits.nmos = stage("NMOS", 1);
circuits.pmos = stage("PMOS", -1);
circuits.nmosReverse = drain("NMOS", 1, -2);
circuits.pmosReverse = drain("PMOS", -1, -2);

// A DC sweep through cut-off, the active region and saturation of the stages.
const sweeps = {divider: [0, 5, 0.5], regulator: [1, 6, 0.5], sources: [-2, 2, 0.5], diode: [-2, 5, 0.25],
  npn: [0, 5, 0.25], pnp: [-5, 0, 0.25], zener: [-4, 12, 0.25], zenerForward: [4, 6.5, 0.05],
  zenerLeak: [-1, 5, 0.25], npnActive: [0, 5, 0.25], npnSaturated: [0.6, 1, 0.01], pnpActive: [-5, 0, 0.25],
  pnpSaturated: [-1, -0.6, 0.01], nmos: [0, 5, 0.25], pmos: [-5, 0, 0.25], nmosReverse: [-3, 5, 0.25],
  pmosReverse: [-5, 3, 0.25]};

try {
  const report = {};
  for (const [name, spec] of Object.entries(circuits)) {
    const [start, stop, step] = sweeps[name];
    report[name] = {
      op: compare(spec, {}, name + "-op"),
      dc: compare(spec, {sweep: {type: "dc", source: "V1", start, stop, step}}, name + "-dc"),
      ac: compare(spec, {sweep: {type: "ac", scale: "lin", start: 100, stop: 10000, points: 25}}, name + "-ac")};
  }

  // Transient step response. Backward Euler with a fixed step against the trapezoidal rule of ngspice,
  // so only to 0.1 %.
  const state = project(circuits.divider);
  const mine = electrical({action: "solve", project: state, step: 1e-7, steps: 3000, uic: true}).samples;
  const theirs = raw(handDeck(circuits.divider, ".tran 1e-7 3e-4 0 1e-7 uic"), "divider-tran");
  const time = theirs.read("time"), out = theirs.read("v(out)");
  let worst = 0;
  for (const row of mine.filter((_, i) => i % 100 === 99)) {
    const at = time.findIndex(([t]) => t >= row.time * (1 - 1e-12));
    assert.ok(at > 0, "ngspice ends early");
    const f = (row.time - time[at - 1][0]) / (time[at][0] - time[at - 1][0]);
    worst = Math.max(worst, Math.abs(row.voltages.out - (out[at - 1][0] + f * (out[at][0] - out[at - 1][0]))));
  }
  const rise = Math.abs(mine.at(-1).voltages.out - mine[0].voltages.out);
  assert.ok(rise > 0.05 && worst < 1e-3, `transient: rise ${rise} V, difference ${worst} V`);
  report.transient = {rise, worstVolts: worst};

  // The sweeps reach what they are for.
  const points = (spec, start, stop, step) =>
    electrical({action: "solve", project: project(spec), sweep: {type: "dc", source: "V1", start, stop, step}})
      .samples;
  assert.ok(points(circuits.zener, 12, 12, 1)[0].currents["u1.2"] > 0.02, "no breakdown");
  const on = points(circuits.npnActive, 0.75, 0.75, 1)[0].voltages.out;
  const full = points(circuits.npnActive, 5, 5, 1)[0].voltages.out;
  assert.ok(on > 2 && on < 8.5 && full < 0.5, `transistor not active (${on} V) or not saturated (${full} V)`);
  assert.ok(points(circuits.nmosReverse, -3, -3, 1)[0].voltages.d < -0.3, "no reverse conduction");

  // The comparison must notice a 1 % wrong parameter.
  const wrong = {...circuits.divider, params: {RBOT: 2222}};
  const sample = electrical({action: "solve", project: project(circuits.divider)}).samples[0];
  const changed = raw(handDeck(wrong, ".op"), "wrong").read("v(out)")[0][0];
  assert.ok(Math.abs(changed - sample.voltages.out) > 1e-3, "comparison did not notice a changed parameter");
  console.log(JSON.stringify(report));
} finally {
  fs.rmSync(root, {recursive: true, force: true});
}
