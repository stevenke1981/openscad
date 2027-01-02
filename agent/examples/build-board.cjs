// Build a board from a design file such as ch341a-design.cjs with the EDA agent in a fresh directory.
// node build-board.cjs <design> <agent> <new directory> <KiCad share directory>
const fs = require("node:fs");
const path = require("node:path");
const {spawnSync} = require("node:child_process");
const assert = require("node:assert/strict");
const [, , source, cli, target, share] = process.argv;
assert(source && cli && target && share, "node build-board.cjs <design> <agent> <new directory> <KiCad share directory>");
const design = require(path.resolve(source));
const root = path.resolve(target);
fs.mkdirSync(root);
const save = (name, data) => fs.writeFileSync(path.join(root, name),
  typeof data === "string" ? data : JSON.stringify(data, null, 1) + "\n", {flag: "wx"});
function call(tool, args, allow = [0]) {
  const p = spawnSync(cli, ["--root", root, tool, "--input", "-"],
    {windowsHide: true, timeout: 300000, maxBuffer: 64 * 1024 * 1024, encoding: "utf8", input: JSON.stringify(args)});
  if (p.error) throw p.error;
  assert(allow.includes(p.status), `${tool} ${args.action ?? ""} ${p.status}: ${p.stderr.slice(0, 1500)} ${p.stdout.slice(0, 1500)}`);
  return JSON.parse(p.stdout);
}

// KiCad libraries can exceed the 1 MiB input limit, so keep only the symbols in use.
function symbolBlock(text, name) {
  const start = text.indexOf(`(symbol "${name}"`);
  assert(start >= 0, "No symbol " + name);
  for (let i = start, depth = 0, quoted = false; i < text.length; i++) {
    if (quoted) {
      if (text[i] === "\\") i++;
      else if (text[i] === '"') quoted = false;
    } else if (text[i] === '"') quoted = true;
    else if (text[i] === "(") depth++;
    else if (text[i] === ")" && --depth === 0) return text.slice(start, i + 1);
  }
  throw new Error("Unfinished symbol " + name);
}

