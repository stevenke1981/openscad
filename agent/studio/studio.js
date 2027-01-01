"use strict";
const $ = (id) => document.getElementById(id);
const token = location.hash.slice(1);
const shared = document.body.hasAttribute("data-live");
let dirty = false;
document.addEventListener("input", () => {
  dirty = true;
});
const esc = (value) =>
  String(value).replace(
    /[&<>"']/g,
    (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c],
  );
const fmt = (n) => Number(n.toPrecision(6));
const units = { R: "Ω", L: "H", C: "F", I: "A", V: "V" };
const isCustom = (item) => item.component && !units[item.type];
const val = (item) =>
  isCustom(item) ? item.value || item.component : fmt(item.value) + " " + units[item.type];
// Copper of a pad. Boards without outlines have round pads.
const padShape = (p, h, attr) => {
  const o = p.outline || { width: p.diameter, height: p.diameter, corner: p.diameter / 2, rotation: 0 };
  return `<rect x="${-o.width / 2}" y="${-o.height / 2}" width="${o.width}" height="${o.height}" rx="${o.corner}" transform="translate(${p.x} ${h - p.y}) rotate(${-o.rotation})" ${attr}/>`;
};
let state,
  layout,
  board,
  tab = "Schematic",
  selected,
  pin,
  trace,
  points = [],
  pending,
  library;
let working = false,
  drag,
  zoom = 1;
const directions = {
  Schematic: "Drag a symbol to move it. Click two terminal dots to wire them.",
  PCB: "Select a trace or start on a pad. Click bends, then a pad to finish.",
  Library: "Changes to the library do not modify existing project instances.",
  Analysis: "SI units · Simulation edits stay local to this analysis.",
  Mechanical: "Solid envelopes represent clearance volumes. All dimensions are in mm.",
};
function note(text, error = false) {
  $("message").textContent = text;
  $("message").className = error ? "bad" : "";
  const valid = !error && (pending || state)?.valid;
  $("health").textContent = valid ? "✓  Checks passed · ERC/DRC" : "Review findings";
  $("health").className = valid ? "" : "bad";
}
async function run(fn) {
  if (working) return;
  working = true;
  document.body.setAttribute("aria-busy", "true");
  try {
    await fn();
  } catch (e) {
    $("apply").disabled = true;
    note(e.message, true);
  } finally {
    working = false;
    document.body.removeAttribute("aria-busy");
  }
}
function on(id, fn) {
  $(id).onclick = () => run(fn);
}
async function api(tool, args) {
  const res = await fetch("/api", {
    method: "POST",
    headers: { "Content-Type": "application/json", "X-Studio-Token": token },
    body: JSON.stringify({ tool, arguments: args }),
  });
  const data = await res.json();
  if (!res.ok) throw Error(data.error || "Local engine unavailable");
  return data;
}
function download(name, text) {
  const a = document.createElement("a");
  a.href = URL.createObjectURL(new Blob([text], { type: "application/octet-stream" }));
  a.download = name;
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 2000);
}
const saveJson = (name, value) => download(name + ".json", JSON.stringify(value, null, 2));
const head = (title) => `<h3>${esc(title)}</h3>`;
const button = (id, title, style = "") =>
  `<button id="${id}" class="${style}">${esc(title)}</button>`;
const field = (id, label, value, type = "number") =>
  `<label>${esc(label)}<input type="${type}" step="any" id="${id}" value="${esc(value)}"></label>`;
