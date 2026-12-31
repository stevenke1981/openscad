// Optional Playwright client. Pass the built server and a fresh screenshots directory.
const { chromium } = require("playwright");
const { spawn } = require("node:child_process");
const { once } = require("node:events");
const { createInterface } = require("node:readline");
const { mkdirSync } = require("node:fs");
const path = require("node:path");
const assert = require("node:assert/strict");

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
check().catch((e) => {
  console.error(e.message);
  process.exitCode = 1;
});
