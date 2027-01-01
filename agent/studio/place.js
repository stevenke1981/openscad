// The "Place component" dialog. Component files are read here and sent as text, the engine never gets
// a path. Values stay until the part is placed or the user clears them.
const placer = {
  component: null,
  files: { symbolLibrary: "", footprint: "", symbol: "" },
  symbols: [],
  edited: new Set(),
  nets: new Map(),
  ports: new Map(),
  queue: Promise.resolve(),
};
const placeDialog = $("placeDialog");

function say(text, bad = false) {
  $("placeMessage").textContent = text;
  $("placeMessage").className = bad ? "bad" : "";
}

// Dialog actions run one after the other and never beside a refresh of the page.
function placeAction(fn) {
  placer.queue = placer.queue.then(async () => {
    while (working) await new Promise((resolve) => setTimeout(resolve, 20));
    working = true;
    document.body.setAttribute("aria-busy", "true");
    $("placeApply").disabled = $("placeCheck").disabled = true;
    try {
      await fn();
    } catch (e) {
      say(explain(e.message), true);
    } finally {
      working = false;
      document.body.removeAttribute("aria-busy");
      $("placeApply").disabled = $("placeCheck").disabled = false;
    }
  });
}

async function readText(file) {
  if (file.size > requestLimit)
    throw Error(
      `${file.name} is ${(file.size / requestLimit).toFixed(1)} MiB, the limit is 1 MiB. In KiCad, copy the part alone into a new library`,
    );
  return file.text();
}

function option(value, text = value) {
  const item = document.createElement("option");
  item.value = value;
  item.textContent = text;
  return item;
}

// Values of the open project: sheets, named nets and the board.
function fillProject() {
  const sheet = $("placeSheet").value;
  $("placeSheet").replaceChildren(...state.design.sheets.map((s) => option(s.id)));
  if (state.design.sheets.some((s) => s.id === sheet)) $("placeSheet").value = sheet;
  // Unnamed nets get a name from their first endpoint. That name is not stable.
  $("placeNets").replaceChildren(
    option(noConnect),
    ...state.report.nets.filter((n) => !n.id.startsWith("auto:")).map((n) => option(n.name)),
  );
  const outline = state.design.board;
  $("placeNoBoard").hidden = !!outline;
  $("placeOnBoard").disabled = !outline;
  if (outline && !placer.edited.has("placeX")) $("placeX").value = outline.width / 2;
  if (outline && !placer.edited.has("placeY")) $("placeY").value = outline.height / 2;
  showBoard();
}

function showBoard() {
  const on = !!state.design.board && $("placeOnBoard").checked;
  $("placeBoardFields").hidden = !on;
  $("placeWidth").disabled = !$("placeRoute").checked;
}

function nextReference(component) {
  const prefix = component.reference || "U";
  const taken = new Set(state.design.parts.flatMap((p) => [p.name, p.id]));
  let number = 1;
  while (taken.has(prefix + number)) ++number;
  return prefix + number;
}

function pinInput(id, label, value, store, key, list) {
  const input = document.createElement("input");
  input.id = id;
  input.setAttribute("aria-label", label);
  if (list) input.setAttribute("list", list);
  input.autocomplete = "off";
  input.value = store.get(key) ?? value;
  input.oninput = () => store.set(key, input.value);
  return input;
}

function fillPins(component) {
  $("placePins").replaceChildren(
    ...componentPinList(component).map((pin, i) => {
      const row = document.createElement("tr");
      row.dataset.pin = pin.number;
      for (const text of [pin.number, pin.name]) {
        const cell = document.createElement("td");
        cell.textContent = text;
        row.append(cell);
      }
      const net = document.createElement("td");
      net.append(
        pinInput(
          "placeNet" + i,
          "Net of pin " + pin.number,
          pin.type === "no_connect" ? noConnect : "",
          placer.nets,
          pin.number,
          "placeNets",
        ),
      );
      const port = document.createElement("td");
      port.className = "port";
      port.append(pinInput("placePort" + i, "Model port of pin " + pin.number, "", placer.ports, pin.number));
      row.append(net, port);
      return row;
    }),
  );
}