function readLibrary() {
  return Object.entries(design.library).map(([id, part]) => {
    const symbols = "sym_" + id + ".kicad_sym", land = part.land.name.replace(/[.,]/g, "_") + ".kicad_mod";
    const text = fs.readFileSync(path.join(share, "symbols", part.symbol.library + ".kicad_sym"), "utf8");
    // A symbol that extends another has the pins of its parent, which is what the editor imports.
    const own = symbolBlock(text, part.symbol.name), name = part.symbol.parent ?? part.symbol.name;
    assert.equal(own.match(/\(extends "([^"]+)"/)?.[1], part.symbol.parent);
    save(symbols, text.slice(0, text.indexOf("(symbol ")) + symbolBlock(text, name) + "\n)\n");
    if (!fs.existsSync(path.join(root, land)))
      fs.copyFileSync(path.join(share, `footprints/${part.land.library}.pretty/${part.land.name}.kicad_mod`), path.join(root, land));
    const read = call("component", {action: "import", libraryPath: symbols, symbol: name, footprintPath: land});
    read.component.name = read.component.value = part.name ?? part.symbol.name;
    // A part without a KiCad symbol borrows one with the same number of pins.
    for (const pin of read.component.symbol.pins) Object.assign(pin, part.pins?.[pin.number]);
    if (part.dropHoles) read.component.land.pads = read.component.land.pads.filter(pad => pad.type !== "thru_hole");
    if (part.courtyard) {
      const [x1, y1, x2, y2] = part.courtyard, {graphics} = read.component.land;
      read.component.land.graphics = [...graphics.filter(g => g.layer !== "F.CrtYd"),
        {kind: "rect", x1, y1, x2, y2, layer: "F.CrtYd", strokeWidth: 0.05, strokeType: "solid", fill: false, extra: []}];
    }
    return {id, component: read.component, height: part.height};
  });
}

function schematic(library) {
  const junctions = new Map(), wires = [], parts = [], placements = [];
  for (const p of design.parts) {
    const id = p.ref.toLowerCase();
    const pins = new Set(library.find(l => l.id === p.lib).component.symbol.pins.map(pin => pin.number));
    for (const pin of pins) assert(p.nets[pin] !== undefined || p.open?.includes(pin), `${p.ref}.${pin} has no net`);
    const type = p.lib === "R" || p.lib === "C" ? p.lib : "U";
    parts.push({id, sheet: "main", name: p.ref, type, component: p.lib, value: p.value,
      ...(type === "U" ? {excludeFromSim: true, ...(p.open ? {noConnect: p.open} : {})} : {})});
    for (const [pin, net] of Object.entries(p.nets)) {
      if (!junctions.has(net)) junctions.set(net, {id: "n_" + net.toLowerCase(), sheet: "main", name: net});
      wires.push({id: `w_${id}_${pin}`.toLowerCase(), sheet: "main", from: `pin:${id}.${pin}`, to: "junction:" + junctions.get(net).id});
    }
    placements.push({id: "p_" + id, part: id, footprint: "", x: p.x, y: p.y, rotation: p.rotation,
      ...(p.overhang ? {overhang: true} : {})});
  }
  for (const p of placements) delete p.footprint;
  return {sheets: [{id: "main"}], library, parts, junctions: [...junctions.values()], wires,
    board: {...design.board, placements, traces: design.traces, vias: design.vias,
      planes: design.planeNets.map((net, i) => ({id: "plane" + i, net, layer: 2 + i, clearance: 0.3}))},
    netClasses: design.classes};
}

const design0 = schematic(readLibrary());
save("input.json", design0);
let project = call("eda", {action: "create", id: design.name, design: design0}, [0, 3]);
project = project.project ?? project;
save("placed.json", project);

const inspect = () => call("eda", {action: "inspect", project}, [0, 3]);
const apply = changes => {
  const r = call("eda", {action: "preview", project, expectedRevision: project.revision, changes}, [0, 3]);
  return r;
};

// Pads on the board as rectangles. Only right angles are used.
function surfaces() {
  const list = [];
  for (const p of design.parts) {
    const land = design0.library.find(l => l.id === p.lib).component.land;
    for (const pad of land.pads) {
      const a = p.rotation * Math.PI / 180, c = Math.round(Math.cos(a)), s = Math.round(Math.sin(a));
      const turned = (p.rotation + (pad.rotation ?? 0)) % 180 === 90;
      list.push({part: p.ref, number: pad.number, net: p.nets[pad.number], smd: pad.type === "smd",
        x: p.x + pad.x * c + pad.y * s, y: p.y + pad.x * s - pad.y * c,
        w: (turned ? pad.height : pad.width) / 2, h: (turned ? pad.width : pad.height) / 2});
    }
  }
  return list;
}
const gap = (pad, x, y) => Math.hypot(Math.max(0, Math.abs(x - pad.x) - pad.w), Math.max(0, Math.abs(y - pad.y) - pad.h));
function segment([ax, ay], [bx, by], x, y) {
  const u = bx - ax, v = by - ay, t = Math.max(0, Math.min(1, ((x - ax) * u + (y - ay) * v) / (u * u + v * v || 1)));
  return Math.hypot(x - ax - u * t, y - ay - v * t);
}

// One via beside each surface pad of a plane net.
function fanout() {
  const pads = surfaces(), traces = [], vias = [...design.vias], seen = new Set(), clear = 0.2, ring = 0.3;
  const lines = design.traces.flatMap(t => t.points.slice(1).map((b, i) => ({net: t.net, r: t.width / 2, a: t.points[i], b})));
  for (const pad of pads) {
    const key = pad.x.toFixed(3) + "," + pad.y.toFixed(3);
    if (!pad.smd || !design.planeNets.includes(pad.net) || seen.has(key)) continue;
    // Plated holes of the same part inside the pad already reach the plane, and so do vias of the design.
    if (vias.some(v => v.net === pad.net && !v.id.startsWith("fan_") && gap(pad, v.x, v.y) < v.diameter / 2)) continue;
    if (pads.some(q => q !== pad && !q.smd && q.net === pad.net && q.part === pad.part &&
      Math.abs(q.x - pad.x) < q.w + pad.w && Math.abs(q.y - pad.y) < q.h + pad.h)) continue;
    seen.add(key);
    let best, width;
    // A thin trace where the neighbours leave no room for a wide one.
    for (width of [Math.min(0.4, 2 * Math.min(pad.w, pad.h)), 0.2]) {
      for (const [dx, dy] of [[1, 0], [-1, 0], [0, 1], [0, -1]]) {
        for (let d = (dx ? pad.w : pad.h) + ring + 0.05; d < 3.5; d += 0.1) {
          const x = +(pad.x + dx * d).toFixed(3), y = +(pad.y + dy * d).toFixed(3);
          if (best && d >= best.d) break;
          if (x < 1 || y < 1 || x > design.board.width - 1 || y > design.board.height - 1) break;
          const free = pads.every(q => gap(q, x, y) >= ring + (q.net === pad.net && q.smd ? 0.02 : clear)) &&
            vias.every(v => Math.hypot(v.x - x, v.y - y) >= (v.net === pad.net ? 0.6 : 0.8)) &&
            lines.every(l => l.net === pad.net || segment(l.a, l.b, x, y) >= l.r + ring + clear);
          let open = true;
          for (let t = 0; t <= d; t += 0.05) {
            const px = pad.x + dx * t, py = pad.y + dy * t;
            open &&= pads.every(q => q.net === pad.net || gap(q, px, py) >= width / 2 + clear) &&
              vias.every(v => v.net === pad.net || Math.hypot(v.x - px, v.y - py) >= 0.3 + width / 2 + clear) &&
              lines.every(l => l.net === pad.net || segment(l.a, l.b, px, py) >= l.r + width / 2 + clear);
          }
          if (free && open) { best = {d, x, y}; break; }
        }
      }
      if (best) break;
    }
    assert(best, `No via place for ${pad.part}.${pad.number}`);
    const same = `fan_${pad.part}_${pad.number}`.toLowerCase();
    const count = traces.filter(t => t.id.replace(/x\d+$/, "") === same).length, id = count ? `${same}x${count}` : same;
    vias.push({id, net: pad.net, x: best.x, y: best.y, diameter: 0.6, drill: 0.3});
    const points = [[+pad.x.toFixed(4), +pad.y.toFixed(4)], [best.x, best.y]];
    traces.push({id, net: pad.net, layer: 1, width, points});
    lines.push({net: pad.net, r: width / 2, a: points[0], b: points[1]});
  }
  return [...traces.map(t => ({collection: "traces", id: t.id, after: t})),
    ...vias.filter(v => v.id.startsWith("fan_")).map(v => ({collection: "vias", id: v.id, after: v}))];
}

const problems = report => report.drc.violations.filter(v => v.type !== "disconnected_net");
const unrouted = report => report.drc.violations.filter(v => v.type === "disconnected_net").map(v => v.net);

// Copper is added to the design while routing and the project is created once from the result.
function copper(extra) {
  // A branch may leave its net at a via that is there already.
  const there = c => c.collection === "vias" && design0.board.vias.some(v => v.net === c.after.net && Math.hypot(v.x - c.after.x, v.y - c.after.y) < 1e-3);
  for (const c of extra) if (!there(c)) design0.board[c.collection].push(c.after);
  const made = call("eda", {action: "create", id: design.name, design: design0}, [0, 3]);
  project = made.project ?? made;
}
copper(fanout());
let report = inspect().report;
assert.deepEqual(problems(report).map(v => JSON.stringify(v)), []);
if (process.env.PLACE_ONLY) process.exit();

const distance = net => {
  const p = surfaces().filter(q => q.net === net);
  return Math.max(...p.map(a => Math.max(...p.map(b => Math.hypot(a.x - b.x, a.y - b.y)))));
};
const first = design.routes.map(([net]) => net);
let order = [...first, ...unrouted(report).filter(n => !first.includes(n)).sort((a, b) => distance(a) - distance(b))];
const widths = new Map(design.routes);
const start = {traces: [...design0.board.traces], vias: [...design0.board.vias]};
let failed = [];
function route(net) {
  const wide = widths.get(net) ?? 0.2;
  for (const [grid, width] of design.grids?.(wide) ?? [[0.25, wide], [0.2, wide], [0.127, wide]]) {
    const p = {action: "preview", project, expectedRevision: project.revision, nets: [net], grid,
      width, diameter: 0.6, drill: 0.3, viaCost: +(process.env.VIA_COST ?? 6), layers: [1, 4], viaInPad: false, searchBudget: 1000000};
    try { return call("boardroute", p, [0, 3]); } catch (error) { if (!/no DRC-safe|no safe grid/.test(error.message)) throw error; }
  }
}
// Nets that found no way move half way to the front for the next round. Right at the front they would
// take the place of many others.
for (let round = 1; round <= 10; round++) {
  Object.assign(design0.board, {traces: [...start.traces], vias: [...start.vias]});
  copper([]);
  failed = [];
  for (const net of order) {
    const done = route(net);
    if (done) copper(done.changes); else failed.push(net);
  }
  console.log("round", round, "open:", failed.join(" ") || "none");
  if (!failed.length) break;
  for (const net of failed) {
    const at = order.indexOf(net);
    order.splice(at, 1);
    order.splice(Math.floor(at / 2), 0, net);
  }
}
report = inspect().report;
// A hole in a solder pad draws the solder away.
for (const v of design0.board.vias)
  for (const pad of surfaces()) assert(!pad.smd || v.id.startsWith("heat") || gap(pad, v.x, v.y) >= 0.15, `Via ${v.id} lies in pad ${pad.part}.${pad.number}`);
save("project.json", project);
save("report.json", report);
assert(report.valid && !failed.length, "Open nets: " + failed);
console.log("open", unrouted(report), "problems", problems(report), report.drc.summary);
