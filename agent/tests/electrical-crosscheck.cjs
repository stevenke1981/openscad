"use strict";
// Solve the P1 divider with OpenSCAD::Electrical and with one independent program, then compare.
// node electrical-crosscheck.cjs <openscad-electrical> <eda-create.json> ngspice|forma <program>
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const {spawnSync} = require("node:child_process");

const [, , exe, example, reference, program] = process.argv;
assert.ok(exe && example && program && ["ngspice", "forma"].includes(reference),
  "electrical-crosscheck.cjs <openscad-electrical> <case.json> ngspice|forma <program>");
const LIMIT = 1e-9;  // volts, amperes, and hertz or volts on the sweep axis
const root = fs.mkdtempSync(path.join(os.tmpdir(), "electrical-cross-"));

function call(file, args, options = {}) {
  const proc = spawnSync(file, args, {cwd: root, encoding: "utf8", timeout: 30000, windowsHide: true,
    maxBuffer: 16 * 1024 * 1024, ...options});
  if (proc.error) throw proc.error;
  assert.equal(proc.status, 0, `${path.basename(file)} exit ${proc.status}: ${proc.stderr}${proc.stdout}`.slice(0, 2000));
  return proc.stdout;
}
const electrical = request => JSON.parse(call(exe, [], {input: JSON.stringify(request)}));

function project({load = 1000, ac}) {
  const request = JSON.parse(fs.readFileSync(example, "utf8"));
  const part = name => request.design.parts.find(item => item.name === name);
  assert.deepEqual(["V1", "R1", "R2"].map(name => part(name).value), [5, 1000, 1000], "P1 divider changed");
  part("R2").value = load;
  if (ac) part("V1").ac = ac;
  return electrical(request);
}

// Every reader returns {x:[], voltages:{node:[[re,im]]}, source:[[re,im]]} with lower-case nodes.
const complex = value => typeof value === "number" ? [value, 0] : [value.real, value.imag];

function own(state, analysis) {
  const result = electrical({action: "solve", project: state.project, ...analysis});
  const rows = result.samples;
  const axis = result.analysis === "ac" ? "frequency" : "sweep";
  const nodes = Object.keys(rows[0].voltages).filter(name => name !== "0");
  return {x: rows.map(row => row[axis]), source: rows.map(row => complex(row.currents.v1)),
    voltages: Object.fromEntries(nodes.map(n => [n, rows.map(row => complex(row.voltages[n]))]))};
}

function ngspice(state, analysis, label) {
  const deck = electrical({action: "netlist", project: state.project, ...analysis}).netlist;
  fs.writeFileSync(path.join(root, label + ".cir"), deck);
  call(program, ["-n", "-b", "-r", label + ".raw", label + ".cir"],
    {env: {...process.env, SPICE_ASCIIRAWFILE: "1"}});
  const [header, body] = fs.readFileSync(path.join(root, label + ".raw"), "utf8").split(/^Values:\s*$/m);
  const count = Number(/No\. Variables:\s*(\d+)/.exec(header)[1]);
  const points = Number(/No\. Points:\s*(\d+)/.exec(header)[1]);
  const names = header.split(/^Variables:\s*$/m)[1].trim().split(/\r?\n/)
    .map(line => line.trim().split(/\s+/)[1].toLowerCase());
  assert.equal(names.length, count);
  const values = body.trim().split(/\s+/);
  assert.equal(values.length, points * (count + 1), "incomplete ngspice raw file");
  const read = name => {
    const column = names.indexOf(name);
    assert.ok(column >= 0, "ngspice result lacks " + name);
    return Array.from({length: points}, (_, i) => {
      const [re, im = 0] = values[i * (count + 1) + 1 + column].split(",").map(Number);
      return [re, im];
    });
  };
  const nodes = names.map(name => /^v\((.+)\)$/.exec(name)?.[1]).filter(n => n && !n.endsWith("-sweep"));
  return {x: analysis.sweep ? read(names[0]).map(([re]) => re) : [0], source: read("i(v1)"),
    voltages: Object.fromEntries(nodes.map(n => [n, read(`v(${n})`)]))};
}