// Name and port fields follow the model text until the user writes their own.
function showModel() {
  const on = $("placeSpiceOn").checked;
  $("placeSpiceBox").hidden = !on;
  $("placeDetails").classList.toggle("modelled", on);
  if (!placer.component) return;
  const defaults = modelDefaults(placer.component, $("placeSpice").value);
  if (!placer.edited.has("placeSpiceName")) $("placeSpiceName").value = defaults.name;
  for (const row of $("placePins").children) {
    const pin = row.dataset.pin;
    if (!placer.ports.has(pin)) row.querySelector(".port input").value = defaults.pins[pin] || "";
  }
}

function problem(view, text) {
  const line = document.createElement("p");
  line.textContent = text;
  view.replaceChildren(line);
}

async function showSymbol(component) {
  const view = $("placeSymbolView");
  if (!component.symbol.pins.length) return problem(view, "No pins. Choose a symbol file as well.");
  try {
    const made = await api("eda", { action: "create", id: "preview", design: previewDesign(component) });
    const s = (await api("editor", { action: "view", project: made.project })).layout.symbols.preview;
    const numbers = s.pins
      .map(
        (q) =>
          `<text class="muted" x="${(q.x + q.bodyX) / 2}" y="${(q.y + q.bodyY) / 2 - 1.5}" text-anchor="middle" stroke="none">${esc(q.number)}</text>`,
      )
      .join("");
    view.innerHTML = `<svg viewBox="${s.left - 8} ${s.top - 8} ${s.right - s.left + 16} ${s.bottom - s.top + 16}" role="img" aria-label="Symbol preview"><g stroke="#dbe7ee" stroke-width="1" fill="none" stroke-linejoin="round">${symbolArt(s)}${numbers}</g></svg>`;
  } catch (e) {
    problem(view, e.message);
  }
}

async function showFootprint(component) {
  const view = $("placeFootprintView");
  if (!component.land.pads.length)
    return problem(view, "No pads. Choose a footprint file to place the part on the board.");
  // The engine draws the copper of a part, and a part needs pins.
  if (!component.symbol.pins.length)
    return problem(view, "The footprint is read. Its pads are shown once a symbol is chosen.");
  try {
    const made = await api("eda", {
      action: "create",
      id: "preview",
      design: previewDesign(component, true),
    });
    view.innerHTML = footprintArt((await api("routing", { action: "view", project: made.project })).board);
  } catch (e) {
    problem(view, e.message);
  }
}

async function adopt(component) {
  placer.component = component;
  $("placeDetails").hidden = false;
  $("placeSymbolRow").hidden = placer.symbols.length < 2;
  $("placeSymbol").replaceChildren(...placer.symbols.map((name) => option(name)));
  $("placeSymbol").value = component.name;
  const fill = (id, value) => {
    if (!placer.edited.has(id)) $(id).value = value;
  };
  fill("placeName", nextReference(component));
  fill("placeValue", component.value);
  fill("placeLibrary", identifier(component.name));
  if (!placer.edited.has("placeOnBoard"))
    $("placeOnBoard").checked = component.land.pads.length > 0;
  fillPins(component);
  fillProject();
  showModel();
  say(
    component.symbol.pins.length
      ? "Every pin needs a net or (no connect). Existing nets are reused, other names become new nets."
      : "Now choose the symbol file of this part.",
  );
  await showSymbol(component);
  await showFootprint(component);
}

// A file that cannot be read leaves the earlier files and all fields as they are.
async function importFiles(files) {
  const args = { action: "import" };
  for (const key of ["symbolLibrary", "footprint", "symbol"]) if (files[key]) args[key] = files[key];
  const result = await api("component", args);
  placer.files = files;
  placer.symbols = result.symbols;
  $("placeImport").textContent = "";
  await adopt(result.component);
}

async function importDocument(text) {
  const component = JSON.parse(text);
  const checked = await api("component", { action: "check", component });
  if (!checked.valid)
    throw Error(
      checked.violations
        .slice(0, 4)
        .map((v) => v.item + ": " + v.message)
        .join("\n"),
    );
  placer.files = { symbolLibrary: "", footprint: "", symbol: "" };
  placer.symbols = [];
  $("placeSymbolFile").value = $("placeFootprintFile").value = "";
  $("placeImport").textContent = "";
  await adopt(component);
}

function chooseFile(input, use) {
  const file = input.files[0];
  if (!file) return;
  placeAction(async () => {
    try {
      await use(await readText(file));
    } catch (e) {
      input.value = "";
      $("placeImport").textContent = `${file.name}: ${e.message}`;
      say("That file was not used. Nothing else changed.", true);
    }
  });
}

