// Optional Playwright client. Pass the built server and a fresh screenshots directory.
const { chromium } = require("playwright");
const { spawn } = require("node:child_process");
const { once } = require("node:events");
const { createInterface } = require("node:readline");
const { mkdirSync, mkdtempSync, rmSync } = require("node:fs");
const path = require("node:path");
const assert = require("node:assert/strict");

// A KiCad library with two symbols, one pin named like markup, and a matching footprint.
const hostile = "<img src=x onerror=window.pwned=1>";
const symbols = `(kicad_symbol_lib (version 20231120) (generator "t")
  (symbol "Probe" (property "Reference" "J" (at 0 7.62 0)) (property "Value" "Probe" (at 0 -7.62 0))
    (symbol "Probe_1_1"
      (rectangle (start -3.81 5.08) (end 3.81 -5.08) (stroke (width 0.254)) (fill (type background)))
      (pin passive line (at -6.35 2.54 0) (length 2.54) (name "${hostile}") (number "1"))
      (pin passive line (at -6.35 -2.54 0) (length 2.54) (name "OUT") (number "2"))
      (pin passive line (at 6.35 0 180) (length 2.54) (name "SHIELD") (number "3"))))
  (symbol "Spare" (property "Reference" "U" (at 0 5 0)) (property "Value" "Spare" (at 0 -5 0))
    (symbol "Spare_1_1" (pin passive line (at -5.08 0 0) (length 2.54) (name "A") (number "1")))))
`;
const footprint = `(footprint "Probe_FP" (version 20240108) (generator "t") (layer "F.Cu") (attr smd)
  (fp_rect (start -3.2 -2) (end 3.2 2) (stroke (width 0.05) (type default)) (fill no) (layer "F.CrtYd"))
  (pad "1" smd roundrect (at -2 -0.9) (size 1.6 1) (layers "F.Cu" "F.Mask") (roundrect_rratio 0.25))
  (pad "2" smd rect (at -2 0.9) (size 1.6 1) (layers "F.Cu" "F.Mask"))
  (pad "3" thru_hole circle (at 1.9 0) (size 1.8 1.8) (drill 1) (layers "*.Cu" "*.Mask")))
`;

