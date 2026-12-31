// Only the fixed test library below goes to the external reference simulator.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const path = require("node:path");
const { spawnSync } = require("node:child_process");
const [, , executable, ngspice, out] = process.argv;
assert.ok(out, "pass CLI, ngspice executable and test output directory");
fs.mkdirSync(out, { recursive: true });
const root = path.resolve(fs.mkdtempSync(path.join(out, "compare-")));
const library = `.subckt FILTER a y params: rval=1k cval=100p
.param scaled={rval * (3 - 1) / 2}
R1 a y {scaled}
C1 y 0 {cval}
.ends FILTER
.subckt STAGE a y
X1 a y FILTER rval=2k cval=500p
.ends STAGE`;
const indices = [10, 20, 50, 100, 200, 400];
const deck = `RC transient reference
${library}
VIN vin 0 PULSE(0 5 0 10n 10n 20u 40u)
Xstage vin out STAGE
.tran 1n 5u uic
${indices.map((i) => ".meas tran at" + i + " FIND v(out) AT=" + i * 10 + "n").join("\n")}
.end
`;
fs.writeFileSync(path.join(root, "ref.cir"), deck);
const options = { windowsHide: true, cwd: root, timeout: 30000, encoding: "utf8" };
const reference = spawnSync(path.resolve(ngspice), ["-b", "-o", "ref.log", "ref.cir"], options);
assert.equal(reference.status, 0, reference.stderr);
const log = fs.readFileSync(path.join(root, "ref.log"), "utf8");
const args = {
  action: "simulate",
  text: library,
  step: 1e-8,
  steps: 400,
  uic: true,
  components: [
    {
      type: "V", name: "VIN", a: "vin", b: "0", value: 0,
      waveform: { type: "pulse", low: 0, high: 5, delay: 0, rise: 1e-8, fall: 1e-8, width: 2e-5, period: 4e-5 },
    },
    { type: "X", name: "Xstage", subckt: "STAGE", pins: ["vin", "out"] },
  ],
};
const run = spawnSync(path.resolve(executable), ["subckt", "--input", "-"], {
  ...options, input: JSON.stringify(args), maxBuffer: 8 * 1024 * 1024,
});
assert.equal(run.status, 0, run.stderr);
const samples = JSON.parse(run.stdout).samples;
assert.equal(samples.length, args.steps);
let peak = 0;
for (const i of indices) {
  const found = log.match(new RegExp("^at" + i + "\\s*=\\s*([^\\s]+)", "im"));
  assert.ok(found, "missing ngspice measure at " + i);
  const sample = samples[i - 1];
  assert.ok(Math.abs(sample.time - i * args.step) < 1e-14);
  const expected = Number(found[1]);
  // Analytical response to a linear 10 ns ramp, tau = 2 kΩ × 500 pF.
  const exact = 5 * (1 - Math.exp(-sample.time / 1e-6) * Math.expm1(0.01) / 0.01);
  assert.ok(Math.abs(expected - exact) < 0.001);
  const err = Math.abs(sample.voltages.out - expected);
  assert.ok(err < 0.02, "error exceeds 20 mV at " + i + " (" + err + " V)");
  peak = Math.max(peak, err);
}
console.log("PASS nested SPICE RC", indices.length, "points, peak difference", peak, "V");
