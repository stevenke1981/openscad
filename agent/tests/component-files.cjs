"use strict";
// Publish KiCad component files through the CLI and MCP. With kicad-cli, let KiCad itself read them.
// node component-files.cjs <openscad-agent> [kicad-cli]
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const {spawnSync} = require("node:child_process");

const [, , exe, kicad] = process.argv;
assert.ok(exe, "component-files.cjs <openscad-agent> [kicad-cli]");
const top = fs.mkdtempSync(path.join(os.tmpdir(), "component-files-"));
const root = path.join(top, "cli"), other = path.join(top, "mcp");
fs.mkdirSync(root);
fs.mkdirSync(other);
const read = (dir, name) => fs.readFileSync(path.join(dir, name), "utf8");

function call(file, args, input, rc = 0) {
  const proc = spawnSync(file, args, {input, encoding: "utf8", windowsHide: true, timeout: 60000,
    maxBuffer: 32 * 1024 * 1024, cwd: root});
  if (proc.error) throw proc.error;
  assert.equal(proc.status, rc, `${path.basename(file)} ${args.join(" ")}\n${proc.stderr}${proc.stdout}`.slice(0, 1500));
  return rc === 1 ? proc.stderr : proc.stdout;
}
function component(request, rc = 0) {
  const out = call(exe, ["--root", root, "component", "--input", "-"], JSON.stringify(request), rc);
  return rc === 1 ? out : JSON.parse(out);
}

function publish() {
  const part = component({action: "template", kind: "resistor", name: "R_Shunt", output: "shunt.json"}).component;
  const shown = component({action: "export", component: part});
  const saved = component({action: "export", path: "shunt.json", output: "R_Shunt"});
  assert.deepEqual(saved.files, ["R_Shunt.kicad_sym", "R_Shunt.kicad_mod"]);
  assert.equal(read(root, "R_Shunt.kicad_sym"), shown.symbolLibrary);
  assert.equal(read(root, "R_Shunt.kicad_mod"), shown.footprint);
  assert.deepEqual(component({action: "import", libraryPath: "R_Shunt.kicad_sym",
    footprintPath: "R_Shunt.kicad_mod"}).component, part);

  // Existing files are never replaced, and a broken part writes nothing.
  component({action: "export", component: part, output: "R_Shunt"}, 1);
  assert.equal(read(root, "R_Shunt.kicad_sym"), shown.symbolLibrary);
  const broken = structuredClone(part);
  broken.symbol.pins[1].number = "1";
  assert.equal(component({action: "check", component: broken}, 3).valid, false);
  assert.match(component({action: "export", component: broken, output: "broken"}, 1), /duplicate_pin/);
  assert.ok(!fs.existsSync(path.join(root, "broken.kicad_sym")));
  assert.match(component({action: "import", libraryPath: "../R_Shunt.kicad_sym"}, 1), /flat ASCII filename/);

  const requests = [
    {id: 1, method: "initialize", params: {protocolVersion: "2025-11-25", capabilities: {}}},
    {method: "notifications/initialized", params: {}},
    {id: 2, method: "tools/call", params: {name: "component",
      arguments: {action: "export", component: part, output: "R_Shunt"}}}];
  const replies = call(exe, ["--root", other, "mcp"],
    requests.map(r => JSON.stringify({jsonrpc: "2.0", ...r})).join("\n") + "\n").trim().split(/\r?\n/).map(JSON.parse);
  assert.deepEqual(replies.find(r => r.id === 2).result.structuredContent, saved);
  for (const name of saved.files) assert.equal(read(other, name), read(root, name));
  placeOnBoard("shunt", {1: "mid", 2: "0"}, [20, 24]);
  return part;
}