function formValues(revision) {
  const pins = [...$("placePins").children].map((row) => ({
    number: row.dataset.pin,
    net: row.querySelector("td input").value,
    port: row.querySelector(".port input").value,
  }));
  return {
    revision,
    component: placer.component,
    name: $("placeName").value,
    value: $("placeValue").value,
    library: $("placeLibrary").value,
    sheet: $("placeSheet").value,
    height: $("placeHeight").value,
    nets: pins.map((p) => [p.number, p.net]),
    exclude: $("placeExclude").checked,
    model: $("placeSpiceOn").checked
      ? {
          text: $("placeSpice").value,
          name: $("placeSpiceName").value,
          pins: pins.map((p) => [p.number, p.port]),
        }
      : null,
    board:
      state.design.board && $("placeOnBoard").checked
        ? {
            x: $("placeX").value,
            y: $("placeY").value,
            rotation: $("placeRotation").value,
            side: $("placeSide").value,
            overhang: $("placeOverhang").checked,
            route: $("placeRoute").checked,
            width: $("placeWidth").value,
          }
        : null,
  };
}

// Same two steps as the Qt dialog: "place" proposes the changes, "apply" publishes one revision.
async function placeNow(checkOnly) {
  if (!placer.component) throw Error("Choose a symbol file or a saved component first");
  if (pending) throw Error("Apply or discard the preview on the page first");
  const tool = shared ? "live" : "eda";
  const project = shared ? {} : { project: state.project };
  const revision = shared ? (await api("live", { action: "read" })).revision : state.revision;
  const request = placeRequest(formValues(revision));
  say("Checking…");
  const result = await api(tool, { ...request, ...project });
  if (!result.valid) return say("Not placed:\n" + findingLines(result.report), true);
  if (checkOnly) return say(`Checks passed. ${result.changes.length} changes ready.`);
  const applied = await api(tool, {
    action: "apply",
    expectedRevision: revision,
    changes: result.changes,
    ...project,
  });
  placeDialog.close();
  clearPlacer();
  selected = { id: request.part.id };
  await refresh(applied);
  note(`Placed ${request.part.name} · Project revision ${state.revision}. Undo removes it.`);
}

function clearPlacer() {
  $("placeForm").reset();
  placer.component = null;
  placer.files = { symbolLibrary: "", footprint: "", symbol: "" };
  placer.symbols = [];
  placer.edited.clear();
  placer.nets.clear();
  placer.ports.clear();
  $("placePins").replaceChildren();
  $("placeSymbolView").replaceChildren();
  $("placeFootprintView").replaceChildren();
  $("placeImport").textContent = "";
  $("placeDetails").hidden = $("placeSymbolRow").hidden = true;
  showModel();
  say("");
}

$("placeOpen").onclick = () => {
  if (!state) return;
  fillProject();
  placeDialog.showModal();
};
$("placeClose").onclick = () => placeDialog.close();
$("placeReset").onclick = () => {
  clearPlacer();
  fillProject();
  $("placeSymbolFile").focus();
};
$("placeCheck").onclick = () => placeAction(() => placeNow(true));
$("placeForm").onsubmit = (e) => {
  e.preventDefault();
  placeAction(() => placeNow(false));
};
$("placeForm").oninput = (e) => {
  // The last result belongs to the values before this edit.
  say("");
  if (e.target.id) placer.edited.add(e.target.id);
  if (["placeOnBoard", "placeRoute"].includes(e.target.id)) showBoard();
  if (["placeExclude", "placeSpiceOn", "placeSpice"].includes(e.target.id)) showModel();
};
$("placeSymbolFile").onchange = (e) =>
  chooseFile(e.target, async (text) => {
    await importFiles({ ...placer.files, symbolLibrary: text, symbol: "" });
    $("placeComponentFile").value = "";
  });
$("placeFootprintFile").onchange = (e) =>
  chooseFile(e.target, async (text) => {
    await importFiles({ ...placer.files, footprint: text });
    $("placeComponentFile").value = "";
  });
$("placeComponentFile").onchange = (e) => chooseFile(e.target, importDocument);
$("placeSymbol").onchange = (e) =>
  placeAction(() => importFiles({ ...placer.files, symbol: e.target.value }));
$("placeSpiceFile").onchange = (e) =>
  chooseFile(e.target, async (text) => {
    $("placeSpice").value = text;
    showModel();
  });