// Import, preview and place through the dialog on a shared project.
async function place(exe, dir) {
  mkdirSync(dir, { recursive: true });
  const workspace = mkdtempSync(path.join(dir, "studio-place-"));
  const child = spawn(exe, ["--root", workspace], {
    windowsHide: true,
    stdio: ["ignore", "pipe", "inherit"],
  });
  const exited = once(child, "exit");
  let browser;
  try {
    const [url] = await once(createInterface({ input: child.stdout }), "line");
    browser = await chromium.launch({ executablePath: process.env.CHROME_BIN, headless: true });
    const page = await browser.newPage({ viewport: { width: 1280, height: 800 } });
    page.setDefaultTimeout(9000);
    const errors = [],
      sent = [];
    page.on("pageerror", (e) => errors.push(e.message));
    page.on("dialog", (d) => errors.push("unexpected " + d.type()));
    page.on("request", (r) => {
      if (r.method() === "POST") sent.push(JSON.parse(r.postData()));
    });
    const ready = () =>
      page.waitForFunction(() => document.body.getAttribute("aria-busy") !== "true");
    const click = async (id) => {
      await page.locator("#" + id).click();
      await ready();
    };
    const wait = async (selector, phrase) =>
      page.waitForFunction(
        ([s, p]) => document.querySelector(s)?.textContent.includes(p),
        [selector, phrase],
      );
    const shot = (name) => page.screenshot({ path: path.join(dir, name + ".png") });
    const choose = async (id, name, text) => {
      await page.setInputFiles("#" + id, { name, mimeType: "text/plain", buffer: Buffer.from(text) });
      await ready();
    };
    const lastPlace = () => sent.filter((r) => r.arguments.action === "place").at(-1).arguments;
    await page.goto(url);
    await ready();
    await wait("#project", "Rev 0");
    await click("placeOpen");
    assert.equal(await page.locator("#placeDialog").evaluate((d) => d.open), true);
    assert.equal(await page.locator("#placeDetails").isVisible(), false);
    assert.equal(await page.evaluate(() => document.activeElement.id), "placeSymbolFile");
    await shot("place-empty");
    // The footprint may come first. It alone gives no part yet.
    await choose("placeFootprintFile", "Probe_FP.kicad_mod", footprint);
    await wait("#placeSymbolView", "No pins");
    await wait("#placeFootprintView", "once a symbol is chosen");
    await click("placeReset");
    await choose("placeSymbolFile", "probe.kicad_sym", symbols);
    await wait("#placeFootprintView", "No pads");
    await choose("placeFootprintFile", "Probe_FP.kicad_mod", footprint);
    await page.locator("#placeFootprintView svg").waitFor();
    await page.locator("#placeSymbolView svg").waitFor();
    assert.equal(await page.locator("#placeSymbolRow").isVisible(), true);
    assert.equal(await page.locator("#placeFootprintView [data-pad]").count(), 3);
    assert.equal(await page.locator("#placePins tr").count(), 3);
    assert.equal(await page.inputValue("#placeName"), "J1");
    assert.equal(await page.locator("#placeSpiceBox").isVisible(), false);
    assert.equal(await page.locator("#placePort0").isVisible(), false);
    await shot("place-preview");
    // Another symbol of the library and back. Typed values stay.
    await page.fill("#placeName", "J9");
    await page.selectOption("#placeSymbol", "Spare");
    await wait("#placePins", "A");
    await ready();
    assert.equal(await page.locator("#placePins tr").count(), 1);
    await page.selectOption("#placeSymbol", "Probe");
    await page.waitForFunction(() => document.querySelectorAll("#placePins tr").length === 3);
    await ready();
    assert.equal(await page.inputValue("#placeName"), "J9");
    await click("placeCheck");
    await wait("#placeMessage", "unconnected pin");
    await page.fill("#placeNet0", "mid");
    // A net name the project cannot hold is explained, and nothing typed is lost.
    await page.fill("#placeNet1", hostile);
    await page.fill("#placeNet2", "(no connect)");
    await click("placeCheck");
    await wait("#placeMessage", "letters, digits");
    assert.equal(await page.inputValue("#placeNet1"), hostile);
    await page.fill("#placeNet1", "sig_1");
    assert.equal(await page.textContent("#placeMessage"), "");
    await page.fill("#placeHeight", "2.4");
    await page.fill("#placeY", "26");
    await click("placeCheck");
    await wait("#placeMessage", "Checks passed");
    await shot("place-dialog");
    await page.locator("#placeFootprintView").scrollIntoViewIfNeeded();
    await page.locator(".dialog-body").evaluate((d) => (d.scrollTop = d.scrollHeight));
    await shot("place-board-fields");

    // Escape closes, nothing is lost and no preview of the page is touched.
    await page.keyboard.press("Escape");
    assert.equal(await page.locator("#placeDialog").evaluate((d) => d.open), false);
    await click("placeOpen");
    assert.equal(await page.inputValue("#placeNet1"), "sig_1");
    assert.equal(await page.inputValue("#placeName"), "J9");

    // Files that cannot be used leave everything as it is.
    await choose("placeSymbolFile", "bad.kicad_sym", "(kicad_symbol_lib");
    await wait("#placeImport", "bad.kicad_sym");
    assert.equal(await page.locator("#placePins tr").count(), 3);
    await choose("placeFootprintFile", "big.kicad_mod", " ".repeat(1048577));
    await wait("#placeImport", "limit is 1 MiB");
    await choose("placeComponentFile", "bad.json", "{}");
    await wait("#placeImport", "bad.json");

    // New fields are sent only when chosen. The core of this build may not take them yet.
    assert.deepEqual(Object.keys(lastPlace().placement).sort(), ["rotation", "x", "y"]);
    await page.selectOption("#placeSide", "bottom");
    await page.locator("#placeOverhang").check();
    await page.fill("#placeRotation", "30");
    await page.locator("#placeSpiceOn").check();
    await page.fill("#placeSpice", ".SUBCKT DIV a b c\n.ENDS");
    assert.equal(await page.inputValue("#placeSpiceName"), "DIV");
    assert.equal(await page.inputValue("#placePort2"), "c");
    await page.locator("#placePins").scrollIntoViewIfNeeded();
    await shot("place-model");
    await click("placeCheck");
    const { placement, model, part } = lastPlace();
    assert.equal(placement.side, "bottom");
    assert.equal(placement.overhang, true);
    assert.equal(placement.rotation, 30);
    assert.deepEqual(model.pins, { 1: "a", 2: "b", 3: "c" });
    assert.equal(part.excludeFromSim, false);
    await page.selectOption("#placeSide", "top");
    await page.locator("#placeOverhang").uncheck();
    await page.fill("#placeRotation", "0");
    await page.locator("#placeExclude").check();

    // A narrow screen scrolls the dialog, not sideways.
    await page.setViewportSize({ width: 390, height: 844 });
    await page.locator(".dialog-body").evaluate((d) => (d.scrollTop = 0));
    await shot("place-mobile");
    await page.locator(".dialog-body").evaluate((d) => (d.scrollTop = d.scrollHeight));
    await shot("place-mobile-end");
    assert.equal(
      await page.locator(".dialog-body").evaluate((d) => d.scrollWidth <= d.clientWidth),
      true,
    );
    assert.equal(await page.locator("#placeApply").isVisible(), true);
    await page.setViewportSize({ width: 1280, height: 800 });

    // Enter places the part: one revision.
    await page.locator("#placeName").press("Enter");
    await wait("#project", "Rev 1");
    await ready();
    assert.equal(await page.locator("#placeDialog").evaluate((d) => d.open), false);
    await wait("#tree", "J9");
    await wait("#tree", "sig_1");
    // The pin name that looks like markup is drawn as text.
    await wait("#art", hostile);
    await shot("placed-schematic");
    await page.locator('[data-tab="PCB"]').click();
    await ready();
    await wait("#art", "J9");
    await shot("placed-pcb");
    assert.equal(await page.evaluate(() => window.pwned), undefined);
    assert.equal(await page.locator("img").count(), 0);
    await click("undo");
    await wait("#project", "Rev 2");
    assert.equal((await page.locator("#tree").textContent()).includes("J9"), false);
    assert.deepEqual(errors, []);
    console.log("PASS Studio place dialog");
  } finally {
    await browser?.close();
    child.kill();
    await exited;
    rmSync(workspace, { recursive: true, force: true });
  }
}