function forma(state, analysis, label) {
  const sweep = analysis.sweep;
  const request = {ground: "0",
    parts: state.report.components.map(part => ({ref: part.name, kind: part.type, p: part.a, n: part.b,
      value: part.value, ...(part.ac === undefined ? {} : {ac: part.ac, phase_deg: part.phase ?? 0})})),
    analysis: !sweep ? {kind: "op"} : sweep.type === "dc"
      ? {kind: "dc", source: sweep.source, start: sweep.start, stop: sweep.stop, step: sweep.step}
      : {kind: "ac", start_hz: sweep.start, stop_hz: sweep.stop, points: sweep.points, scale: "linear"}};
  fs.writeFileSync(path.join(root, label + ".json"), JSON.stringify(request));
  const result = JSON.parse(call(program, ["circuit", label + ".json"]));
  const polar = (size, degrees) => size.map((value, i) => {
    const angle = degrees ? degrees[i] * Math.PI / 180 : 0;
    return [value * Math.cos(angle), value * Math.sin(angle)];
  });
  const voltages = {};
  for (const [name, values] of Object.entries(result.voltages))
    if (name !== "0") voltages[name.toLowerCase()] = polar(values, result.voltage_phase_deg?.[name]);
  return {x: sweep ? result.x : [0], voltages, source: polar(result.currents.V1, result.current_phase_deg?.V1)};
}

function difference(a, b) {
  assert.equal(a.x.length, b.x.length, "sample count differs");
  assert.deepEqual(Object.keys(a.voltages).sort(), Object.keys(b.voltages).sort(), "nodes differ");
  const gap = (left, right) => Math.max(...left.map(([re, im], i) => Math.hypot(re - right[i][0], im - right[i][1])));
  const result = {axis: Math.max(...a.x.map((value, i) => Math.abs(value - b.x[i]))),
    volts: Math.max(...Object.keys(a.voltages).map(name => gap(a.voltages[name], b.voltages[name]))),
    amps: gap(a.source, b.source)};
  for (const value of Object.values(result)) assert.ok(Number.isFinite(value), "not a finite difference");
  return result;
}

try {
  const solve = reference === "ngspice" ? ngspice : forma;
  const dc = {sweep: {type: "dc", source: "V1", start: 0, stop: 5, step: 0.1}};
  const ac = {sweep: {type: "ac", scale: "lin", start: 10, stop: 1000, points: 100}};
  const report = {};
  const expected = {op: 2.5, loaded: 10 / 3, dc: 2.5, ac: 0.5};
  for (const [label, setup, analysis] of [
    ["op", {}, {}], ["loaded", {load: 2000}, {}], ["dc", {}, dc], ["ac", {ac: 1}, ac]]) {
    const state = project(setup);
    const mine = own(state, analysis), theirs = solve(state, analysis, label);
    // Last sample against the closed form, so two equal mistakes cannot pass.
    for (const [who, result] of [["electrical", mine], [reference, theirs]])
      assert.ok(Math.abs(result.voltages.mid.at(-1)[0] - expected[label]) < LIMIT, `${who} ${label} analytic value`);
    const gap = difference(mine, theirs);
    assert.ok(Math.max(...Object.values(gap)) < LIMIT, `${label} mismatch ${JSON.stringify(gap)}`);
    report[label] = {points: mine.x.length, mid: mine.voltages.mid.at(-1)[0], ...gap};
  }
  // The comparison must notice a 1 % wrong resistor.
  const wrong = difference(own(project({load: 1010}), {}), solve(project({}), {}, "wrong"));
  assert.ok(wrong.volts > 0.01, "comparison did not notice a changed resistor");
  console.log(JSON.stringify({reference, limit: LIMIT, cases: report, changedResistorVolts: wrong.volts}, null, 1));
} finally {
  fs.rmSync(root, {recursive: true, force: true});
}
