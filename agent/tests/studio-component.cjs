// The place dialog of the Studio without a browser: its request and drawing helpers, and the calls it
// makes to a real server. Pass the built openscad-eda-studio.
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawn } = require("node:child_process");
const { once } = require("node:events");
const { createInterface } = require("node:readline");
// The page inlines parts.js, so it is no module. Load it as the browser does.
const kit = require("node:vm").runInThisContext(
  `(() => {${fs.readFileSync(path.join(__dirname, "../studio/parts.js"), "utf8")}
  return { esc, explain, findingLines, footprintArt, holeShape, identifier, modelDefaults, noConnect, padArt,
    padShape, parseSubckt, placeRequest, previewDesign, symbolArt };
})()`,
);

const pin = (number, name, type = "passive") => ({ number, name, type });
const probe = (properties = []) => ({ symbol: { pins: [pin("1", "IN"), pin("2", "OUT")], properties } });
const form = (extra = {}) => ({
  revision: 3,
  component: probe(),
  name: " U7 ",
  value: "v",
  library: "lib_a",
  sheet: "main",
  height: "",
  nets: [
    ["1", " mid "],
    ["2", kit.noConnect],
  ],
  exclude: true,
  model: null,
  board: {
    x: "20",
    y: "24",
    rotation: "0",
    side: "top",
    overhang: false,
    route: true,
    width: "0.4",
  },
  ...extra,
});

function requests() {
  // Nothing beyond the fields the core knew before, as long as nothing else is chosen.
  assert.deepEqual(kit.placeRequest(form()), {
    action: "place",
    expectedRevision: 3,
    component: probe(),
    id: "lib_a",
    part: {
      id: "U7",
      sheet: "main",
      name: "U7",
      value: "v",
      excludeFromSim: true,
      noConnect: ["2"],
    },
    connect: { 1: "mid" },
    placement: { x: 20, y: 24, rotation: 0 },
    route: { width: 0.4, grid: 0.5 },
  });
  const subckt = "* model\n.SUBCKT DIV a\n+ b PARAMS: r=1\nR1 a b {r}\n.ENDS\n";
  const full = kit.placeRequest(
    form({
      height: "2.5",
      model: {
        text: subckt,
        name: "DIV",
        pins: [
          ["1", "a"],
          ["2", "b"],
        ],
      },
      board: {
        x: "1",
        y: "2",
        rotation: "45.5",
        side: "bottom",
        overhang: true,
        route: false,
        width: "",
      },
    }),
  );
  assert.deepEqual(full.placement, {
    x: 1,
    y: 2,
    rotation: 45.5,
    side: "bottom",
    overhang: true,
  });
  assert.equal(full.height, 2.5);
  assert.equal(full.route, undefined);
  assert.equal(full.part.excludeFromSim, false);
  assert.deepEqual(full.model, { spice: subckt, name: "DIV", pins: { 1: "a", 2: "b" } });
  assert.equal(kit.placeRequest(form({ board: null })).placement, undefined);
  assert.equal(kit.placeRequest(form({ height: "0" })).height, undefined);
  for (const [change, message] of [
    [{ name: "  " }, /reference/],
    [{ height: "-1" }, /negative/],
    [{ board: { ...form().board, rotation: "360" } }, /less than 360/],
    [{ board: { ...form().board, x: "" } }, /number for X/],
    [{ board: { ...form().board, width: "abc" } }, /trace width/],
    [{ model: { text: " \n", name: "", pins: [] } }, /SPICE model/],
  ])
    assert.throws(() => kit.placeRequest(form(change)), message);
  // A pin number is data, also one that is the name of an object property.
  const odd = kit.placeRequest(form({ nets: [["__proto__", "mid"]] }));
  assert.deepEqual(Object.keys(odd.connect), ["__proto__"]);
}

