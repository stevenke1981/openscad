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
  "powerboard","filterboard","partition","wholeboard","cam","bga","multigpu","motion","gpufdtd", "sparsefem", "bsimdc", "foundry", "globalroute", "x2", "dfm", "ecadfit",
  "fdtd", "fem", "boardem", "mos", "process", "fanout", "planes", "finish",
  "maxwell", "compact", "pdk", "hdi", "escape", "zones", "stackup",
  "dense", "field", "delay", "bsim", "copper",
  "pairroute", "meander", "impedance", "subckt", "assembly", "reroute", "batch",
  "scope",
  "boardroute",
  "diffpair",
  "device",
  "precision",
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
const wave = invoke(
  "transient",
  JSON.parse(fs.readFileSync(path.join(__dirname, "../examples/transient.json"), "utf8")),
);
const pair = JSON.parse(fs.readFileSync(path.join(__dirname, "../examples/diffpair.json"), "utf8"));
const batch = JSON.parse(
  fs.readFileSync(path.join(__dirname, "../examples/boardroute.json"), "utf8"),
);
const vendor = JSON.parse(fs.readFileSync(path.join(__dirname, "../examples/device.json"), "utf8"));
const cases = [
  ["scope", { action: "publish", result: wave, expectedRevision: 0, signal: "V(drain)" }],
  ["scope", { action: "select", index: 10, signal: "I(rc)", expectedRevision: 1 }],
  ["scope", { action: "read" }],
  ["boardroute", batch],
  ["diffpair", pair],
  ["device", vendor],
  ["boardroute", { ...batch, action: "apply", output: "batch.json" }],
  ["diffpair", { ...pair, action: "apply", output: "pair.json" }],
  ["device", { action: "expand", name: "Q1", model: "ON_2N3904", c: "out", b: "in", e: "0" }],
  ["precision", { action: "inspect", packageId: "SOT23_PMBT3904" }],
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
  cases.push(["precision", { action: "step", packageId: "SOT23_PMBT3904", output: "sot23.step" }]);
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
const example = (name) =>
  JSON.parse(fs.readFileSync(path.join(__dirname, "../examples/" + name + ".json"), "utf8"));
for (const name of ["pairroute", "meander", "impedance", "reroute", "subckt", "batch"])
  cases.push([name, example(name)]);
const library = example("subckt").text;
for (const root of [cli, mcp]) fs.writeFileSync(path.join(root, "filter.lib"), library);
cases.push(["subckt", { action: "inspect", path: "filter.lib" }]);
cases.push(["assembly", example("board-assembly"), exact ? 0 : 3]);
if (exact)
  cases.push(["assembly", { ...example("board-assembly"), action: "step", output: "board.step" }]);
assert.equal(diagnostic.electronics.vias.ok, true);
assert.equal(diagnostic.electronics.bsim.backendAvailable, true);
assert.equal(diagnostic.electronics.copper.backendAvailable, exact);
cases.push(["pairroute", example("vias")]);
for (const name of ["dense","delay","field","bsim"]) cases.push([name, example(name)]);
for (const root of [cli,mcp]) fs.writeFileSync(path.join(root,"device.mod"),example("bsim").model.card);
cases.push(["bsim",{action:"inspect",path:"device.mod"}]);
cases.push(["copper", example("copper"), exact ? 0 : 3]);
if(exact)cases.push(["copper",{...example("copper"),action:"step",output:"copper.step"}]);
for(const name of ["powerboard","filterboard","partition","wholeboard","cam","bga","multigpu","gpufdtd","sparsefem","bsimdc","foundry","globalroute","x2","dfm","fdtd","fem","boardem","mos","process","fanout","planes","compact","maxwell","zones","pdk","hdi","escape"]){
  assert.equal(diagnostic.electronics[name].ok,true);
  cases.push([name,example(name)]);
}
cases.push(["powerboard",{...example("powerboard"),output:"rail.json"}]);
assert.equal(diagnostic.electronics.powerboardB.ok,true);
cases.push(["powerboard",{...example("powerboard-b"),requireOcct:false,output:"revb.json"}]);
cases.push(["powerboard",{revision:"B",assemblyToleranceMm:.85,requireOcct:true},3]);
cases.push(["powerboard",{lidHeightMm:6,requireOcct:true},3]);
cases.push(["zones",{...example("zones"),output:"plane.gbr"}]);
cases.push(["stackup",example("stackup"),exact?0:3]);
if(exact)cases.push(["stackup",{...example("stackup"),action:"step",output:"stack.step"}]);
cases.push(["planes",{...example("planes"),output:"planes.gbr"}]);
cases.push(["finish",example("finish"),exact?0:3]);
if(exact)cases.push(["finish",{...example("finish"),action:"step",output:"finished.step"}]);
cases.push(["x2",{...example("x2"),output:"board-x2.gbr"}]);
cases.push(["x2",{...example("x2"),rules:{minTrackMm:1},output:"blocked.gbr"},1]);
cases.push(["cam",{path:"board-x2.gbr",fileFunction:"Copper,L1,Top"}]);
cases.push(["motion",example("motion"),exact?0:3]);
cases.push(["ecadfit",example("ecadfit"),exact?0:3]);
if(exact)cases.push(["ecadfit",{...example("ecadfit"),action:"step",output:"fit.step"}]);
const terminal=invoke("bsimdc",example("bsimdc"));
cases.push(["scope",{action:"publish",expectedRevision:2,signal:"I(d)",result:terminal}]);
cases.push(["scope",{action:"select",expectedRevision:3,index:10,signal:"I(d)"}]);
const dc = invoke("compact",example("compact"));
cases.push(["scope",{action:"publish",expectedRevision:4,signal:"I(m1)",result:dc}]);
cases.push(["scope",{action:"select",expectedRevision:5,index:10,signal:"I(m1)"}]);
const expected = cases.map(([name, args, rc], i) => {
  add(i + 20, "tools/call", { name, arguments: args });
  return invoke(name, args, rc);
});
add(161, "resources/read", { uri: "openscad://scope" });
add(160, "resources/read", { uri: "openscad://session" });
const messages = call(mcp, "mcp", requests.map((r) => JSON.stringify(r)).join("\n") + "\n")
  .trim()
  .split(/\r?\n/)
  .map((line) => JSON.parse(line));
assert.ok(messages.some((m) => m.method === "roots/list"));
const answer = (id) => messages.find((m) => m.id === id).result;
assert.deepEqual(answer(12).tools, help.tools);
assert.deepEqual(JSON.parse(answer(161).contents[0].text), expected.at(-1));
assert.equal(expected.at(-1).cursor.sweep,1);
assert.equal(expected.at(-1).cursor.value,dc.samples[10].currents.m1);
assert.equal(expected[2].cursor.value, wave.samples[10].currents.rc);
assert.equal(expected[3].valid, true);
assert.ok(expected[3].vias.length >= 4);
assert.equal(expected[4].changes.length, 2);
assert.equal(expected.at(-3).cursor.value,terminal.samples[10].id);
assert.equal(expected.at(-1).revision,6);
// The subscription tracks workspace documents. Scope has its own revision.
// The powerboard bundle adds two workspace publications on both backends.
const publications = exact ? 18 : 11;
assert.equal(
  messages.filter((m) => m.method === "notifications/resources/updated").length,
  publications,
);
assert.equal(JSON.parse(answer(160).contents[0].text).revision, publications);
for (const [i, result] of expected.entries()) {
  const reply = answer(20 + i);
  if (cases[i][2] === 1) {
    assert.equal(reply.isError, true);
    assert.match(reply.content[0].text,cases[i][0]==="x2"?/No valid/:/Stale/);
  } else assert.deepEqual(reply.structuredContent, result);
}
for (const root of [cli, mcp]) {
  assert.ok(!fs.existsSync(path.join(root, "stale.json")));
  assert.ok(!fs.existsSync(path.join(root, "blocked.gbr")));
  assert.match(fs.readFileSync(path.join(root,"board-x2.gbr"),"utf8"),/%TF\.FileFunction,Copper,L1,Top\*%/);
  if(exact)assert.ok(fs.readFileSync(path.join(root,"fit.step"),"utf8").startsWith("ISO-10303-21;"));
  assert.match(fs.readFileSync(path.join(root,"plane.gbr"),"utf8"),/G36\*[\s\S]+G37\*/);
  assert.match(fs.readFileSync(path.join(root,"planes.gbr"),"utf8"),/G36\*[\s\S]+G37\*/);
  if(exact)assert.ok(fs.readFileSync(path.join(root,"finished.step"),"utf8").startsWith("ISO-10303-21;"));
  if(exact)assert.ok(fs.readFileSync(path.join(root,"stack.step"),"utf8").startsWith("ISO-10303-21;"));
  if (exact)
    assert.ok(fs.readFileSync(path.join(root,"copper.step"),"utf8").startsWith("ISO-10303-21;"));
  if (exact)
    assert.ok(fs.readFileSync(path.join(root, "board.step"), "utf8").startsWith("ISO-10303-21;"));
  if (exact)
    assert.ok(fs.readFileSync(path.join(root, "sot23.step"), "utf8").startsWith("ISO-10303-21;"));
  if (exact)
    assert.ok(fs.readFileSync(path.join(root, "model.step"), "utf8").startsWith("ISO-10303-21;"));
}
for (const file of ["revb.json", "rail.json", project, "batch.json", "pair.json", "catalog.json", "next.json", "routed.json"])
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
