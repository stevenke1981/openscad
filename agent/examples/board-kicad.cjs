// Write the finished project as a KiCad board and the order list, for an independent check.
// node board-kicad.cjs <design> <directory made by build-board.cjs>
const fs = require("node:fs");
const path = require("node:path");
const assert = require("node:assert/strict");
const design = require(path.resolve(process.argv[2]));
const root = path.resolve(process.argv[3]);
const project = JSON.parse(fs.readFileSync(path.join(root, "project.json"), "utf8"));
const report = JSON.parse(fs.readFileSync(path.join(root, "report.json"), "utf8"));
assert(report.valid && report.drc.valid, "The project has open violations");
const {assembly} = report;
const q = text => JSON.stringify(String(text));
const n = value => String(+(+value).toFixed(6));
const netName = net => net === "0" ? "GND" : net;

function parse(text) {
  const stack = [[]];
  for (const token of text.match(/"(?:[^"\\]|\\.)*"|[()]|[^\s()"]+/g)) {
    if (token === "(") stack.push([]);
    else if (token === ")") { const list = stack.pop(); stack.at(-1).push(list); }
    else stack.at(-1).push(token);
  }
  assert.equal(stack.length, 1);
  return stack[0][0];
}
const write = node => Array.isArray(node) ? "(" + node.map(write).join(" ") + ")" : node;
const child = (node, key) => node.find(c => Array.isArray(c) && c[0] === key);

const y = value => n(assembly.height - value);
const out = [`(kicad_pcb (version 20260206) (generator "openscad_agent") (generator_version "10.0")
(general (thickness ${assembly.thickness}) (legacy_teardrops no)) (paper "A4")
(layers (0 "F.Cu" signal) (4 "In1.Cu" power) (6 "In2.Cu" power) (2 "B.Cu" signal) (9 "F.Adhes" user) (11 "B.Adhes" user)
(13 "F.Paste" user) (15 "B.Paste" user) (5 "F.SilkS" user) (7 "B.SilkS" user) (1 "F.Mask" user) (3 "B.Mask" user) (17 "Dwgs.User" user)
(19 "Cmts.User" user) (25 "Edge.Cuts" user) (27 "Margin" user) (31 "F.CrtYd" user) (29 "B.CrtYd" user) (35 "F.Fab" user) (33 "B.Fab" user))
(setup (pad_to_mask_clearance 0.05) (allow_soldermask_bridges_in_footprints no))`];
const files = new Map(design.parts.map(p => [p.lib, design.library[p.lib].land]));
for (const p of design.parts) {
  const land = files.get(p.lib);
  const node = parse(fs.readFileSync(path.join(root, land.name.replace(/[.,]/g, "_") + ".kicad_mod"), "utf8"));
  node[1] = q(land.library + ":" + land.name);
  const body = node.filter(c => !(Array.isArray(c) && ["version", "generator", "generator_version", "zone"].includes(c[0])) &&
    !(design.library[p.lib].dropHoles && c[0] === "pad" && c[2] === "thru_hole"));
  const text = ["R", "C", "LED"].includes(p.lib) ? "0.8" : "0.9";
  for (const c of body) {
    if (!Array.isArray(c)) continue;
    const turn = item => { const at = child(item, "at"); at[3] = n((+(at[3] ?? 0) + p.rotation) % 360); };
    if (c[0] === "pad") {
      turn(c);
      const number = JSON.parse(c[1]);
      const net = p.nets[number];
      if (net !== undefined) c.push(["net", q(netName(net))]);
      else if (number) c.push(["net", q(`unconnected-(${p.ref}-Pad${number})`)]);
    } else if (c[0] === "property" || c[0] === "fp_text") {
      turn(c);
      if (c[1] === '"Reference"') {
        c[2] = q(p.ref);
        if (p.lib === "HOLE" || design.refs?.[p.ref] === null) child(c, "layer")[1] = '"F.Fab"';
        const moved = design.refs?.[p.ref];
        if (moved) {
          // Back into the frame of the footprint, where Y points down.
          const a = p.rotation * Math.PI / 180, dx = moved[0] - p.x, dy = moved[1] - p.y;
          const at = [dx * Math.cos(a) + dy * Math.sin(a), -(dy * Math.cos(a) - dx * Math.sin(a))].map(n);
          child(c, "at").splice(1, 3, ...at, "0");
        }
        const font = child(child(c, "effects"), "font");
        child(font, "size").splice(1, 2, text, text);
        child(font, "thickness")[1] = "0.12";
      }
      if (c[1] === '"Value"') c[2] = q(design.show(p));
    }
  }
  if (design.models?.[p.ref]) {
    const [file, offset, turn] = design.models?.[p.ref], model = child(body, "model");
    model[1] = q("${KICAD10_3DMODEL_DIR}/" + file);
    child(child(model, "offset"), "xyz").splice(1, 3, ...offset.map(String));
    if (turn) child(child(model, "rotate"), "xyz").splice(1, 3, ...turn.map(String));
  }
  if (design.boxes?.[p.lib]) child(body, "model")[1] = q("${KIPRJMOD}/" + p.lib + ".wrl");
  const at = body.indexOf(child(body, "layer")) + 1;
  body.splice(at, 0, ["at", n(p.x), y(p.y), n(p.rotation)]);
  out.push(write(body));
}
const layers = ["F.Cu", "In1.Cu", "In2.Cu", "B.Cu"];
for (const t of assembly.traces) t.points.slice(1).forEach(([bx, by], i) => out.push(
  `(segment (start ${n(t.points[i][0])} ${y(t.points[i][1])}) (end ${n(bx)} ${y(by)}) (width ${t.width}) (layer "${layers[(t.layer ?? 1) - 1]}") (net ${q(netName(t.net))}))`));
