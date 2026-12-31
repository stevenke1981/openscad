// Each sample solves the same ordered list in new processes. Keep both
// executables and the divider project on the same host and filesystem.
const { spawnSync } = require("node:child_process");
const { performance } = require("node:perf_hooks");
const assert = require("node:assert/strict");
const [, , before, after, root, file] = process.argv;
assert.ok(file, "pass old CLI, new CLI, project directory and divider filename");
const jobs = Array.from({ length: 10 }, () => ({
  name: "eda",
  arguments: { action: "solve", path: file },
}));
function run(exe, command, args) {
  const result = spawnSync(exe, ["--root", root, command, JSON.stringify(args)], {
    encoding: "utf8",
    windowsHide: true,
    timeout: 30000,
  });
  assert.equal(result.status, 0, result.stderr);
  return JSON.parse(result.stdout);
}
const reference = jobs.map((job) => run(before, job.name, job.arguments));
assert.equal(reference[0].samples[0].voltages.mid, 2.5);
const data = [
  { name: "baseline-sequential", exe: before, ms: [] },
  { name: "candidate-sequential", exe: after, ms: [] },
  { name: "candidate-batch", exe: after, ms: [] },
];
for (let i = 0; i <= 20; i++) {
  for (let k = 0; k < data.length; k++) {
    const runCase = data[(i + k) % data.length];
    const start = performance.now();
    const output = runCase.name === "candidate-batch"
      ? run(runCase.exe, "batch", { requests: jobs }).results
      : jobs.map((job) => run(runCase.exe, job.name, job.arguments));
    const elapsed = performance.now() - start;
    assert.deepEqual(output, reference);
    if (i) runCase.ms.push(elapsed);
  }
}
for (const row of data) {
  const sorted = row.ms.slice().sort((a, b) => a - b);
  row.p50 = (sorted[9] + sorted[10]) / 2;
  row.p95 = sorted[18];
}
console.log(JSON.stringify({ requestsPerSample: jobs.length, samples: 20, data }));
