"use strict";
const DATA = JSON.parse(document.getElementById("samples").textContent);
const palette = [
  "#71ddd0",
  "#88a8ff",
  "#ffb66f",
  "#d79aff",
  "#f07891",
  "#8ce38c",
  "#5ec4f5",
  "#f1df79",
  "#ff8c66",
  "#8ea4b8",
  "#c5a6ff",
  "#62d1ad",
  "#ed8dcc",
  "#b8cb64",
  "#6fb7ff",
  "#ffce94",
];
const traces = DATA.traces;
const colors = new Map(
  traces.map((s, i) => [s.name, palette[i % palette.length]]),
);
const active = new Set(DATA.initial);
const logAxis = DATA.analysis === "ac";
const plot = document.getElementById("plot"),
  ctx = plot.getContext("2d");
const tooltip = document.getElementById("tooltip"),
  readout = document.getElementById("readout");
let fullMin = DATA.xMin,
  fullMax = DATA.xMax,
  viewMin = fullMin,
  viewMax = fullMax,
  drag = null,
  hoverX = null;
const xTransform = (x) => (logAxis ? Math.log10(x) : x);
const xInverse = (x) => (logAxis ? Math.pow(10, x) : x);
function fmt(v, unit = "") {
  if (!Number.isFinite(v)) return "—";
  let a = Math.abs(v),
    s;
  if (a === 0) s = "0";
  else if (a >= 1e4 || a < 1e-3) s = v.toExponential(3);
  else s = Number(v.toPrecision(5)).toString();
  return s + (unit ? " " + unit : "");
}
function axisText(v) {
  if (logAxis) {
    const hz = Number(v.toPrecision(8));
    if (hz >= 1e6) return fmt(hz / 1e6, "MHz");
    if (hz >= 1e3) return fmt(hz / 1e3, "kHz");
    return fmt(hz, "Hz");
  }
  if (DATA.analysis === "tran") {
    if (Math.abs(v) < 1e-3) return fmt(v * 1e6, "µs");
    if (Math.abs(v) < 1) return fmt(v * 1e3, "ms");
    return fmt(v, "s");
  }
  return fmt(v, DATA.xUnit || "");
}
function niceRange(values) {
  let min = values.reduce((a, b) => Math.min(a, b), Infinity),
    max = values.reduce((a, b) => Math.max(a, b), -Infinity);
  if (!Number.isFinite(min) || !Number.isFinite(max)) return [-1, 1];
  if (min === max) {
    let pad = Math.abs(min) * 0.08 || 1;
    return [min - pad, max + pad];
  }
  let pad = (max - min) * 0.08;
  return [min - pad, max + pad];
}
function selected() {
  return traces.filter((s) => active.has(s.name));
}
function setTitle() {
  document.getElementById("title").textContent =
    DATA.title || "Circuit Waveforms";
  document.getElementById("mode").textContent =
    DATA.analysis === "ac"
      ? "AC · Bode"
      : DATA.analysis === "dc"
        ? "DC · Sweep"
        : "Transient";
  document.getElementById("subtitle").textContent =
    DATA.samples + " samples · " + traces.length + " available traces";
  document.getElementById("chartTitle").textContent =
    DATA.analysis === "ac" ? "Frequency response" : "Signal response";
  document.getElementById("chartMeta").textContent = logAxis
    ? "Logarithmic frequency axis · dB magnitude and phase in degrees"
    : DATA.analysis === "dc"
      ? "DC sweep · linear axis"
      : "Transient response · linear time axis";
}
function buildSignals() {
  const box = document.getElementById("signals");
  box.replaceChildren();
  for (const s of traces) {
    const label = document.createElement("label");
    label.className = "signal";
    const input = document.createElement("input");
    input.type = "checkbox";
    input.checked = active.has(s.name);
    input.setAttribute("aria-label", "Show " + s.name);
    input.addEventListener("change", () => {
      if (input.checked) active.add(s.name);
      else active.delete(s.name);
      updateCount();
      draw();
    });
    const swatch = document.createElement("span");
    swatch.className = "swatch";
    swatch.style.background = colors.get(s.name);
    const name = document.createElement("span");
    name.className = "siglabel";
    name.textContent = s.name;
    label.append(input, swatch, name);
    box.append(label);
  }
  updateCount();
}
function updateCount() {
  document.getElementById("signalCount").textContent =
    active.size + " selected";
  if (!active.size) tooltip.style.display = "none";
  if (!active.size || hoverX === null)
    readout.textContent = active.size
      ? "Move over the plot or use the arrow keys to inspect samples."
      : "Select a signal to display values.";
  draw();
}
function getLayout() {
  const w = plot.clientWidth,
    h = plot.clientHeight,
    dpr = window.devicePixelRatio || 1;
  if (
    plot.width !== Math.round(w * dpr) ||
    plot.height !== Math.round(h * dpr)
  ) {
    plot.width = Math.round(w * dpr);
    plot.height = Math.round(h * dpr);
  }
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  const left = w < 500 ? 54 : 68,
    right = 18,
    top = 20,
    bottom = 38,
    gap = DATA.analysis === "ac" ? 34 : 0,
    panelH = (h - top - bottom - gap) / (DATA.analysis === "ac" ? 2 : 1);
  return {
    w,
    h,
    left,
    right,
    top,
    bottom,
    gap,
    panelH,
    plotW: w - left - right,
  };
}
function draw() {
  if (!ctx) return;
  const L = getLayout(),
    { w, h, left, right, top, bottom, gap, panelH, plotW } = L;
  ctx.clearRect(0, 0, w, h);
  const x0 = xTransform(viewMin),
    x1 = xTransform(viewMax);
  const sx = (x) => left + ((xTransform(x) - x0) / (x1 - x0)) * plotW;
  const activeTraces = selected();
  const panels =
    DATA.analysis === "ac"
      ? [
          { key: "db", label: "Magnitude · dB" },
          { key: "phase", label: "Phase · °" },
        ]
      : [
          {
            key: "value",
            label:
              "Value · " +
              ([...new Set(activeTraces.map((s) => s.unit))].join(" / ") ||
                "V / A"),
          },
        ];
  for (let pi = 0; pi < panels.length; pi++) {
    const panel = panels[pi],
      py = top + pi * (panelH + gap),
      ph = panelH;
    let vals = [];
    for (const s of activeTraces) {
      const arr =
        panel.key === "db" ? s.db : panel.key === "phase" ? s.phase : s.value;
      for (const p of arr)
        if (p && p.x >= viewMin && p.x <= viewMax) vals.push(p.y);
    }
    let [ymin, ymax] = niceRange(vals);

    const sy = (y) => py + ph - ((y - ymin) / (ymax - ymin)) * ph;
    ctx.strokeStyle = "#29394b";
    ctx.lineWidth = 1;
    ctx.fillStyle = "#8fa3b9";
    ctx.font = "11px ui-monospace,monospace";
    ctx.textAlign = "right";
    ctx.textBaseline = "middle";
    for (let i = 0; i <= 4; i++) {
      const y = py + (ph * i) / 4;
      ctx.beginPath();
      ctx.moveTo(left, y);
      ctx.lineTo(w - right, y);
      ctx.stroke();
      const v = ymax - ((ymax - ymin) * i) / 4;
      ctx.fillText(fmt(v), left - 9, y, left - 11);
    }
    ctx.textAlign = "left";
    ctx.textBaseline = "top";
    ctx.fillStyle = "#9cb0c4";
    ctx.font = "11px system-ui,sans-serif";
    ctx.fillText(panel.label, left, py - 14);
    ctx.textAlign = "center";
    ctx.textBaseline = "top";
    const ticks = Math.max(2, Math.min(6, Math.floor(plotW / 92)));
    for (let i = 0; i <= ticks; i++) {
      const raw = xInverse(x0 + ((x1 - x0) * i) / ticks),
        x = left + (plotW * i) / ticks;
      ctx.beginPath();
      ctx.moveTo(x, py);
      ctx.lineTo(x, py + ph);
      ctx.stroke();
      ctx.fillStyle = "#8195aa";
      if (pi === panels.length - 1) {
        const label = axisText(raw);
        const half = ctx.measureText(label).width / 2;
        ctx.fillText(
          label,
          Math.min(w - half - 1, Math.max(half + 1, x)),
          py + ph + 8,
        );
      }
    }
    for (const s of activeTraces) {
      const points =
        panel.key === "db" ? s.db : panel.key === "phase" ? s.phase : s.value;
      ctx.beginPath();
      ctx.lineWidth = 1.8;
      ctx.lineJoin = "round";
      ctx.lineCap = "round";
      ctx.strokeStyle = colors.get(s.name);
      let started = false;
      for (const p of points) {
        if (!p || p.x < viewMin || p.x > viewMax) {
          started = false;
          continue;
        }
        const x = sx(p.x),
          y = sy(p.y);
        if (!started) {
          ctx.moveTo(x, y);
          started = true;
        } else ctx.lineTo(x, y);
      }
      ctx.stroke();
    }
    if (hoverX !== null && hoverX >= viewMin && hoverX <= viewMax) {
      const x = sx(hoverX);
      ctx.save();
      ctx.strokeStyle = "#dbe9f5aa";
      ctx.setLineDash([4, 4]);
      ctx.beginPath();
      ctx.moveTo(x, py);
      ctx.lineTo(x, py + ph);
      ctx.stroke();
      ctx.restore();
    }
  }
  document.getElementById("rangeText").textContent =
    "Visible range · " + axisText(viewMin) + " — " + axisText(viewMax);
  if (hoverX !== null) updateReadout(hoverX);
}
function nearest(points, x) {
  let lo = 0,
    hi = points.length;
  while (lo < hi) {
    const mid = (lo + hi) >> 1;
    if (points[mid].x < x) lo = mid + 1;
    else hi = mid;
  }
  if (lo === 0) return points[0];
  if (lo === points.length) return points[points.length - 1];
  return Math.abs(points[lo].x - x) < Math.abs(points[lo - 1].x - x)
    ? points[lo]
    : points[lo - 1];
}
function updateReadout(x) {
  const rows = [];
  for (const s of selected()) {
    let p;
    if (DATA.analysis === "ac") {
      const d = nearest(s.db.filter(Boolean), x),
        q = nearest(s.phase.filter(Boolean), x);
      if (d && q)
        rows.push({
          name: s.name,
          color: colors.get(s.name),
          value: fmt(d.y, "dB") + " · " + fmt(q.y, "°"),
        });
    } else {
      p = nearest(s.value.filter(Boolean), x);
      if (p)
        rows.push({
          name: s.name,
          color: colors.get(s.name),
          value: fmt(p.y, s.unit),
        });
    }
  }
  if (!rows.length) {
    readout.innerHTML =
      '<span class="hint">No active values at this position.</span>';
    return;
  }
  readout.replaceChildren();
  const xspan = document.createElement("span");
  xspan.textContent =
    (DATA.analysis === "ac"
      ? "f = "
      : DATA.analysis === "tran"
        ? "t = "
        : "sweep = ") + axisText(x);
  readout.append(xspan);
  for (const row of rows) {
    const span = document.createElement("span");
    span.textContent = row.name + "  " + row.value;
    span.style.color = row.color;
    readout.append(span);
  }
  tooltip.replaceChildren();
  const xel = document.createElement("div");
  xel.className = "tipx";
  xel.textContent =
    (DATA.analysis === "ac"
      ? "f = "
      : DATA.analysis === "tran"
        ? "t = "
        : "sweep = ") + axisText(x);
  tooltip.append(xel);
  for (const row of rows) {
    const line = document.createElement("div");
    line.className = "tiprow";
    const n = document.createElement("span");
    n.className = "tipname";
    n.textContent = row.name;
    const v = document.createElement("span");
    v.className = "tipvalue";
    v.textContent = row.value;
    line.append(n, v);
    tooltip.append(line);
  }
}
function pointerX(event) {
  const r = plot.getBoundingClientRect(),
    left = plot.clientWidth < 500 ? 54 : 68,
    right = 18,
    fraction = (event.clientX - r.left - left) / (r.width - left - right);
  return xInverse(
    xTransform(viewMin) +
      Math.max(0, Math.min(1, fraction)) *
        (xTransform(viewMax) - xTransform(viewMin)),
  );
}
plot.addEventListener("pointermove", (e) => {
  if (drag) {
    const innerWidth = plot.clientWidth - (plot.clientWidth < 500 ? 72 : 86),
      delta =
        ((e.clientX - drag.startX) / innerWidth) *
        (xTransform(drag.max) - xTransform(drag.min));
    setRange(xTransform(drag.min) - delta, xTransform(drag.max) - delta);
    draw();
    return;
  }
  if (!active.size) return;
  hoverX = snap(pointerX(e));
  draw();
  const r = plot.getBoundingClientRect(),
    tr = document.getElementById("plotwrap").getBoundingClientRect();
  tooltip.style.display = "block";
  tooltip.style.left =
    Math.max(
      2,
      Math.min(
        r.right - tr.left - tooltip.offsetWidth,
        e.clientX - tr.left + 13,
      ),
    ) + "px";
  tooltip.style.top =
    Math.max(
      8,
      Math.min(tr.height - tooltip.offsetHeight, e.clientY - tr.top - 20),
    ) + "px";
  draw();
});
plot.addEventListener("pointerleave", () => {
  if (!drag) {
    hoverX = null;
    tooltip.style.display = "none";
    draw();
  }
});
plot.addEventListener("pointerdown", (e) => {
  drag = { startX: e.clientX, min: viewMin, max: viewMax };
  plot.setPointerCapture(e.pointerId);
});
plot.addEventListener("pointerup", () => {
  drag = null;
});
plot.addEventListener(
  "wheel",
  (e) => {
    e.preventDefault();
    const anchor = pointerX(e),
      factor = e.deltaY > 0 ? 1.22 : 0.82,
      a = xTransform(anchor),
      lo = xTransform(viewMin),
      hi = xTransform(viewMax);
    setRange(a + (lo - a) * factor, a + (hi - a) * factor);
    draw();
  },
  { passive: false },
);
document.getElementById("resetBtn").addEventListener("click", () => {
  viewMin = fullMin;
  viewMax = fullMax;
  hoverX = null;
  tooltip.style.display = "none";
  updateCount();
});
document.getElementById("allBtn").addEventListener("click", () => {
  traces.forEach((s) => active.add(s.name));
  buildSignals();
  draw();
});
document.getElementById("noneBtn").addEventListener("click", () => {
  active.clear();
  buildSignals();
  draw();
});
function setRange(lo, hi) {
  const min = xTransform(fullMin),
    max = xTransform(fullMax),
    span = Math.min(hi - lo, max - min);
  if (span <= Math.max(1e-14, (max - min) / 1e6)) return;
  const start = Math.min(Math.max(lo, min), max - span);
  viewMin = start <= min ? fullMin : xInverse(start);
  viewMax = start + span >= max ? fullMax : xInverse(start + span);
}
const grid = traces.flatMap((t) =>
  (logAxis ? t.db : t.value).filter(Boolean).map((p) => p.x),
);
const axis = [...new Set(grid)].sort((a, b) => a - b).map((x) => ({ x }));
function snap(x) {
  return nearest(axis, x).x;
}
plot.addEventListener("pointercancel", () => {
  drag = null;
  tooltip.style.display = "none";
});
plot.addEventListener("keydown", (e) => {
  if (e.key === "Home") {
    document.getElementById("resetBtn").click();
    return;
  }
  if (e.key !== "ArrowLeft" && e.key !== "ArrowRight") return;
  e.preventDefault();
  const pos = hoverX === null ? -1 : axis.findIndex((p) => p.x === hoverX);
  let idx = pos < 0 ? 0 : pos + (e.key === "ArrowLeft" ? -1 : 1);
  idx = Math.max(0, Math.min(axis.length - 1, idx));
  hoverX = axis[idx].x;
  if (hoverX < viewMin || hoverX > viewMax) {
    const half = (xTransform(viewMax) - xTransform(viewMin)) / 2;
    setRange(xTransform(hoverX) - half, xTransform(hoverX) + half);
  }
  draw();
});
new ResizeObserver(draw).observe(plot);
setTitle();
buildSignals();
draw();