for (const v of assembly.vias) out.push(
  `(via (at ${n(v.x)} ${y(v.y)}) (size ${v.diameter}) (drill ${v.drill}) (layers "F.Cu" "B.Cu") (net ${q(netName(v.net))}))`);
const {width: w, height: h} = assembly;
for (const p of assembly.planes) {
  const e = p.clearance, [x1, y1, x2, y2] = design.planeArea ?? [e, e, w - e, h - e];
  out.push(`(zone (net ${q(netName(p.net))}) (layer "${layers[p.layer - 1]}") (hatch edge 0.5) (connect_pads (clearance ${e})) (min_thickness 0.2)
(fill yes (thermal_gap 0.3) (thermal_bridge_width 0.5)) (polygon (pts (xy ${x1} ${y(y1)}) (xy ${x2} ${y(y1)}) (xy ${x2} ${y(y2)}) (xy ${x1} ${y(y2)}))))`);
}
out.push(`(gr_rect (start 0 0) (end ${w} ${h}) (stroke (width 0.1) (type solid)) (fill no) (layer "Edge.Cuts"))`);
for (const [x1, y1, x2, y2] of design.lines ?? []) out.push(
  `(gr_line (start ${x1} ${y(y1)}) (end ${x2} ${y(y2)}) (stroke (width 0.3) (type dash)) (layer "F.SilkS"))`);
// VRML counts in tenths of an inch.
for (const [lib, boxes] of Object.entries(design.boxes ?? {})) fs.writeFileSync(path.join(root, lib + ".wrl"), ["#VRML V2.0 utf8",
  ...boxes.map(([x1, y1, x2, y2, z1, z2, color]) => `Transform { translation ${[x1 + x2, -y1 - y2, z1 + z2].map(v => n(v / 5.08)).join(" ")} children Shape {
 appearance Appearance { material Material { diffuseColor ${color} } } geometry Box { size ${[x2 - x1, y2 - y1, z2 - z1].map(v => n(v / 2.54)).join(" ")} } } }`)].join("\n") + "\n");
if (design.kicadDru) fs.writeFileSync(path.join(root, design.name + ".kicad_dru"), design.kicadDru);
for (const [text, x, yy, size, justify] of design.labels) out.push(
  `(gr_text ${q(text)} (at ${n(x)} ${y(yy)}) (layer "F.SilkS") (effects (font (size ${size} ${size}) (thickness ${+(size * 0.15).toFixed(3)}))${justify ? ` (justify ${justify})` : ""}))`);
out.push(")");
fs.writeFileSync(path.join(root, design.name + ".kicad_pcb"), out.join("\n") + "\n");
const {minTrace, minDrill, minAnnular, minVia, minEdge, minHoleGap} = assembly.rules;
fs.writeFileSync(path.join(root, design.name + ".kicad_pro"), JSON.stringify({meta: {filename: design.name + ".kicad_pro", version: 3},
  board: {design_settings: {rules: {min_clearance: assembly.clearance, min_track_width: minTrace, min_through_hole_diameter: minDrill,
    min_via_annular_width: minAnnular, min_via_diameter: minVia, min_copper_edge_clearance: minEdge, min_hole_to_hole: minHoleGap,
    min_hole_clearance: 0.15, ...design.kicadRules}}},
  net_settings: {meta: {version: 4}, classes: [{name: "Default", clearance: assembly.clearance, track_width: 0.2, via_diameter: 0.6, via_drill: 0.3}]}}, null, 1) + "\n");

const rows = new Map();
for (const p of design.parts) {
  if (p.bom === false) continue;
  const o = design.order(p);
  assert(o, "No order number for " + p.ref);
  const package_ = design.library[p.lib].land.name, key = o.lcsc + package_ + design.show(p);
  if (!rows.has(key)) rows.set(key, {refs: [], value: design.show(p), package_, ...o, use: []});
  rows.get(key).refs.push(p.ref);
  if (!rows.get(key).use.includes(p.use)) rows.get(key).use.push(p.use);
}
for (const extra of design.extras ?? []) rows.set(extra, extra);
const cell = v => `"${String(v).replaceAll('"', '""')}"`;
fs.writeFileSync(path.join(root, "bom.csv"), ["Reference,Qty,Value,Footprint,Manufacturer,MPN,LCSC,Use",
  ...[...rows.values()].map(r => [r.refs.join(" "), r.refs.length, r.value, r.package_, r.maker, r.mpn, r.lcsc, r.use.join("; ")].map(cell).join(","))].join("\n") + "\n");
console.log(rows.size, "order lines");
