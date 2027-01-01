"use strict";
// Drawing and request helpers without DOM access. tests/studio-component.cjs loads this file alone.
const esc = (value) =>
  String(value).replace(
    /[&<>"']/g,
    (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c],
  );
const noConnect = "(no connect)";
const requestLimit = 1048576;

// Copper of a pad, board Y up turned into SVG Y down. Boards without outlines have round pads.
function padShape(p, h, color) {
  if (p.outline?.shapes)
    return p.outline.shapes
      .map(({ points, radius }) => {
        const at = points.map(([x, y]) => [p.x + x, h - (p.y + y)]);
        if (at.length === 1)
          return `<circle cx="${at[0][0]}" cy="${at[0][1]}" r="${radius}" fill="${color}"/>`;
        const wide = `stroke="${color}" stroke-width="${2 * radius}" stroke-linecap="round" stroke-linejoin="round"`;
        if (at.length === 2)
          return `<line x1="${at[0][0]}" y1="${at[0][1]}" x2="${at[1][0]}" y2="${at[1][1]}" ${wide}/>`;
        // A convex polygon widened by a radius is the polygon with a round stroke of twice the radius.
        return `<polygon points="${at.map((q) => q.join(",")).join(" ")}" fill="${color}" ${radius ? wide : ""}/>`;
      })
      .join("");
  const o = p.outline || { width: p.diameter, height: p.diameter, corner: p.diameter / 2, rotation: 0 };
  return `<rect x="${-o.width / 2}" y="${-o.height / 2}" width="${o.width}" height="${o.height}" rx="${o.corner}" transform="translate(${p.x} ${h - p.y}) rotate(${-o.rotation})" fill="${color}"/>`;
}

// A round hole or a slot. "width" is the diameter, or the width of the slot.
function holeShape(item, width, h, color, edge = "") {
  const slot = item.oblong;
  if (!slot)
    return `<circle cx="${item.x}" cy="${h - item.y}" r="${width / 2}" fill="${color}"${edge ? ` stroke="${edge}" stroke-width=".1"` : ""}/>`;
  const angle = (slot.rotation * Math.PI) / 180,
    half = (slot.length - width) / 2;
  const dx = half * Math.cos(angle),
    dy = half * Math.sin(angle);
  const line = (stroke, size) =>
    `<line x1="${item.x - dx}" y1="${h - (item.y - dy)}" x2="${item.x + dx}" y2="${h - (item.y + dy)}" stroke="${stroke}" stroke-width="${size}" stroke-linecap="round"/>`;
  return (edge ? line(edge, width + 0.1) : "") + line(color, edge ? width - 0.1 : width);
}

const isBottomPad = (p) => p.layer > 1 && !p.drill;

// Pads of the board view, bottom copper first so that top copper stays visible above it.
function padArt(pads, h) {
  return pads
    .map((p, i) => [p, i])
    .sort(([a], [b]) => Number(isBottomPad(b)) - Number(isBottomPad(a)))
    .map(([p, i]) => {
      const bottom = isBottomPad(p);
      const bore =
        p.outline && !p.drill
          ? ""
          : holeShape(p.drill ? p : { x: p.x, y: p.y }, p.drill || 0.5, h, "#101c20");
      return `<g data-pad="${i}"${bottom ? ' class="bottom"' : ""}><title>${esc(p.name)} · ${esc(p.net)}${bottom ? " · bottom side" : ""}</title>${padShape(p, h, bottom ? "#85baff" : "#ffc777")}${bore}</g>`;
    })
    .join("");
}

const unplatedArt = (drills, h) =>
  drills.map((d) => holeShape(d, d.diameter, h, "#101c20", "#54b79f")).join("");

// Strokes, pin lines and pin names of a symbol as the editor view lays it out.
function symbolArt(s) {
  const line = (pts) =>
    "M" + pts.map(([x, y]) => x.toFixed(2) + " " + y.toFixed(2)).join("L");
  const label = (q) => {
    const side = q.bodyX - q.x;
    const text = q.name && q.name !== "~" ? q.name : q.number;
    return side
      ? `<text x="${q.bodyX + Math.sign(side) * 2}" y="${q.bodyY + 2}" style="font-size:5px" text-anchor="${side > 0 ? "start" : "end"}" stroke="none">${esc(text)}</text>`
      : `<text x="${q.bodyX}" y="${q.bodyY + (q.bodyY > q.y ? 6 : -2)}" style="font-size:5px" text-anchor="middle" stroke="none">${esc(text)}</text>`;
  };
  return (
    s.strokes.map((pts) => `<path d="${line(pts)}"/>`).join("") +
    s.pins
      .map(
        (q) =>
          `<path d="${line([
            [q.x, q.y],
            [q.bodyX, q.bodyY],
          ])}"/>` + label(q),
      )
      .join("")
  );
}

// IDs allow ASCII letters, digits, _ and -.
function identifier(text) {
  return String(text).slice(0, 48).replace(/[^A-Za-z0-9-]/g, "_") || "component";
}

function componentPinList(component) {
  const seen = new Map();
  for (const pin of component.symbol.pins) if (!seen.has(pin.number)) seen.set(pin.number, pin);
  return [...seen.values()];
}

// Name and ports of the first .SUBCKT of a SPICE text.
function parseSubckt(text) {
  const lines = [];
  for (const raw of String(text).split(/\r?\n/))
    if (raw.startsWith("+") && lines.length) lines[lines.length - 1] += " " + raw.slice(1);
    else lines.push(raw);
  for (const line of lines) {
    const words = line.trim().split(/\s+/);
    if (words[0].toLowerCase() !== ".subckt" || words.length < 2) continue;
    const ports = [];
    for (let i = 2; i < words.length; ++i) {
      const word = words[i];
      if (/[=;$]/.test(word) || /^params:?$/i.test(word) || words[i + 1]?.startsWith("=")) break;
      ports.push(word);
    }
    return { name: words[1], ports };
  }
  return null;
}

// What the model fields show before the user edits them: the KiCad Sim.* fields of the symbol, or
// the ports of the subcircuit given to the pins by pin number (2 before 10).
function modelDefaults(component, text) {
  const field = (key) =>
    component.symbol.properties?.find((p) => p.key === key && typeof p.value === "string")?.value;
  const subckt = parseSubckt(text);
  const mapped = String(field("Sim.Pins") || "")
    .split(/\s+/)
    .map((pair) => pair.split("="))
    .filter((pair) => pair.length === 2 && pair[0] && pair[1]);
  if (mapped.length)
    return {
      name: field("Sim.Name") || subckt?.name || "",
      pins: Object.fromEntries(mapped),
      fromSim: true,
    };
  const ports = subckt?.ports || [];
  return {
    name: subckt?.name || "",
    pins: Object.fromEntries(
      componentPinList(component)
        .sort((a, b) => a.number.localeCompare(b.number, "en", { numeric: true }))
        .slice(0, ports.length)
        .map((pin, i) => [pin.number, ports[i]]),
    ),
    fromSim: false,
  };
}

function spiceModel({ component, text, name, pins }) {
  if (!text.trim())
    throw Error("Paste or load a SPICE model, or leave the part out of the simulation");
  const ports = pins.map(([number, port]) => [number, port.trim()]).filter(([, port]) => port);
  const defaults = modelDefaults(component, text);
  const same =
    name.trim() === defaults.name &&
    ports.length === Object.keys(defaults.pins).length &&
    ports.every(([number, port]) => defaults.pins[number] === port);
  // The core reads the Sim.* fields itself. Name and pins are sent when they say something else.
  if (defaults.fromSim && same) return { spice: text };
  const model = { spice: text };
  if (name.trim()) model.name = name.trim();
  if (ports.length) model.pins = Object.fromEntries(ports);
  return model;
}

// The live "place" request from the values of the dialog. Fields at their default are left out.
function placeRequest(form) {
  const number = (text, what) => {
    const value = String(text).trim() === "" ? NaN : Number(text);
    if (!Number.isFinite(value)) throw Error("Enter a number for " + what);
    return value;
  };
  const name = form.name.trim();
  if (!name) throw Error("Enter a reference, for example U1");
  const nets = form.nets.map(([pin, net]) => [pin, net.trim()]);
  const open = nets.filter(([, net]) => net === noConnect).map(([pin]) => pin);
  const model = form.model ? spiceModel({ component: form.component, ...form.model }) : null;
  const part = {
    id: identifier(name),
    sheet: form.sheet,
    name,
    value: form.value,
    excludeFromSim: model ? false : form.exclude,
  };
  if (open.length) part.noConnect = open;
  const request = {
    action: "place",
    expectedRevision: form.revision,
    component: form.component,
    id: form.library.trim(),
    part,
    connect: Object.fromEntries(nets.filter(([, net]) => net && net !== noConnect)),
  };
  if (String(form.height).trim() !== "") {
    const height = number(form.height, "the height");
    if (height < 0) throw Error("The height cannot be negative");
    if (height > 0) request.height = height;
  }
  if (model) request.model = model;
  if (form.board) {
    const { x, y, rotation, side, overhang, route, width } = form.board;
    const turn = number(rotation, "the rotation");
    if (turn < 0 || turn >= 360) throw Error("Rotation must be at least 0 and less than 360 degrees");
    request.placement = { x: number(x, "X"), y: number(y, "Y"), rotation: turn };
    if (side === "bottom") request.placement.side = "bottom";
    if (overhang) request.placement.overhang = true;
    if (route) request.route = { width: number(width, "the trace width"), grid: 0.5 };
  }
  return request;
}

// The engine names only the field. Say what a name may hold.
const explain = (message) =>
  message.includes("invalid token in field")
    ? message + ". Reference and net names may use only letters, digits, _ and -"
    : message;

// The first findings of a refused preview, one line each.
function findingLines(report) {
  const lines = new Set();
  for (const list of [report.violations, report.erc?.violations, report.drc?.violations])
    for (const item of list || [])
      lines.add(
        [
          String(item.type).replaceAll("_", " "),
          ...["pin", "net", "ref", "a", "b", "item"]
            .filter((key) => typeof item[key] === "string")
            .map((key) => item[key]),
        ].join(" "),
      );
  const all = [...lines];
  return all.slice(0, 4).join("\n") + (all.length > 4 ? `\nand ${all.length - 4} more` : "");
}

// A scratch design that holds only this component. The core turns it into the symbol drawing and the
// board copper, so the preview shows what "place" will create.
function previewDesign(component, withBoard) {
  const design = {
    sheets: [{ id: "main" }],
    parts: [
      {
        id: "P",
        sheet: "main",
        name: "P1",
        type: "U",
        component: "preview",
        excludeFromSim: true,
        noConnect: componentPinList(component).map((pin) => pin.number),
      },
    ],
    wires: [],
    junctions: [],
    library: [{ id: "preview", component }],
  };
  if (withBoard)
    design.board = {
      width: 400,
      height: 400,
      layers: 2,
      placements: [{ id: "preview", part: "P", x: 200, y: 200 }],
    };
  return design;
}

// Footprint preview from the expanded board of previewDesign.
function footprintArt(board) {
  const h = board.height;
  const reach = [...board.pads, ...(board.drills || [])].map((item) => {
    const r = Math.max(item.diameter, item.oblong?.length || 0) / 2;
    return [item.x - r, h - item.y - r, item.x + r, h - item.y + r];
  });
  const low = (i) => Math.min(...reach.map((box) => box[i])),
    high = (i) => Math.max(...reach.map((box) => box[i]));
  const margin = 0.08 * Math.max(high(2) - low(0), high(3) - low(1)) + 0.2;
  const box = [
    low(0) - margin,
    low(1) - margin,
    high(2) - low(0) + 2 * margin,
    high(3) - low(1) + 2 * margin,
  ];
  const size = Math.min(box[2], box[3]) / 14;
  const numbers = board.pads
    .map(
      (p) =>
        `<text x="${p.x}" y="${h - p.y + size * 0.35}" text-anchor="middle" style="font-size:${size}px;fill:#fff;stroke:#101c20;stroke-width:${size / 6};paint-order:stroke">${esc(String(p.name).replace(/^P1\.|@\d+$/g, ""))}</text>`,
    )
    .join("");
  return `<svg viewBox="${box.join(" ")}" role="img" aria-label="Footprint preview">${padArt(board.pads, h)}${unplatedArt(board.drills || [], h)}${numbers}</svg>`;
}