function models() {
  const listed = { symbol: { pins: [pin("10", "c"), pin("2", "b"), pin("1", "a")], properties: [] } };
  assert.deepEqual(kit.modelDefaults(listed, ".subckt n x y z").pins, { 1: "x", 2: "y", 10: "z" });
  assert.deepEqual(kit.parseSubckt("x\n.subckt  A 1 2\n+ 3 params: k = 2"), {
    name: "A",
    ports: ["1", "2", "3"],
  });
  assert.deepEqual(kit.parseSubckt(".SUBCKT B p n R=5").ports, ["p", "n"]);
  assert.equal(kit.parseSubckt(".model D D"), null);
  const text = ".SUBCKT DIV a b\n.ENDS";
  assert.deepEqual(kit.modelDefaults(probe(), text), {
    name: "DIV",
    pins: { 1: "a", 2: "b" },
    fromSim: false,
  });
  // The symbol's Sim.* fields win over the order, and unchanged they are left to the core.
  const sim = probe([
    { key: "Sim.Pins", value: "1=b 2=a" },
    { key: "Sim.Name", value: "DIV" },
  ]);
  assert.deepEqual(kit.modelDefaults(sim, text).pins, { 1: "b", 2: "a" });
  const model = (name, pins) =>
    kit.placeRequest(form({ component: sim, model: { text, name, pins } })).model;
  assert.deepEqual(
    model("DIV", [
      ["1", "b"],
      ["2", "a"],
    ]),
    { spice: text },
  );
  assert.deepEqual(
    model("DIV", [
      ["1", "a"],
      ["2", "b"],
    ]),
    { spice: text, name: "DIV", pins: { 1: "a", 2: "b" } },
  );
}