function read(id) {
  const n = $(id).valueAsNumber;
  if (!Number.isFinite(n)) throw Error("Enter a numeric value");
  return n;
}
function revision() {
  return { project: state.project, expectedRevision: state.revision };
}
function historyDepth() {
  let active = 0,
    redo = 0;
  for (const e of state.project.events) {
    if (e.action === "apply") {
      active++;
      redo = 0;
    }
    if (e.action === "undo") {
      active--;
      redo++;
    }
    if (e.action === "redo") {
      active++;
      redo--;
    }
  }
  return { active, redo };
}
function review(result) {
  pending = result;
  const report = (result || state).report;
  const issues = [
    ...report.violations,
    ...report.erc.violations,
    ...(report.drc?.violations || []),
  ];
  const targets = result?.changes.map((c) => c.collection + " / " + c.id).join(", ");
  $("delta").textContent = targets || (issues.length ? "" : "No pending edits");
  if (result?.valid) $("delta").append(" · Checks passed");
  for (const issue of issues) {
    const detail = document.createElement("div");
    const fields = Object.entries(issue)
      .filter(([k]) => k !== "type")
      .map(([k, v]) => k + " " + (typeof v === "object" ? JSON.stringify(v) : v));
    detail.textContent = [issue.type, ...fields].join(" · ");
    $("delta").append(detail);
  }
  $("delta").className = issues.length ? "bad" : "";
  $("apply").disabled = !result?.valid;
  $("cancel").disabled = !result;
  $("undo").disabled = !!result || !historyDepth().active;
  $("redo").disabled = !!result || !historyDepth().redo;
  $("save").disabled = !!result;
  $("open").disabled = shared || !!result;
  $("new").disabled = shared || !!result;
  const valid = (result || state).valid;
  $("health").textContent = valid ? "✓  Checks passed · ERC/DRC" : "Review findings";
  $("health").className = valid ? "" : "bad";
  if (result)
    note(
      result.valid ? "Preview ready. Apply or discard." : "Resolve findings before applying.",
      !result.valid,
    );
}
async function refresh(next = state) {
  const project = next.project;
  const view = await api("editor", { action: "view", project });
  const pcb = next.design.board ? (await api("routing", { action: "view", project })).board : null;
  state = next;
  dirty = false;
  layout = view.layout;
  board = pcb;
  pin = null;
  points = [];
  trace = null;
  drag = null;
  selected = layout.parts.find((p) => p.id === selected?.id) || layout.parts[0];
  $("project").textContent =
    (shared ? "Live · " : "") + project.id + "   /   Rev " + state.revision;
  review(null);
  await show(tab);
}
function tree() {
  const items = layout.parts
    .map(
      (p, i) =>
        `<button class="${selected === p ? "active" : ""}" data-item="${i}"><b>${esc(p.name)}</b><small>${esc(val(p))}</small></button>`,
    )
    .join("");
  $("tree").innerHTML =
    head("Components") +
    items +
    head("Nets") +
    state.report.nets
      .map((n) => `<p>${esc(n.name || n.id)} · ${n.nodes.length} terminals</p>`)
      .join("") +
    head("Board") +
    `<p>${board ? fmt(board.width) + " × " + fmt(board.height) + " mm<br>" + (board.layers || 1) + " copper layer(s)" : "Schematic only"}</p>`;
  for (const b of $("tree").querySelectorAll("button"))
    b.onclick = () =>
      run(async () => {
        if (pending && tab !== "Schematic") throw Error("Finish the pending edit first");
        selected = layout.parts[b.dataset.item];
        await show("Schematic");
      });
}
async function show(name) {
  if (pending && name !== tab) throw Error("Apply or discard the current preview first");
  if (name !== tab) {
    note(directions[name]);
    pin = null;
    points = [];
    trace = null;
    zoom = 1;
  }
  tab = name;
  for (const b of document.querySelectorAll("[data-tab]"))
    b.setAttribute("aria-current", String(b.dataset.tab === name));
  $("tools").innerHTML = "";
  $("properties").innerHTML = "";
  $("hint").textContent = directions[name];
  $("canvas").replaceChildren();
  tree();
  if (name === "Schematic") drawSheet();
  if (name === "PCB") drawBoard();
  if (name === "Library") await catalog();
  if (name === "Analysis") analysis();
  if (name === "Mechanical") await mechanical();
}
function mapPoint(svg, event) {
  const { x, y } = new DOMPoint(event.clientX, event.clientY).matrixTransform(
    svg.getScreenCTM().inverse(),
  );
  return [x, y];
}
function art(x, y, w, h, content) {
  const box = [x + (w * (1 - 1 / zoom)) / 2, y + (h * (1 - 1 / zoom)) / 2, w / zoom, h / zoom];
  $("canvas").innerHTML =
    `<svg id="art" viewBox="${box.join(" ")}" aria-label="${tab} diagram">${content}</svg>`;
  $("tools").innerHTML = button("minus", "−") + button("fit", "Fit") + button("plus", "+");
  const resize = (v) => {
    zoom = Math.min(3, Math.max(0.5, v));
    tab === "PCB" ? drawBoard() : drawSheet();
  };
  on("minus", () => resize(zoom / 1.2));
  on("fit", () => resize(1));
  on("plus", () => resize(zoom * 1.2));
  return $("art");
}
function symbol(p) {
  if (p.type === "R") return '<path d="M0 -13L-4 -10L4 -6L-4 -2L4 2L-4 6L4 10L0 13"/>';
  if (p.type === "C") return '<path d="M0 -13V-2M-8 -2H8M-8 2H8M0 2V13"/>';
  if (p.type === "L") return '<path d="M0 -13Q12 -10 0 -6Q12 -3 0 0Q12 3 0 6Q12 10 0 13"/>';
  return (
    '<circle r="12"/><path d="M0 -13v1M0 12v1' +
    (p.type === "I" ? "M0 6V-6l-3 4M0 -6l3 4" : "M-3 -5h6M0 -8v6M-3 5h6") +
    '"/>'
  );
}
async function edit(op) {
  const ops = structuredClone(pending?.operations || []);
  const key = (o) => (o.collection || "wires") + ":" + (o.id || o.item.id);
  const i = ops.findIndex((o) => key(o) === key(op));
  if (i < 0) ops.push(op);
  else if (op.op === "move" && ops[i].op === "put")
    ops[i].item = { ...ops[i].item, x: op.x, y: op.y };
  else ops[i] = op;
  const r = await api("editor", { ...revision(), action: "preview", operations: ops });
  r.operations = ops;
  layout = r.layout;
  selected = layout.parts.find((p) => p.id === selected?.id) || layout.parts[0];
  review(r);
  tree();
  drawSheet();
}
// A component of the editor: its own drawing with a wire end at every pin.
function customPart(p, i, active, terminal) {
  const s = layout.symbols[p.component];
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
    `<g transform="translate(${p.x} ${p.y})" data-pick="${i}" stroke="${active ? "#ffc376" : "#dbe7ee"}" stroke-width="1.25" fill="none" stroke-linejoin="round">
      <rect x="${s.left}" y="${s.top}" width="${s.right - s.left}" height="${s.bottom - s.top}" fill="transparent" stroke="none"/>
      ${s.strokes.map((pts) => `<path d="${line(pts)}"/>`).join("")}
      ${s.pins
        .map(
          (q) =>
            `<path d="${line([
              [q.x, q.y],
              [q.bodyX, q.bodyY],
            ])}"/>` + label(q),
        )
        .join("")}
      <text x="${s.left}" y="${s.top - 11}" class="label" stroke="none">${esc(p.name)}</text><text x="${s.left}" y="${s.top - 3}" stroke="none">${esc(val(p))}</text></g>` +
    s.pins.map((q) => terminal("pin:" + p.id + "." + q.number, p.x + q.x, p.y + q.y)).join("")
  );
}
function drawSheet() {
  const locations = new Map();
  const coords = [...layout.parts, ...layout.junctions];
  for (const p of layout.parts.filter(isCustom)) {
    const s = layout.symbols[p.component];
    coords.push({ x: p.x + s.left, y: p.y + s.top }, { x: p.x + s.right, y: p.y + s.bottom });
  }
  const x0 = Math.min(30, ...coords.map((p) => p.x - 40)),
    x1 = Math.max(345, ...coords.map((p) => p.x + 65));
  const y0 = Math.min(0, ...coords.map((p) => p.y - 35)),
    y1 = Math.max(242, ...coords.map((p) => p.y + 35));
  let foreground = "";
  const terminal = (id, x, y, r = 2.3) => {
    locations.set(id, [x, y]);
    return `<circle data-pin="${esc(id)}" cx="${x}" cy="${y}" r="${r}" fill="${pin === id ? "#ffb064" : "#69e6c1"}" stroke="#10212a" stroke-width=".6"><title>${esc(id)}</title></circle>`;
  };
  for (const [i, p] of layout.parts.entries()) {
    const active = p === selected;
    if (isCustom(p)) {
      foreground += customPart(p, i, active, terminal);
      continue;
    }
    foreground += `<g transform="translate(${p.x} ${p.y})" data-pick="${i}" stroke="${active ? "#ffc376" : "#dbe7ee"}" stroke-width="1.25" fill="none" stroke-linejoin="round">
      <rect x="-17" y="-19" width="34" height="38" rx="4" fill="${active ? "#253038" : "transparent"}" stroke-width=".5" stroke="${active ? "#ba905c" : "none"}" stroke-dasharray="2 2"/>
      <path d="M0 -23V-13M0 13V23"/>${symbol(p)}
      <text x="21" y="-1" class="label" stroke="none">${esc(p.name)}</text><text x="21" y="8" stroke="none">${esc(val(p))}</text></g>`;
    foreground +=
      terminal("pin:" + p.id + ".1", p.x, p.y - 23) + terminal("pin:" + p.id + ".2", p.x, p.y + 23);
  }
  for (const j of layout.junctions) {
    foreground +=
      terminal("junction:" + j.id, j.x, j.y, 2.5) +
      `<text x="${j.x + 5}" y="${j.y - 5}" class="label">${esc(j.name || j.id)}</text>`;
    if (j.name === "0")
      foreground += `<path d="M${j.x} ${j.y + 2}v6m-7 0h14m-12 3h10m-8 3h6" stroke="#6de4bf" fill="none"/>`;
  }
  let wires = "",
    unmapped = 0;
  for (const w of layout.wires) {
    const a = locations.get(w.from),
      b = locations.get(w.to);
    if (!a || !b) {
      unmapped++;
      continue;
    }
    const bend = w.from.startsWith("pin:") ? "V" + b[1] + "H" + b[0] : "H" + b[0] + "V" + b[1];
    wires += `<path d="M${a.join(" ")}${bend}" fill="none" stroke="#66d9ba" stroke-width="1.1" stroke-linejoin="round"/>`;
  }
  const svg = art(x0, y0, x1 - x0, y1 - y0, wires + foreground);
  if (unmapped)
    $("hint").textContent =
      unmapped + " port wires hidden in flat view. Inspect project JSON for hierarchy.";
  $("tools").insertAdjacentHTML(
    "beforeend",
    button("addPart", "＋ Part") +
      button("newNode", "＋ Junction") +
      button("wire", "Wires · " + layout.wires.length),
  );
  on("addPart", () => {
    $("properties").innerHTML =
      head("New component") +
      '<label>Type<select id="kind"><option>R</option><option>V</option><option>C</option><option>I</option><option>L</option>' +
      Object.keys(layout.symbols || {})
        .map((id) => `<option value="U:${esc(id)}">${esc(id)}</option>`)
        .join("") +
      "</select></label>" +
      field("newRef", "Reference", "R" + (layout.parts.length + 1), "text") +
      field("newValue", "Value (SI)", 1000) +
      button("putPart", "Add to preview");
    $("kind").onchange = () => {
      const kind = $("kind").value;
      const custom = kind.startsWith("U:");
      $("newRef").value = (custom ? "U" : kind) + (layout.parts.length + 1);
      $("newValue").disabled = custom;
      if (custom) return;
      $("newValue").value = { R: 1000, V: 5, I: 0.001, C: 1e-6, L: 0.001 }[kind];
    };
    on("putPart", async () => {
      const name = $("newRef").value;
      if (layout.parts.some((p) => p.id === name || p.name === name))
        throw Error("Use a new reference");
      const i = layout.parts.length;
      await edit({
        op: "put",
        collection: "parts",
        item: {
          id: name,
          sheet: selected?.sheet || layout.sheets[0].id,
          name,
          ...($("kind").value.startsWith("U:")
            ? { type: "U", component: $("kind").value.slice(2), excludeFromSim: true }
            : { type: $("kind").value, value: read("newValue") }),
          x: 80 + 100 * (i % 3),
          y: 95 + 80 * Math.floor(i / 3),
        },
      });
    });
  });
  on("newNode", () => {
    const id = "j" + (state.revision + 1) + "_" + layout.junctions.length;
    const ground = !layout.junctions.some((j) => j.name === "0");
    return edit({
      op: "put",
      collection: "junctions",
      item: {
        id,
        sheet: selected?.sheet || layout.sheets[0].id,
        ...(ground ? { name: "0" } : {}),
        x: 130 + 30 * (layout.junctions.length % 5),
        y: ground ? 190 : 40 + Math.floor(layout.junctions.length / 5) * 24,
      },
    });
  });
  on("wire", () => {
    $("properties").innerHTML =
      head("Remove wire") +
      layout.wires
        .map(
          (w, i) => `<button class="list" data-wire="${i}">${esc(w.from)} → ${esc(w.to)}</button>`,
        )
        .join("");
    for (const b of document.querySelectorAll("[data-wire]"))
      b.onclick = () =>
        run(() => edit({ op: "delete", collection: "wires", id: layout.wires[b.dataset.wire].id }));
  });
  svg.onpointerdown = (e) => {
    const group = e.target.closest("[data-pick]");
    if (!group || working) return;
    const p = layout.parts[group.dataset.pick];
    drag = { group, p, start: mapPoint(svg, e) };
    svg.setPointerCapture(e.pointerId);
  };
  svg.onpointermove = (e) => {
    if (!drag) return;
    const [x, y] = mapPoint(svg, e);
    drag.x = Math.round(drag.p.x + x - drag.start[0]);
    drag.y = Math.round(drag.p.y + y - drag.start[1]);
    drag.group.setAttribute("transform", "translate(" + drag.x + " " + drag.y + ")");
  };
  svg.onpointercancel = () => {
    drag = null;
    drawSheet();
  };
  svg.onpointerup = () =>
    run(async () => {
      if (!drag) return;
      const { p, x, y } = drag;
      drag = null;
      selected = p;
      tree();
      drawSheet();
      if (x != null && (x !== p.x || y !== p.y))
        await edit({ op: "move", collection: "parts", id: p.id, x, y });
    });
  svg.onclick = (e) =>
    run(async () => {
      const id = e.target.dataset.pin;
      if (!id) return;
      if (!pin) {
        pin = id;
        note("Connect " + id + " to another dot");
        drawSheet();
        return;
      }
      const from = pin;
      pin = null;
      drawSheet();
      if (from !== id)
        await edit({
          op: "connect",
          id: "w_" + (state.revision + 1) + "_" + layout.wires.length,
          sheet: selected?.sheet || layout.sheets[0].id,
          from,
          to: id,
        });
    });
  const p = selected;
  if (!p) {
    $("properties").innerHTML =
      head("No selection") +
      "Add a component to start. The first junction on a new sheet is ground.";
    return;
  }
  $("properties").innerHTML =
    head("Inspector") +
    `<h2>${esc(p.name)} · ${esc(val(p))}</h2><p>${esc(p.sheet)} / ${esc(p.id)}</p>` +
    field("ref", "Reference", p.name, "text") +
    (isCustom(p)
      ? field("value", "Value", p.value || "", "text")
      : field("value", "Value (" + units[p.type] + ")", p.value)) +
    field("posX", "Symbol X", p.x) +
    field("posY", "Symbol Y", p.y) +
    button("preview", "Preview edit");
  on("preview", () => {
    const item = {
      ...p,
      name: $("ref").value,
      value: isCustom(p) ? $("value").value : read("value"),
      x: read("posX"),
      y: read("posY"),
    };
    delete item.positionGenerated;
    if (isCustom(p) && !item.value) delete item.value;
    return edit({ op: "put", collection: "parts", item });
  });
}
function drawBoard() {
  if (!board) {
    $("canvas").textContent = "This project has no board.";
    return;
  }
  const { width: w, height: h } = board;
  const renderedBoard = (pending?.design || state.design).board;
  const traces = renderedBoard.traces || [];
  const draft = pending?.trace;
  const poly = (pts, width, color, attr = "") =>
    `<polyline points="${pts.map(([x, y]) => x + "," + (h - y)).join(" ")}" stroke="${color}" stroke-width="${width}" stroke-linecap="round" stroke-linejoin="round" fill="none" ${attr}/>`;
  let body = `<rect width="${w}" height="${h}" rx=".4" stroke="#54b79f" stroke-width=".16" fill="#143933"/>`;
  for (const [i, t] of traces.entries()) {
    if (draft?.id === t.id) continue;
    body += poly(
      t.points,
      t.width,
      t.id === trace?.id ? "#ffca7a" : t.layer > 1 ? "#85baff" : "#e99562",
      'data-trace="' + i + '"',
    );
  }
  if (draft) body += poly(draft.points, draft.width, pending.valid ? "#7af3cd" : "#ff7272");
  if (points.length && !draft) body += poly(points, 0.24, "#fff");
  for (const p of board.placements) {
    body += `<text style="font-size:1.2px" text-anchor="middle" x="${p.x}" y="${h - p.y - 2.5}">${esc(p.name)}</text>`;
  }
  for (const [i, p] of board.pads.entries()) {
    body += `<g data-pad="${i}"><title>${esc(p.name)} · ${esc(p.net)}</title>${padShape(p, h, 'fill="#ffc777"')}${p.outline && !p.drill ? "" : `<circle cx="${p.x}" cy="${h - p.y}" r="${(p.drill || 0.5) / 2}" fill="#101c20"/>`}</g>`;
  }
  for (const d of board.drills || [])
    body += `<circle cx="${d.x}" cy="${h - d.y}" r="${d.diameter / 2}" fill="#101c20" stroke="#54b79f" stroke-width=".1"/>`;
  for (const v of renderedBoard.vias || [])
    body += `<circle cx="${v.x}" cy="${h - v.y}" r="${v.diameter / 2}" fill="#78bed7"/>`;
  const svg = art(-3, -3, w + 6, h + 6, body);
  const current = trace ||
    traces[0] || { net: board.pads[0]?.net || "", width: 0.5, id: "track_" + state.revision };
  $("tools").insertAdjacentHTML(
    "beforeend",
    button("start", "Start route") +
      button("back", "Back one point") +
      button("shoveTool", "Shove") +
      button("layerTool", "Layer change") +
      button("autoTool", "Autoroute"),
  );
  $("properties").innerHTML =
    head("Route inspector") +
    field("track", "Trace ID", current.id, "text") +
    field("net", "Net", current.net, "text") +
    field("width", "Width (mm)", current.width) +
    field("layer", "Copper layer", current.layer || 1) +
    '<label>Bends<select id="mode"><option value="45">45 degrees</option><option value="orthogonal">Orthogonal</option><option value="direct">Direct</option></select></label><label>XY waypoints (mm)<textarea id="points"></textarea></label>' +
    button("preview", "Preview route") +
    head("Board stackup") +
    '<label>Copper layers<select id="stackLayers">' +
    [1, 2, 4, 6, 8]
      .map(
        (n) =>
          `<option value="${n}" ${Number(board.layers || 1) === n ? "selected" : ""}>${n}</option>`,
      )
      .join("") +
    "</select></label>" +
    button("stackPreview", "Preview stackup");
  const write = () => {
    if ($("points"))
      $("points").value = JSON.stringify(points.length ? points : current.points || []);
  };
  write();
  const preview = async () => {
    const input = {
      ...revision(),
      action: "preview",
      id: $("track").value,
      net: $("net").value,
      width: read("width"),
      points: JSON.parse($("points").value),
      mode: $("mode").value,
    };
    if (board.layers || read("layer") !== 1) input.layer = read("layer");
    const r = await api("routing", input);
    trace = r.trace;
    points = [];
    review(r);
    drawBoard();
    $("mode").value = input.mode;
  };
  on("preview", preview);
  on("stackPreview", async () => {
    const changes = [
      { collection: "board", id: "outline", after: { layers: Number($("stackLayers").value) } },
    ];
    const r = await api("eda", {
      ...revision(),
      action: "preview",
      changes,
    });
    r.changes = changes;
    review(r);
    drawBoard();
  });
  on("shoveTool", () => {
    const active = trace || current;
    $("properties").innerHTML =
      head("Shove route") +
      `<p>Route the selected trace and preview deterministic moves of intersecting unlocked traces.</p>` +
      field("shoveId", "Trace ID", active.id, "text") +
      field("shoveNet", "Net", active.net, "text") +
      field("shoveWidth", "Width (mm)", active.width) +
      field("shoveLayer", "Copper layer", active.layer || 1) +
      field("maxPush", "Maximum displacement (mm)", 10) +
      '<label>XY waypoints (mm)<textarea id="shovePoints"></textarea></label>' +
      '<label>Locked trace IDs (JSON array)<textarea id="lockedTraces">[]</textarea></label>' +
      button("shovePreview", "Preview shove", "primary");
    $("shovePoints").value = JSON.stringify(active.points || []);
    on("shovePreview", async () => {
      const input = {
        ...revision(),
        action: "preview",
        id: $("shoveId").value,
        net: $("shoveNet").value,
        width: read("shoveWidth"),
        layer: read("shoveLayer"),
        points: JSON.parse($("shovePoints").value),
        locked: JSON.parse($("lockedTraces").value),
        maxPush: read("maxPush"),
        mode: "direct",
      };
      const r = await api("shove", input);
      trace = r.trace;
      review(r);
      drawBoard();
    });
  });
  on("layerTool", () => {
    const active = trace || current;
    const layerCount = board.layers || 1;
    $("properties").innerHTML =
      head("Insert via and change layer") +
      `<p>Click the board to place a through via or choose an interior waypoint. Preview both layers together.${layerCount < 2 ? " Convert the board to at least two copper layers first." : ""}</p>` +
      field("layerId", "First trace ID", active.id, "text") +
      field("layerNextId", "Second trace ID", active.id + "_layer", "text") +
      field("layerViaId", "Via ID", active.id + "_via", "text") +
      field("layerNet", "Net", active.net, "text") +
      field("layerWidth", "Trace width (mm)", active.width) +
      field("viaIndex", "Via waypoint index (zero based)", 1) +
      field("fromLayer", "First copper layer", active.layer || 1) +
      field(
        "toLayer",
        "Second copper layer",
        (active.layer || 1) === 1 ? Math.min(2, layerCount) : 1,
      ) +
      field("viaDiameter", "Via diameter (mm)", 1.2) +
      field("viaDrill", "Via drill (mm)", 0.6) +
      '<label>XY waypoints (mm)<textarea id="layerPoints"></textarea></label>' +
      button("layerPreview", "Preview layer change", "primary");
    $("layerPoints").value = JSON.stringify(active.points || []);
    on("layerPreview", async () => {
      const r = await api("layerchange", {
        ...revision(),
        action: "preview",
        id: $("layerId").value,
        nextId: $("layerNextId").value,
        viaId: $("layerViaId").value,
        net: $("layerNet").value,
        width: read("layerWidth"),
        points: JSON.parse($("layerPoints").value),
        viaIndex: read("viaIndex"),
        layer: read("fromLayer"),
        toLayer: read("toLayer"),
        diameter: read("viaDiameter"),
        drill: read("viaDrill"),
      });
      trace = r.traces[0];
      review(r);
      drawBoard();
    });
  });
  on("autoTool", () => {
    const active = trace || current;
    const netPads = board.pads.filter((p) => p.net === active.net);
    const options = netPads
      .map((p, i) => `<option value="${i}">${esc(p.name)} · ${fmt(p.x)}, ${fmt(p.y)}</option>`)
      .join("");
    $("properties").innerHTML =
      head("Autoroute") +
      `<p>A* searches a DRC-safe route between two pads on the selected net.</p>` +
      field("autoId", "Trace ID", active.id, "text") +
      field("autoNet", "Net", active.net, "text") +
      field("autoWidth", "Trace width (mm)", active.width) +
      field("autoGrid", "Search grid (mm)", 1) +
      field("autoLayer", "Copper layer", active.layer || 1) +
      `<label>From pad<select id="autoFrom">${options}</select></label>` +
      `<label>To pad<select id="autoTo">${options}</select></label>` +
      button("autoPreview", "Preview autoroute", "primary");
    if (netPads.length > 1) $("autoTo").selectedIndex = 1;
    on("autoPreview", async () => {
      const from = netPads[Number($("autoFrom").value)],
        to = netPads[Number($("autoTo").value)];
      if (!from || !to || from === to) throw Error("Choose two different pads on the selected net");
      const r = await api("autoroute", {
        ...revision(),
        action: "preview",
        id: $("autoId").value,
        net: $("autoNet").value,
        width: read("autoWidth"),
        grid: read("autoGrid"),
        layer: read("autoLayer"),
        from: [from.x, from.y],
        to: [to.x, to.y],
      });
      trace = r.trace;
      review(r);
      drawBoard();
    });
  });
  on("start", () => {
    review(null);
    points = [];
    trace = { id: "route_" + state.revision, net: current.net, width: current.width };
    drawBoard();
    note("Pick a starting pad, then choose bends and a target pad.");
  });
  const markers = () => {
    svg.querySelector("[data-draft]")?.remove();
    svg.insertAdjacentHTML(
      "beforeend",
      `<g data-draft="1" pointer-events="none">${poly(points, 0.24, "#fff")}${points.map(([x, y]) => `<circle cx="${x}" cy="${h - y}" r=".4" fill="#fff"/>`).join("")}</g>`,
    );
    write();
  };
  on("back", () => {
    points.pop();
    markers();
  });
  svg.onclick = (e) =>
    run(async () => {
      if (pending) throw Error("Apply or discard the route preview first");
      if ($("layerPoints")) {
        const route = JSON.parse($("layerPoints").value),
          index = read("viaIndex");
        if (!Number.isInteger(index) || index < 1 || index >= route.length)
          throw Error("Choose a waypoint after the start and before the end");
        const [x, y] = mapPoint(svg, e);
        const via = [Math.round(2 * x) / 2, Math.round(2 * (h - y)) / 2];
        route.splice(index, route.length === 2 ? 0 : 1, via);
        $("layerPoints").value = JSON.stringify(route);
        svg.querySelector("[data-draft]")?.remove();
        svg.insertAdjacentHTML(
          "beforeend",
          `<g data-draft="1" pointer-events="none"><circle cx="${via[0]}" cy="${h - via[1]}" r=".58" fill="#78bed7" stroke="#fff" stroke-width=".15"/></g>`,
        );
        dirty = true;
        note("Via at " + via.join(", ") + " mm · Preview layer change to check the route");
        return;
      }
      const t = e.target.closest("[data-trace]"),
        pad = e.target.closest("[data-pad]");
      if (t && !points.length) {
        trace = traces[t.dataset.trace];
        drawBoard();
        note("Editing " + trace.id);
        return;
      }
      if (!$("track")) throw Error("Select a trace to return to the route inspector");
      if (pad) {
        const p = board.pads[pad.dataset.pad];
        if (!points.length) {
          if (!trace) {
            const match = traces.find((t) => t.net === p.net);
            $("track").value = match?.id || "route_" + state.revision;
          }
          $("net").value = p.net;
        }
        if ($("net").value !== p.net) throw Error("Target belongs to another net");
        points.push([p.x, p.y]);
        markers();
        if (points.length > 1) await preview();
      } else {
        const [x, y] = mapPoint(svg, e);
        points.push([Math.round(2 * x) / 2, Math.round(2 * (h - y)) / 2]);
        markers();
      }
    });
}
function panel(title, content) {
  $("canvas").innerHTML = `<div class="panel"><h2>${esc(title)}</h2>${content}</div>`;
  $("canvas").scrollTop = 0;
}
async function catalog(query = "") {
  const data = await api("catalog", { action: "search", library, query });
  library = data.library;
  $("tools").innerHTML =
    button("export", "Save library") +
    button("load", "Open library") +
    '<input type="file" id="libfile" accept=".json" hidden>';
  panel(
    "Component library",
    field("query", "Search name, model or footprint", query, "text") +
      button("search", "Search") +
      head("Revision " + library.revision) +
      (data.components
        .map(
          (p, i) =>
            `<button class="list" data-record="${i}"><b>${esc(p.name)}</b><span>${esc(p.model || val(p))} · ${esc(p.footprint || "No package")}</span></button>`,
        )
        .join("") || "<p>No matching components</p>"),
  );
  const select = (p) => {
    $("properties").innerHTML =
      head("Library record") +
      '<label>Component JSON<textarea id="record" rows="10"></textarea></label><div class="row">' +
      button("store", "Upsert", "primary") +
      button("remove", "Remove") +
      "</div>" +
      head("Add to schematic") +
      field("reference", "New reference", p.type + (layout.parts.length + 1), "text") +
      button("insert", "Place component");
    $("record").value = JSON.stringify(p, null, 2);
    const modify = async (fields) => {
      const next = await api("catalog", { library, expectedRevision: library.revision, ...fields });
      library = next.library;
      await catalog();
      note("Library revision " + library.revision + " · Save library to keep changes");
    };
    on("store", () => modify({ action: "upsert", component: JSON.parse($("record").value) }));
    on("remove", () => modify({ action: "remove", id: p.id }));
    on("insert", async () => {
      const name = $("reference").value;
      if (layout.parts.some((p) => p.id === name || p.name === name))
        throw Error("Use a new reference");
      const result = await api("catalog", {
        action: "instantiate",
        library,
        id: p.id,
        expectedRevision: library.revision,
        project: state.project,
        part: { name, id: name, sheet: selected?.sheet || layout.sheets[0].id },
      });
      await show("Schematic");
      await edit({
        op: "put",
        collection: "parts",
        item: { ...result.changes[0].after, x: 120, y: 120 },
      });
    });
  };
  for (const b of document.querySelectorAll("[data-record]"))
    b.onclick = () => select(data.components[b.dataset.record]);
  select(
    data.components[0] || {
      id: "r1k",
      type: "R",
      symbol: "R",
      name: "1k resistor",
      footprint: "AXIAL_10",
      value: 1000,
    },
  );
  on("search", () => catalog($("query").value));
  on("export", () => saveJson("components", library));
  on("load", () => $("libfile").click());
  $("libfile").onchange = (e) =>
    run(async () => {
      const next = await api("catalog", {
        action: "list",
        library: await readFile(e.target.files[0]),
      });
      library = next.library;
      await catalog();
      note("Library loaded");
    });
}
function analysis() {
  $("properties").innerHTML =
    head("Circuit analysis") +
    '<label>Analysis<select id="analysis"><option value="op">Operating point</option><option value="dc">DC sweep</option><option value="tran">Adaptive transient</option></select></label><div id="dcSettings">' +
    field("source", "Sweep source", "V1", "text") +
    field("stop", "Stop", 5) +
    field("step", "Step", 0.1) +
    head("Optional diode to ground") +
    field("node", "Anode net (blank for none)", "", "text") +
    field("isat", "Saturation current (A)", 1e-12) +
    '</div><div id="timeSettings" hidden><p>Edit the local analysis circuit. This leaves project wiring unchanged.</p>' +
    field("timeStep", "Output interval (s)", 5e-7) +
    field("timeSteps", "Samples", 80) +
    field("relTol", "Relative tolerance", 0.001) +
    '<label>Components (JSON)<textarea id="timeCircuit" rows="8"></textarea></label></div>' +
    button("solve", "Run analysis", "primary");
  $("timeCircuit").value = JSON.stringify(state.report.components, null, 2);
  $("analysis").onchange = () => {
    const transient = $("analysis").value === "tran";
    $("dcSettings").hidden = transient;
    $("timeSettings").hidden = !transient;
    note(
      transient
        ? "Fixed output interval · adaptive internal steps · SI units"
        : directions.Analysis,
    );
  };
  panel(
    "DC operating point",
    "Run the solver on the current project. Add a diode by entering its anode net.",
  );
  on("solve", async () => {
    panel("Circuit analysis", "Solving…");
    try {
      if ($("analysis").value === "tran") {
        const r = await api("transient", {
          components: JSON.parse($("timeCircuit").value),
          step: read("timeStep"),
          steps: read("timeSteps"),
          reltol: read("relTol"),
        });
        const { samples, adaptive, residuals } = r;
        const signals = Object.keys(samples[0].voltages).filter((n) => n !== "0");
        panel(
          "Adaptive transient",
          `<p>${samples.length} samples · ${adaptive.accepted} steps accepted · ${adaptive.rejected} rejected</p>
          <label>Voltage<select id="signal">${signals.map((n) => `<option>${esc(n)}</option>`).join("")}</select></label>
          <div id="graph"></div><label>Sample cursor<input type="range" min="0" max="${samples.length - 1}" value="0" id="cursor"></label>
          <p id="reading"></p><p>KCL ${fmt(residuals.maxKcl)} A · KVL ${fmt(residuals.maxKvl)} V</p>` +
            button("export", "Save samples"),
        );
        const plot = () => {
          const key = $("signal").value;
          const series = samples.map((s) => s.voltages[key]);
          const low = series.reduce((a, b) => Math.min(a, b)),
            high = series.reduce((a, b) => Math.max(a, b));
          const x = (i) => 78 + (460 * i) / Math.max(1, series.length - 1);
          const y = (v) => (high === low ? 100 : 180 - ((v - low) * 160) / (high - low));
          const idx = read("cursor");
          $("graph").innerHTML =
            `<svg viewBox="0 0 560 214" role="img" aria-label="Voltage vs time"><g style="font-size:10px"><text x="73" y="23" text-anchor="end">${fmt(high)} V</text><text x="73" y="180" text-anchor="end">${fmt(low)} V</text><text x="78" y="200">${fmt(samples[0].time)} s</text><text x="538" y="200" text-anchor="end">${fmt(samples.at(-1).time)} s</text></g><path d="M78 10 V180 H545" stroke="#7891a2" fill="none"/><polyline points="${series.map((v, i) => x(i) + "," + y(v)).join(" ")}" fill="none" stroke="#67e0c3" stroke-width="2"/><circle cx="${x(idx)}" cy="${y(series[idx])}" r="5" fill="#ffc777"/></svg>`;
          $("reading").textContent =
            fmt(samples[idx].time) +
            " s · " +
            key +
            " = " +
            fmt(series[idx]) +
            " V · range " +
            fmt(low) +
            " to " +
            fmt(high) +
            " V";
        };
        $("signal").onchange = plot;
        $("cursor").oninput = plot;
        plot();
        on("export", () => saveJson("transient", r));
        note("Transient analysis complete");
        return;
      }
      const components = state.report.components.slice(),
        node = $("node").value.trim();
      if (node && !components.some((c) => c.a === node || c.b === node))
        throw Error("Choose an existing anode net");
      if (node) components.push({ type: "D", name: "D1", a: node, b: "0", is: read("isat"), n: 1 });
      const input = { components };
      if ($("analysis").value === "dc")
        input.sweep = {
          type: "dc",
          source: $("source").value,
          start: 0,
          stop: read("stop"),
          step: read("step"),
        };
      const result = await api("nonlinear", input);
      const last = result.samples.at(-1);
      panel(
        "DC results",
        `<p>${result.samples.length} sample(s) · Final point · V</p>` +
          Object.entries(last.voltages)
            .map(([key, v]) => `<h2>${esc(key)} &nbsp; <strong>${fmt(v)} V</strong></h2>`)
            .join("") +
          head("Residuals") +
          `<p>KCL ${fmt(result.residuals.maxKcl)} A · KVL ${fmt(result.residuals.maxKvl)} V</p>` +
          button("export", "Save samples"),
      );
      on("export", () => saveJson("dc", result));
      note("DC analysis complete");
    } catch (e) {
      panel("Analysis stopped", esc(e.message));
      throw e;
    }
  });
}
async function mechanical() {
  const status = await api("mechanical", { action: "status" });
  panel(
    "Mechanical fit",
    status.available
      ? "Check the board and component envelopes, then verify the STEP round trip."
      : "OCCT solid modeling is unavailable in this build.",
  );
  if (!status.available) return;
  if (!board) {
    panel("Mechanical fit", "This project has no board.");
    return;
  }
  $("properties").innerHTML =
    head("Enclosure") +
    field("outerX", "Outer width", board.width + 8) +
    field("outerY", "Outer height", board.height + 8) +
    field("outerZ", "Depth", 24) +
    field("wall", "Wall thickness", 2) +
    field("base", "Base thickness", 2) +
    field("lid", "Lid thickness", 2) +
    '<label class="check"><input type="checkbox" id="detailed" checked> Build detailed footprint primitives</label>' +
    '<label>Additional mounting holes (JSON)<textarea id="mounts">[]</textarea></label>' +
    "<p>Detailed geometry models footprint bodies and leads. Add holes as objects with x, y, and diameter in mm.</p>" +
    button("check", "Check fit + STEP", "primary");
  on("check", async () => {
    panel("Mechanical fit", "Checking solid intersections and STEP import…");
    try {
      const r = await api("mechanical", {
        project: state.project,
        housing: {
          width: read("outerX"),
          height: read("outerY"),
          depth: read("outerZ"),
          wall: read("wall"),
          base: read("base"),
          lid: read("lid"),
        },
        detailed: $("detailed").checked,
        mountingHoles: JSON.parse($("mounts").value),
        stepRoundtrip: true,
      });
      const { step, ...report } = r;
      panel(
        r.valid ? "Fit verified" : "Mechanical conflict",
        head("STEP round trip") +
          `<h2><strong>${r.step_roundtrip.solid_count}</strong> solids · ${fmt(r.step_roundtrip.volume_mm3)} mm³</h2>
         <p>Volume difference ${fmt(r.step_roundtrip.volume_error_mm3)} mm³</p>
         <p>${r.components_checked} components · ${r.drills.length} drilled holes · ${r.detailed ? "detailed body and lead solids" : "body envelope solids"}</p>` +
          (r.valid ? "" : `<pre class="bad">${esc(JSON.stringify(r.violations, null, 2))}</pre>`) +
          `<details><summary>Inspection data</summary><pre>${esc(JSON.stringify(report, null, 2))}</pre></details>` +
          (r.valid && step ? button("export", "Save STEP") : ""),
      );
      if (r.valid && step) on("export", () => download(state.project.id + ".step", step));
      note(r.valid ? "STEP readback complete" : "Inspect the clearance findings", !r.valid);
    } catch (e) {
      panel("Check stopped", esc(e.message));
      throw e;
    }
  });
}
async function readFile(file) {
  if (!file || file.size > 1048576) throw Error("Choose a JSON file up to 1 MiB");
  return JSON.parse(await file.text());
}
for (const b of document.querySelectorAll("[data-tab]"))
  b.onclick = () => run(() => show(b.dataset.tab));
