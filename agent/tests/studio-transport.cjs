// Real CLI and MCP processes with separate publication roots and identical requests.
const assert = require("node:assert/strict");
const fs = require("node:fs"),
  path = require("node:path");
const { spawnSync } = require("node:child_process");
const [, , executable, out] = process.argv;
fs.mkdirSync(out, { recursive: true });
function call(root, command, input, rc = 0) {
  const options = command === "mcp" ? [] : ["--input", "-"];
  const result = spawnSync(executable, ["--root", root, command, ...options], {
    input,
    encoding: "utf8",
    windowsHide: true,
    maxBuffer: 8 * 1024 * 1024,
    timeout: 60000,
  });
  assert.equal(result.status, rc, result.stderr + " " + result.stdout?.slice(0, 200));
  return rc === 1 ? result.stderr : result.stdout;
}
const cli = fs.mkdtempSync(path.join(out, "cli-")),
  mcp = fs.mkdtempSync(path.join(out, "mcp-"));
const tools = [
  "live",
  "shove",
  "layerchange",
  "autoroute",
  "transient",
  "studio",
  "editor",
  "routing",
  "catalog",
  "nonlinear",
  "mechanical",
];
const invoke = (cmd, args, rc = 0) => JSON.parse(call(cli, cmd, JSON.stringify(args), rc));
const help = invoke("help", {});
for (const name of tools) assert.ok(help.tools.some((t) => t.name === name));
const diagnostic = invoke("doctor", { requireDrawing: true, requireSpice: true });
assert.ok(diagnostic.ok);
for (const name of tools.filter((x) => x !== "mechanical"))
  assert.ok(diagnostic.electronics[name].ok);
const exact = diagnostic.electronics.mechanical.available;
if (process.env.REQUIRE_STEP === "1") assert.equal(exact, true);
const requests = [];
const add = (id, method, params) => requests.push({ jsonrpc: "2.0", id, method, params });
add(10, "initialize", {
  protocolVersion: "2025-11-25",
  capabilities: { roots: { listChanged: true } },
});
add(undefined, "notifications/initialized", {});
requests.push({ jsonrpc: "2.0", id: 1, result: { roots: [] } });
add(11, "resources/subscribe", { uri: "openscad://session" });
add(12, "tools/list", {});
const project = "divider.json",
  edit = {
    action: "preview",
    expectedRevision: 0,
    path: project,
    operations: [{ op: "move", collection: "parts", id: "upper", x: 245, y: 60 }],
  };
const route = {
  action: "preview",
  expectedRevision: 0,
  path: project,
  id: "t2",
  net: "mid",
  layer: 1,
  width: 0.5,
};
const twoLayer = invoke("studio", {}).project;
twoLayer.origin.board.layers = 2;
const points = [
  [22, 15],
  [24, 20],
  [27, 15],
];
const cases = [
  ["studio", { output: project }],
  ["live", { action: "read" }],
  [
    "transient",
    JSON.parse(fs.readFileSync(path.join(__dirname, "../examples/transient.json"), "utf8")),
  ],
  ["shove", { ...route, points }],
  ["autoroute", { ...route, from: points[0], to: points[2] }],
  [
    "layerchange",
    {
      ...route,
      path: undefined,
      project: twoLayer,
      points,
      viaIndex: 1,
      toLayer: 2,
      diameter: 1.2,
      drill: 0.6,
    },
  ],
  ["editor", edit],
  ["editor", { ...edit, action: "apply", output: "next.json" }],
  ["routing", { action: "view", path: project }],
  [
    "routing",
    {
      action: "apply",
      path: project,
      id: "t2",
      net: "mid",
      expectedRevision: 0,
      width: 0.5,
      points: [
        [22, 15],
        [25, 17],
        [27, 15],
      ],
      mode: "45",
      output: "routed.json",
    },
  ],
  ["catalog", { action: "list", output: "catalog.json" }],
  ["catalog", { action: "search", query: "resistor", libraryPath: "catalog.json" }],
  [
    "nonlinear",
    JSON.parse(fs.readFileSync(path.join(__dirname, "../examples/nonlinear.json"), "utf8")),
  ],
  ["mechanical", { action: "status" }, exact ? 0 : 3],
  ["editor", { ...edit, path: "next.json", action: "apply", output: "stale.json" }, 1],
  [
    "routing",
    {
      action: "preview",
      id: "t2",
      path: project,
      net: "mid",
      expectedRevision: 0,
      width: 0.1,
      points: [
        [22, 15],
        [27, 15],
      ],
    },
    3,
  ],
];
if (exact)
  cases.push([
    "mechanical",
    {
      path: project,
      stepRoundtrip: true,
      detailed: true,
      mountingHoles: [{ x: 3, y: 3, diameter: 2 }],
      housing: { width: 56, height: 44, depth: 24 },
      output: "model.step",
    },
  ]);
const expected = cases.map(([name, args, rc], i) => {
  add(i + 20, "tools/call", { name, arguments: args });
  return invoke(name, args, rc);
});
add(60, "resources/read", { uri: "openscad://session" });
const messages = call(mcp, "mcp", requests.map((r) => JSON.stringify(r)).join("\n") + "\n")
  .trim()
  .split(/\r?\n/)
  .map((line) => JSON.parse(line));
assert.ok(messages.some((m) => m.method === "roots/list"));
const answer = (id) => messages.find((m) => m.id === id).result;
assert.deepEqual(answer(12).tools, help.tools);
const publications = exact ? 5 : 4;
assert.equal(
  messages.filter((m) => m.method === "notifications/resources/updated").length,
  publications,
);
assert.equal(JSON.parse(answer(60).contents[0].text).revision, publications);
for (const [i, result] of expected.entries()) {
  const reply = answer(20 + i);
  if (cases[i][2] === 1) {
    assert.equal(reply.isError, true);
    assert.match(reply.content[0].text, /Stale/);
  } else assert.deepEqual(reply.structuredContent, result);
}
for (const root of [cli, mcp]) {
  assert.ok(!fs.existsSync(path.join(root, "stale.json")));
  if (exact)
    assert.ok(fs.readFileSync(path.join(root, "model.step"), "utf8").startsWith("ISO-10303-21;"));
}
for (const file of [project, "catalog.json", "next.json", "routed.json"])
  assert.equal(
    fs.readFileSync(path.join(cli, file), "utf8"),
    fs.readFileSync(path.join(mcp, file), "utf8"),
  );
console.log(
  "PASS",
  help.tools.length,
  "tools,",
  cases.length,
  "cross-transport requests,",
  publications,
  "notifications, STEP",
  exact,
);