// A component file goes into the routed divider, gets its traces and ends in the fabrication files.
function placeOnBoard(name, connect, at, noConnect = []) {
  const eda = (request, rc = 0) => {
    const out = call(exe, ["--root", root, "eda", "--input", "-"], JSON.stringify(request), rc);
    return rc === 1 ? out : JSON.parse(out);
  };
  const design = JSON.parse(fs.readFileSync(path.join(__dirname, "../examples/eda-create.json"), "utf8")).design;
  const base = `${name}-base.json`, done = `${name}-done.json`;
  eda({action: "create", id: "divider", design, output: base});
  const request = {action: "place", path: base, expectedRevision: 0, componentPath: `${name}.json`, id: name,
    height: 1.8, part: {id: "x1", sheet: "main", name: "X1", excludeFromSim: true, noConnect}, connect,
    placement: {x: at[0], y: at[1]}};
  const open = eda(request, 3);  // without traces the pads are not connected
  assert.ok(open.report.drc.violations.some(v => v.type === "disconnected_net"));
  const placed = eda({...request, route: {grid: 0.5, width: 0.4}});
  eda({action: "apply", path: base, expectedRevision: 0, changes: placed.changes, output: done});
  assert.deepEqual(eda({action: "solve", path: done}).excluded, ["X1"]);
  const {files} = eda({action: "manufacture", path: done, output: `${name}-board`});
  const bom = read(root, files.find(f => /bom/i.test(f)));
  assert.match(bom, /"X1"/);
  return files.map(f => read(root, f)).join("\n");
}

// Let KiCad load a file and save it again in its current format.
function resave(kind, name, out) {
  const dir = path.join(top, out);
  if (kind === "sym") call(kicad, ["sym", "upgrade", "--force", "-o", dir, path.join(root, name)]);
  else {
    const library = path.join(top, out + "-in.pretty");
    fs.mkdirSync(library);
    fs.copyFileSync(path.join(root, name), path.join(library, name));
    call(kicad, ["fp", "upgrade", "--force", "-o", dir, library]);
    return fs.readFileSync(path.join(dir, name), "utf8");
  }
  return fs.readFileSync(dir, "utf8");
}

function plot(kind, name, label) {
  const dir = path.join(top, label);
  fs.mkdirSync(dir);
  if (kind === "sym") call(kicad, ["sym", "export", "svg", "-o", dir, path.join(root, name)]);
  else {
    const library = path.join(top, label + "-in.pretty");
    fs.mkdirSync(library);
    fs.copyFileSync(path.join(root, name), path.join(library, name));
    call(kicad, ["fp", "export", "svg", "-o", dir, library]);
  }
  const files = fs.readdirSync(dir).filter(file => file.endsWith(".svg"));
  assert.ok(files.length > 0, "KiCad drew nothing for " + name);
  const svg = fs.readFileSync(path.join(dir, files[0]), "utf8");
  assert.ok((svg.match(/<(path|circle|rect|polyline)\b/g) ?? []).length >= 3, "empty drawing for " + name);
}