on("new", async () => {
  if (!confirm("Replace the in-memory project with an empty schematic? Save any changes first."))
    return;
  const next = await api("eda", {
    action: "create",
    id: "untitled",
    design: { sheets: [{ id: "main" }], parts: [], wires: [], junctions: [] },
  });
  tab = "Schematic";
  zoom = 1;
  await refresh(next);
  note("Add parts and a junction for ground. Connect the terminal dots.");
});
on("open", () => $("file").click());
$("file").onchange = (e) =>
  run(async () => {
    const file = e.target.files[0];
    e.target.value = "";
    const next = await api("studio", { action: "open", project: await readFile(file) });
    tab = "Schematic";
    await refresh(next);
    note("Project loaded");
  });
on("save", () => saveJson(state.project.id + ".r" + state.revision, state.project));
on("cancel", async () => {
  await refresh(shared ? await api("live", { action: "read" }) : state);
  note("Preview discarded");
});
for (const action of ["apply", "undo", "redo"])
  on(action, async () => {
    const request = { action, ...revision() };
    if (action === "apply") request.changes = pending.changes;
    if (shared) delete request.project;
    await refresh(await api(shared ? "live" : "eda", request));
    note(
      "Project revision " +
        state.revision +
        (shared ? " · Live project saved" : " · Save project to keep your work"),
    );
  });