async function check() {
  const [, , exe, dir] = process.argv;
  mkdirSync(dir, { recursive: true });
  const child = spawn(exe, [], { windowsHide: true, stdio: ["ignore", "pipe", "inherit"] });
  const exited = once(child, "exit");
  let browser, page;
  try {
    const lines = createInterface({ input: child.stdout });
    const [url] = await Promise.race([
      once(lines, "line"),
      exited.then(() => {
        throw Error("Server stopped");
      }),
    ]);
    const origin = new URL(url).origin;
    assert.equal(new URL(url).hostname, "127.0.0.1");
    const status = await fetch(origin + "/api", {
      method: "POST",
      headers: { "Content-Type": "application/json", Origin: origin },
      body: "{}",
    });
    assert.equal(status.status, 401);
    browser = await chromium.launch({ executablePath: process.env.CHROME_BIN, headless: true });
    page = await browser.newPage({ viewport: { width: 1280, height: 800 } });
    const errors = [];
    page.on("pageerror", (e) => errors.push(e.message));
    page.setDefaultTimeout(9000);
    const click = (id) => page.locator("#" + id).click();
    const tab = (name) => page.locator('[data-tab="' + name + '"]').click();
    const shot = (key) => page.screenshot({ path: path.join(dir, key + ".png"), fullPage: true });
    const wait = async (selector, phrase) =>
      page.waitForFunction(
        ([s, p]) => document.querySelector(s)?.textContent.includes(p),
        [selector, phrase],
      );
    const ready = () =>
      page.waitForFunction(() => document.body.getAttribute("aria-busy") !== "true");
    const revision = (n) => wait("#project", "Rev " + n);
    await page.goto(url);
    await ready();
    await revision(0);
    await page.keyboard.press("Tab");
    assert.equal(await page.locator(":focus").getAttribute("id"), "open");
    await shot("schematic");
    const symbol = page.locator('[data-pick="1"] rect');
    const bounds = await symbol.boundingBox();
    await page.mouse.move(bounds.x + 6, bounds.y + 8);
    await page.mouse.down();
    await page.mouse.move(bounds.x + 25, bounds.y + 13, { steps: 5 });
    await page.mouse.up();
    await wait("#delta", "upper");
    await page.keyboard.press("Control+Enter");
    await revision(1);
    await page.keyboard.press("Control+z");
    await revision(2);
    await click("redo");
    await revision(3);
    await page.locator('[data-item="2"]').click();
    await page.fill("#value", "2000");
    await click("preview");
    await wait("#delta", "lower");
    await shot("edit");
    await click("apply");
    await revision(4);
    const downloaded = page.waitForEvent("download");
    await click("save");
    const file = await downloaded;
    const saved = await file.path();
    assert.equal(file.suggestedFilename(), "divider.r4.json");
    await tab("Analysis");
    await click("solve");
    await wait("#canvas", "3.33333");
    await page.fill("#node", "mid");
    await click("solve");
    await wait("#canvas", "0.57");
    await shot("analysis");
    await tab("PCB");
    await shot("pcb");
    await page.locator('[data-pad="3"]').click();
    const xy = await page
      .locator("#art")
      .evaluate((svg) => new DOMPoint(25, 19).matrixTransform(svg.getScreenCTM()).toJSON());
    await page.mouse.click(xy.x, xy.y);
    await page.locator('[data-pad="4"]').click();
    await wait("#delta", "t2");
    await shot("route");
    await click("apply");
    await revision(5);
    await page.fill("#track", "t2");
    await page.fill("#net", "mid");
    await page.fill("#width", "0.1");
    await page.fill("#points", "[[22,15],[27,15]]");
    await click("preview");
    await ready();
    assert.equal(await page.isDisabled("#apply"), true);
    await wait("#health", "Review");
    await shot("conflict");
    await click("cancel");
    await ready();
    await tab("Library");
    await ready();
    await page.fill("#query", "absent_component");
    await click("search");
    await wait("#canvas", "No matching");
    const r = {
      id: "custom",
      type: "R",
      symbol: "R",
      name: "Test resistor",
      footprint: "AXIAL_10",
      value: 2000,
    };
    await page.fill("#record", JSON.stringify(r));
    await click("store");
    await wait("#canvas", "Test resistor");
    await page.getByText("Test resistor", { exact: true }).click();
    await shot("catalog");
    await click("insert");
    await ready();
    await wait("#delta", "parts");
    await click("cancel");
    await ready();
    await tab("Mechanical");
    await ready();
    if (await page.locator("#check").count()) {
      await click("check");
      await wait("#canvas", "Fit verified");
      await shot("mechanical");
      await page.fill("#outerZ", "9");
      await click("check");
      await wait("#canvas", "Mechanical conflict");
    } else assert.equal(process.env.REQUIRE_STEP !== "1", true);
    await tab("Schematic");
    await page.setViewportSize({ width: 800, height: 600 });
    await shot("compact");
    await page.setViewportSize({ width: 390, height: 844 });
    await shot("mobile");
    assert.equal(
      await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth),
      true,
    );
    await page.setViewportSize({ width: 1280, height: 800 });
    page.once("dialog", (dialog) => dialog.accept());
    await click("new");
    await ready();
    await wait("#delta", "empty_circuit");
    await click("addPart");
    await page.selectOption("#kind", "V");
    await click("putPart");
    await ready();
    await click("addPart");
    await click("putPart");
    await ready();
    await click("newNode");
    await ready();
    const join = async (id) => {
      await page.locator('[data-pin="' + id + '"]').click();
      await ready();
    };
    await join("pin:V1.1");
    await join("pin:R2.1");
    await join("pin:V1.2");
    await join("junction:j1_0");
    await join("pin:R2.2");
    await join("junction:j1_0");
    await wait("#health", "Checks passed");
    await click("apply");
    await revision(1);
    await shot("new");
    await page.setInputFiles("#file", {
      name: "bad.json",
      mimeType: "application/json",
      buffer: Buffer.from("{}"),
    });
    await ready();
    await page.locator("#message.bad").waitFor();
    await revision(1);
    await page.setInputFiles("#file", saved);
    await revision(4);
    await tab("Analysis");
    await click("solve");
    await wait("#canvas", "3.33333");
    assert.deepEqual(errors, []);
    console.log("PASS Studio browser workflow");
  } catch (error) {
    if (page) {
      console.error((await page.locator("body").innerText()).slice(-650));
      await page.screenshot({ path: path.join(dir, "failure.png"), fullPage: true });
    }
    throw error;
  } finally {
    try {
      await browser?.close();
    } finally {
      child.kill();
      await exited;
    }
  }
}
check()
  .then(() => place(process.argv[2], process.argv[3]))
  .catch((e) => {
    console.error(e.message);
    process.exitCode = 1;
  });