function checkWithKicad() {
  const report = {version: call(kicad, ["version"]).trim(), templates: [], symbols: [], footprints: []};
  for (const kind of ["resistor", "header"]) {
    const name = "Part_" + kind;
    component({action: "export", output: name,
      component: component({action: "template", kind, name}).component});
    const again = component({action: "import", symbolLibrary: resave("sym", name + ".kicad_sym", name + ".kicad_sym"),
      footprint: resave("fp", name + ".kicad_mod", name + "-fp")}).component;
    const mine = component({action: "import", libraryPath: name + ".kicad_sym", footprintPath: name + ".kicad_mod"}).component;
    for (const field of ["name", "reference", "value", "footprint", "datasheet", "description", "keywords"])
      assert.equal(again[field], mine[field], field);
    for (const field of ["pins", "graphics"])
      assert.deepEqual(plain(again.symbol[field]), plain(mine.symbol[field]), `${kind} symbol ${field}`);
    for (const field of ["pads", "graphics"])
      assert.deepEqual(plain(again.land[field]), plain(mine.land[field]), `${kind} land ${field}`);
    assert.equal(again.land.attribute, mine.land.attribute);
    plot("sym", name + ".kicad_sym", name + "-svg");
    plot("fp", name + ".kicad_mod", name + "-fp-svg");
    report.templates.push(kind);
  }

  // Open and save parts of KiCad's own libraries. After KiCad normalizes the original and our copy,
  // both files must be equal, so nothing was lost or changed.
  const share = path.join(path.dirname(path.dirname(kicad)), "share", "kicad");
  // KiCad invents a new uuid for every item without one. agent-component checks that existing ones stay.
  const source = text => text.replace(/\(generator(_version)? "[^"]*"\)/g, "")
    .replace(/\(uuid "[^"]*"\)/g, "(uuid)").replace(/^\(footprint "[^"]*"/, "(footprint");
  // Units and body styles, pin alternates, bezier, text boxes, colours, justification, power parts.
  for (const [library, symbol] of [["Timer", "NE555D"], ["4xxx", "4001"], ["4xxx", "4007UB"],
    ["Analog_ADC", "AD7380-4"], ["Analog_ADC", "AD574A"], ["Auxiliary_Items", "Battery"],
    ["Auxiliary_Items", "Antenna_External"], ["Driver_Motor", "MP6536DU"], ["4xxx_IEEE", "40106"],
    ["74xGxx", "74LVC1G123"], ["power", "+10V"]]) {
    const file = path.join(share, "symbols", library + ".kicad_sym");
    if (!fs.existsSync(file)) continue;
    const text = fs.readFileSync(file, "utf8");
    const label = `${library}-${report.symbols.length}`;
    fs.writeFileSync(path.join(root, label + "-a.kicad_sym"), text);
    const doc = component({action: "import", libraryPath: label + "-a.kicad_sym", symbol}).component;
    component({action: "export", component: {...doc, land: {...doc.land, pads: []}}, libraryPath: label + "-a.kicad_sym",
      output: label + "-b"});
    assert.notEqual(read(root, label + "-b.kicad_sym"), text, "the symbol was not rewritten");
    assert.equal(source(resave("sym", label + "-b.kicad_sym", label + "-b.out.kicad_sym")),
      source(resave("sym", label + "-a.kicad_sym", label + "-a.out.kicad_sym")), label);
    report.symbols.push(`${library}:${symbol}`);
  }
  // Files of KiCad 6 and 7, written by hand. KiCad must read the original and our copy alike.
  const font = "(effects (font (size 1.27 1.27))";
  fs.writeFileSync(path.join(root, "old-a.kicad_sym"), `(kicad_symbol_lib (version 20220914) (generator kicad_symbol_editor)
  (symbol "Old" (pin_numbers hide) (pin_names (offset 0) hide) (in_bom yes) (on_board yes)
    (property "Reference" "J" (at 0 5 0) ${font}))
    (property "Value" "Old" (at 0 -5 0) ${font}))
    (property "Footprint" "" (at 0 0 0) ${font} hide))
    (property "Datasheet" "~" (at 0 0 0) ${font} hide))
    (property "ki_keywords" "old" (at 0 0 0) ${font} hide))
    (property "ki_description" "From KiCad 7" (at 0 0 0) ${font} hide))
    (symbol "Old_1_1"
      (rectangle (start -1 2) (end 1 -2) (stroke (width 0.254) (type default)) (fill (type background)))
      (pin passive line (at -3.81 0 0) (length 2.54) hide (name "A" ${font})) (number "1" ${font}))))))
`);
  fs.writeFileSync(path.join(root, "old-a.kicad_mod"), `(footprint "Old" locked (version 20211014) (generator pcbnew) (layer "F.Cu")
  (attr smd)
  (fp_text reference "REF**" (at 0 -2) (layer "F.SilkS") (effects (font (size 1 1) (thickness 0.15))))
  (fp_text value "Old" (at 0 2) (layer "F.Fab") hide (effects (font (size 1 1) (thickness 0.15))))
  (fp_line (start -1 -1) (end 1 -1) (layer "F.SilkS") (width 0.12))
  (fp_circle (center 0 0) (end 1 0) (layer "F.Fab") (width 0.1) (fill solid))
  (pad "1" smd rect locked (at 0 0) (size 1 1) (layers "F.Cu" "F.Paste" "F.Mask")))
`);
  const old = component({action: "import", libraryPath: "old-a.kicad_sym", footprintPath: "old-a.kicad_mod"}).component;
  assert.equal(old.description, "From KiCad 7");
  assert.match(component({action: "export", component: old, libraryPath: "old-a.kicad_sym"}, 1), /older than KiCad 8/);
  component({action: "export", component: old, output: "old-b"});
  const both = ["a", "b"].map(copy => component({action: "import",
    symbolLibrary: resave("sym", `old-${copy}.kicad_sym`, `old-${copy}.out.kicad_sym`),
    footprint: resave("fp", `old-${copy}.kicad_mod`, `old-${copy}-fp`)}).component);
  assert.equal(both[1].description, "From KiCad 7");
  for (const field of ["reference", "value", "footprint", "datasheet", "description", "keywords"])
    assert.equal(both[1][field], both[0][field], "old " + field);
  for (const field of ["pins", "graphics"]) assert.deepEqual(plain(both[1].symbol[field]), plain(both[0].symbol[field]));
  for (const field of ["pads", "graphics", "properties"]) assert.deepEqual(plain(both[1].land[field]), plain(both[0].land[field]));
  const locks = doc => JSON.stringify(doc.land).split("(locked yes)").length - 1;
  assert.equal(locks(both[1]), locks(both[0]), "locked items");
  report.old = {locked: locks(both[1])};

  for (const [library, name] of [["Resistor_SMD", "R_0805_2012Metric"], ["Package_TO_SOT_THT", "TO-92_Inline"],
    ["Package_SO", "SOIC-8_3.9x4.9mm_P1.27mm"], ["Connector_USB", "USB_C_Receptacle_GCT_USB4085"],
    ["Package_TO_SOT_SMD", "SOT-223-3_TabPin2"], ["Package_DFN_QFN", "QFN-16-1EP_3x3mm_P0.5mm_EP1.75x1.75mm"]]) {
    const file = path.join(share, "footprints", library + ".pretty", name + ".kicad_mod");
    if (!fs.existsSync(file)) continue;
    const text = fs.readFileSync(file, "utf8");
    const short = library + "_" + report.footprints.length;
    const land = component({action: "import", footprint: text}).component;
    fs.writeFileSync(path.join(root, short + "-a.kicad_mod"), text);
    component({action: "export", component: land, output: short + "-b"});
    assert.equal(source(resave("fp", short + "-b.kicad_mod", short + "-b.out")),
      source(resave("fp", short + "-a.kicad_mod", short + "-a.out")), name);
    report.footprints.push(name);
  }
  // KiCad's own timer with its package goes through the board to rounded pads in the Gerber file.
  const timer = ["symbols/Timer.kicad_sym", "footprints/Package_SO.pretty/SOIC-8_3.9x4.9mm_P1.27mm.kicad_mod"]
    .map(file => path.join(share, file));
  if (timer.every(file => fs.existsSync(file))) {
    component({action: "import", symbolLibrary: fs.readFileSync(timer[0], "utf8"), symbol: "NE555D",
      footprint: fs.readFileSync(timer[1], "utf8"), output: "timer.json"});
    assert.match(placeOnBoard("timer", {1: "0", 4: "vin", 8: "vin"}, [22, 25], ["2", "3", "5", "6", "7"]), /%AMPAD/);
    report.placed = "NE555D";
  }
  assert.ok(report.symbols.length >= 8 && report.footprints.length >= 4,
    "KiCad's own libraries were not found or not readable: " + JSON.stringify(report));
  return report;
}
// Compare what the editor models. KiCad may add default children that land in extra.
// KiCad sorts the items. "~" is KiCad's older spelling of an empty pin name.
const plain = items => items.map(({extra, ...item}) => item.name === "~" ? {...item, name: ""} : item)
  .sort((a, b) => JSON.stringify(a, Object.keys(a).sort()).localeCompare(JSON.stringify(b, Object.keys(b).sort())));

try {
  publish();
  const report = kicad ? checkWithKicad() : {kicad: "NOT_RUN"};
  console.log(JSON.stringify({published: true, ...report}, null, 1));
} finally {
  fs.rmSync(top, {recursive: true, force: true});
}