function drawings() {
  const round = { x: 2, y: 3, diameter: 1 };
  assert.equal(
    kit.padShape(round, 10, "#abc"),
    '<rect x="-0.5" y="-0.5" width="1" height="1" rx="0.5" transform="translate(2 7) rotate(0)" fill="#abc"/>',
  );
  const shaped = {
    x: 2,
    y: 3,
    diameter: 4,
    outline: {
      shapes: [
        {
          points: [
            [0, 0],
            [1, 0],
            [1, 1],
          ],
          radius: 0.25,
        },
        {
          points: [
            [0, 0],
            [-1, 0],
          ],
          radius: 0.5,
        },
        { points: [[0, 1]], radius: 0.75 },
      ],
    },
  };
  const svg = kit.padShape(shaped, 10, "#abc");
  assert.match(svg, /<polygon points="2,7 3,7 3,6" fill="#abc" stroke="#abc" stroke-width="0.5"/);
  assert.match(svg, /<line x1="2" y1="7" x2="1" y2="7" stroke="#abc" stroke-width="1"/);
  assert.match(svg, /<circle cx="2" cy="6" r="0.75" fill="#abc"\/>/);
  assert.ok(!svg.includes("<rect"));
  // A slot 0.6 wide and 2 long, turned a quarter: its round ends are 0.7 above and below the centre.
  const slot = { x: 5, y: 4, oblong: { length: 2, rotation: 90 } };
  const line = kit.holeShape(slot, 0.6, 10, "#000");
  const ends = Object.fromEntries(
    [...line.matchAll(/ (x1|y1|x2|y2|stroke-width)="([^"]*)"/g)].map((m) => [m[1], Number(m[2])]),
  );
  assert.ok(Math.abs(ends.x1 - 5) < 1e-9 && Math.abs(ends.x2 - 5) < 1e-9);
  assert.ok(Math.abs(ends.y1 - 6.7) < 1e-9 && Math.abs(ends.y2 - 5.3) < 1e-9);
  assert.equal(ends["stroke-width"], 0.6);
  const pads = kit.padArt(
    [
      { name: "a", net: "n", x: 1, y: 1, diameter: 1 },
      { name: "<img onerror=x>", net: '"<b>', x: 1, y: 1, diameter: 1, layer: 2 },
      { name: "c", net: "n", x: 1, y: 1, diameter: 1, layer: 2, drill: 0.4, oblong: slot.oblong },
    ],
    10,
  );
  // Bottom copper first and in its own colour. A drilled pad is copper on both sides.
  assert.ok(pads.indexOf('data-pad="1"') < pads.indexOf('data-pad="0"'));
  assert.equal([...pads.matchAll(/class="bottom"/g)].length, 1);
  assert.match(pads, /bottom side[\s\S]*#85baff/);
  assert.match(pads, /data-pad="2"[\s\S]*<line [^>]*stroke="#101c20"/);
  assert.ok(!pads.includes("<img") && !pads.includes("<b>"));
  assert.match(pads, /&lt;img onerror=x&gt;/);
  const art = kit.symbolArt({
    strokes: [],
    pins: [{ number: "1", name: "<img src=x onerror=alert(1)>", x: 0, y: 0, bodyX: 5, bodyY: 0 }],
  });
  assert.ok(!art.includes("<img"));
  assert.match(art, />&lt;img src=x onerror=alert\(1\)&gt;</);
  assert.match(kit.explain("invalid token in field: name"), /letters, digits, _ and -/);
  assert.equal(kit.explain("something else"), "something else");
}

const hostile = "<img src=x onerror=alert(1)>";
const symbolText = `(kicad_symbol_lib (version 20231120) (generator "t")
  (symbol "Probe" (property "Reference" "J" (at 0 5 0)) (property "Value" "Probe" (at 0 -5 0))
    (symbol "Probe_1_1"
      (pin passive line (at -5.08 0 0) (length 2.54) (name "${hostile}") (number "1"))
      (pin passive line (at 5.08 0 180) (length 2.54) (name "B") (number "2"))))
  (symbol "Other" (property "Reference" "U" (at 0 5 0)) (property "Value" "Other" (at 0 -5 0))
    (symbol "Other_1_1" (pin passive line (at -5.08 0 0) (length 2.54) (name "A") (number "1")))))
`;
const footprintText = `(footprint "Probe_FP" (version 20240108) (generator "t") (layer "F.Cu") (attr smd)
  (pad "1" smd rect (at -1.5 0) (size 1 1.4) (layers "F.Cu" "F.Mask"))
  (pad "2" smd rect (at 1.5 0) (size 1 1.4) (layers "F.Cu" "F.Mask")))
`;

async function start(exe, args) {
  const child = spawn(exe, args, { windowsHide: true, stdio: ["ignore", "pipe", "inherit"] });
  const exited = once(child, "exit");
  const [url] = await Promise.race([
    once(createInterface({ input: child.stdout }), "line"),
    exited.then(() => {
      throw Error("Server stopped before it printed its URL");
    }),
  ]);
  const origin = new URL(url).origin,
    token = new URL(url).hash.slice(1);
  const post = async (tool, args, headers = {}) => {
    const response = await fetch(origin + "/api", {
      method: "POST",
      headers: {
        "Content-Type": "application/json",
        Origin: origin,
        "X-Studio-Token": token,
        ...headers,
      },
      body: JSON.stringify({ tool, arguments: args }),
    });
    return { status: response.status, body: await response.json() };
  };
  const call = async (tool, args) => {
    const { status, body } = await post(tool, args);
    assert.equal(status, 200, `${tool} ${args.action}: ${body.error}`);
    return body;
  };
  const stop = async () => {
    child.kill();
    await exited;
  };
  return { origin, post, call, stop };
}

async function server(exe, out) {
  fs.mkdirSync(out, { recursive: true });
  const workspace = fs.mkdtempSync(path.join(out, "studio-component-"));
  const live = await start(exe, ["--root", workspace]);
  try {
    const { origin, post, call } = live;
    const page = await (await fetch(origin + "/")).text();
    for (const part of ["placeDialog", "function placeRequest", "function placeNow"])
      assert.ok(page.includes(part), part);
    const importing = { action: "import", symbolLibrary: symbolText, footprint: footprintText };
    assert.equal((await post("component", importing, { "X-Studio-Token": "0" })).status, 401);
    assert.equal((await post("component", importing, { Origin: "http://127.0.0.1:1" })).status, 401);
    // Only what the dialog needs, and only text: no file is ever named.
    for (const args of [
      { action: "export", component: {} },
      { action: "template", kind: "resistor" },
      { action: "import", libraryPath: "a.kicad_sym" },
      { action: "import", footprintPath: "a.kicad_mod" },
      { action: "check", path: "a.json" },
    ])
      assert.notEqual((await post("component", args)).status, 200, JSON.stringify(args));

    const imported = await call("component", importing);
    assert.deepEqual(imported.symbols, ["Probe", "Other"]);
    const component = imported.component;
    assert.equal(component.symbol.pins[0].name, hostile);
    const other = await call("component", { ...importing, symbol: "Other" });
    assert.equal(other.component.name, "Other");
    assert.equal((await call("component", { action: "check", component })).valid, true);

    // The previews of the dialog.
    const drawn = await call("eda", {
      action: "create",
      id: "preview",
      design: kit.previewDesign(component),
    });
    const symbol = (await call("editor", { action: "view", project: drawn.project })).layout.symbols
      .preview;
    assert.equal(symbol.pins.length, 2);
    const placed = await call("eda", {
      action: "create",
      id: "preview",
      design: kit.previewDesign(component, true),
    });
    const board = (await call("routing", { action: "view", project: placed.project })).board;
    assert.deepEqual(
      board.pads.map((p) => p.name),
      ["P1.1", "P1.2"],
    );
    assert.match(kit.footprintArt(board), /^<svg viewBox="[-\d. ]+"/);

    // Shared project: the live "place" with the dialog's request, one revision, one undo.
    const before = await call("live", { action: "read" });
    const request = kit.placeRequest(
      form({
        revision: before.revision,
        component,
        nets: [
          ["1", "mid"],
          ["2", kit.noConnect],
        ],
        name: "J9",
        library: kit.identifier(component.name),
      }),
    );
    const proposal = await call("live", request);
    assert.equal(proposal.valid, true, kit.findingLines(proposal.report));
    assert.equal((await call("live", { action: "read" })).revision, before.revision);
    const apply = { action: "apply", expectedRevision: before.revision, changes: proposal.changes };
    const after = await call("live", apply);
    assert.equal(after.revision, before.revision + 1);
    assert.ok(after.design.board.traces.length > before.design.board.traces.length, "routed");
    const undone = await call("live", { action: "undo", expectedRevision: after.revision });
    assert.deepEqual(undone.design, before.design);

    // A refused part keeps the project and names the finding.
    const open = await call("live", {
      ...request,
      expectedRevision: undone.revision,
      part: { ...request.part, noConnect: undefined },
    });
    assert.equal(open.valid, false);
    assert.match(kit.findingLines(open.report), /unconnected pin/);

    // A local project places through the eda action, also with a route.
    const demo = await call("studio", { action: "demo" });
    const local = await call("eda", {
      ...request,
      expectedRevision: demo.revision,
      project: demo.project,
    });
    assert.equal(local.valid, true, kit.findingLines(local.report));
    assert.ok(local.changes.some((c) => c.collection === "traces"));
    const next = await call("eda", {
      action: "apply",
      project: demo.project,
      expectedRevision: demo.revision,
      changes: local.changes,
    });
    assert.equal(next.revision, demo.revision + 1);
  } finally {
    await live.stop();
    fs.rmSync(workspace, { recursive: true, force: true });
  }
}

(async () => {
  requests();
  models();
  drawings();
  assert.ok(process.argv[2], "Pass the built openscad-eda-studio");
  await server(process.argv[2], process.argv[3] || os.tmpdir());
  console.log("PASS studio component dialog");
})().catch((error) => {
  console.error(error);
  process.exitCode = 1;
});
