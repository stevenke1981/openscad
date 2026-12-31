// Alternating fresh processes. Keep both binaries, PATH and project on the same host.
const { spawnSync } = require("node:child_process");
const assert = require("node:assert/strict");
const { statSync } = require("node:fs");
const { performance } = require("node:perf_hooks");
const [, , before, after, root, file] = process.argv;
assert.ok(file, "pass old CLI, new CLI, project directory and divider filename");
const times = [[], []];
let expected;
for (let i = 0; i <= 20; i++) {
  for (const n of i % 2 ? [1, 0] : [0, 1]) {
    const start = performance.now();
    const result = spawnSync(
      [before, after][n],
      ["--root", root, "eda", JSON.stringify({ action: "solve", path: file })],
      { windowsHide: true, timeout: 30000, encoding: "utf8" },
    );
    const elapsed = performance.now() - start;
    assert.equal(result.status, 0, result.stderr);
    const circuit = JSON.parse(result.stdout);
    assert.equal(circuit.samples[0].voltages.mid, 2.5);
    expected ??= circuit;
    assert.deepEqual(circuit, expected);
    if (i > 0) times[n].push(elapsed);
  }
}
console.log(
  JSON.stringify(
    times.map((ms, n) => {
      const sorted = ms.slice().sort((a, b) => a - b);
      const exe = [before, after][n];
      return {
        exe,
        bytes: statSync(exe).size,
        n: ms.length,
        median: (sorted[9] + sorted[10]) / 2,
        p95: sorted[18],
        ms,
      };
    }),
  ),
);
