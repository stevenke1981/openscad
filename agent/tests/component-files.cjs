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
  return part;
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

function checkWithKicad(part) {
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
  for (const [library, name] of [["Resistor_SMD", "R_0805_2012Metric"], ["Package_TO_SOT_THT", "TO-92_Inline"],
    ["Package_SO", "SOIC-8_3.9x4.9mm_P1.27mm"], ["Connector_USB", "USB_C_Receptacle_GCT_USB4085"],
    ["Package_TO_SOT_SMD", "SOT-223-3_TabPin2"], ["Package_DFN_QFN", "QFN-16-1EP_3x3mm_P0.5mm_EP1.75x1.75mm"]]) {
    const file = path.join(share, "footprints", library + ".pretty", name + ".kicad_mod");
    if (!fs.existsSync(file)) continue;
    const text = fs.readFileSync(file, "utf8");
    const short = library + "_" + report.footprints.length;
    const land = component({action: "import", footprint: text}).component;
    fs.writeFileSync(path.join(root, short + "-a.kicad_mod"), text);
    // Pin-to-pad matching belongs to a whole part. Give the symbol one pin for every pad number.
    land.symbol.pins = [...new Set(land.land.pads.map(pad => pad.number).filter(Boolean))].map((number, i) => ({
      ...part.symbol.pins[0], number, y: i * 2.54}));
    component({action: "export", component: land, output: short + "-b"});
    assert.equal(source(resave("fp", short + "-b.kicad_mod", short + "-b.out")),
      source(resave("fp", short + "-a.kicad_mod", short + "-a.out")), name);
    report.footprints.push(name);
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
  const part = publish();
  const report = kicad ? checkWithKicad(part) : {kicad: "NOT_RUN"};
  console.log(JSON.stringify({published: true, ...report}, null, 1));
} finally {
  fs.rmSync(top, {recursive: true, force: true});
}