document.addEventListener("keydown", (e) => {
  if (e.key === "Escape") {
    pin = null;
    if (pending) $("cancel").click();
    else run(() => refresh());
    return;
  }
  if (e.target.matches("input,textarea,select") || !(e.ctrlKey || e.metaKey)) return;
  const id = { z: e.shiftKey ? "redo" : "undo", y: "redo", Enter: "apply", s: "save", o: "open" }[
    e.key
  ];
  if (id) {
    e.preventDefault();
    $(id).click();
  }
});
run(async () => {
  if (!token) throw Error("Open the complete URL printed by openscad-eda-studio");
  if (shared) {
    $("open").hidden = $("new").hidden = true;
    await refresh(await api("live", { action: "read" }));
    note("Shared project · Changes sync with Qt and MCP");
    let polling = false;
    setInterval(async () => {
      if (polling || working || drag) return;
      polling = true;
      try {
        const latest = await api("live", { action: "read" });
        if (working || drag || latest.revision <= state.revision) return;
        if (pending || dirty || points.length || pin) {
          $("apply").disabled = true;
          $("cancel").disabled = false;
          note(
            "New revision " + latest.revision + " available · Discard local edits to reload",
            true,
          );
        } else
          await run(async () => {
            await refresh(latest);
            note("Synced revision " + state.revision);
          });
      } catch (e) {
        note(e.message, true);
      } finally {
        polling = false;
      }
    }, 400);
    return;
  }
  await refresh(await api("studio", { action: "demo" }));
  note("Local project · Select a component or edit its properties");
});
