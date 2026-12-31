// Optional Playwright browser coverage for interactive PCB and mechanical controls.
const { chromium } = require("playwright");
const { spawn, spawnSync } = require("node:child_process");
const { once } = require("node:events");
const { createInterface } = require("node:readline");
const { mkdirSync, mkdtempSync } = require("node:fs");
const path = require("node:path");
const assert = require("node:assert/strict");

async function check() {
  const [, , exe, dir = path.join("build", "live", "routes")] = process.argv;
  mkdirSync(dir, { recursive: true });
  const workspace = mkdtempSync(path.join(dir, "shared-"));
  const child = spawn(exe, ["--root", workspace], {
    windowsHide: true,
    stdio: ["ignore", "pipe", "inherit"],
  });
  const exited = once(child, "exit");
  let browser, page;
  try {
    const lines = createInterface({ input: child.stdout });
    const [url] = await Promise.race([
      once(lines, "line"),
      exited.then(() => {
        throw Error("Server stopped before it printed its local URL");
      }),
    ]);
    const origin = new URL(url).origin;
    assert.equal(new URL(url).hostname, "127.0.0.1");
    browser = await chromium.launch({ executablePath: process.env.CHROME_BIN, headless: true });
    page = await browser.newPage({ viewport: { width: 1440, height: 900 } });
    page.setDefaultTimeout(10000);
    const errors = [];
    const tools = [];
    page.on("pageerror", (error) => errors.push(error.message));
    page.on("request", (request) => {
      if (!request.url().endsWith("/api") || request.method() !== "POST") return;
      try {
        tools.push(JSON.parse(request.postData()).tool);
      } catch {}
    });
    const click = (id) => page.locator("#" + id).click();
    const tab = (name) => page.locator('[data-tab="' + name + '"]').click();
    const clickBoard = async (x, y) => {
      const location = await page.locator("#art").evaluate(
        (svg, [x, y]) => {
          const point = new DOMPoint(x, 36 - y).matrixTransform(svg.getScreenCTM());
          return [point.x, point.y];
        },
        [x, y],
      );
      await page.mouse.click(...location);
    };
    const selectMiddleTrace = async () => {
      await clickBoard(24.5, 15);
      await message("Editing t2");
      await ready();
    };
    const shot = (name) => page.screenshot({ path: path.join(dir, name + ".png"), fullPage: true });
    const ready = () =>
      page.waitForFunction(() => document.body.getAttribute("aria-busy") !== "true");
    const revision = (number) =>
      page.waitForFunction(
        (n) => document.querySelector("#project")?.textContent.includes("Rev " + n),
        number,
      );
    const message = (text) =>
      page.waitForFunction(
        (value) => document.querySelector("#message")?.textContent.includes(value),
        text,
      );
    await page.goto(url);
    await ready();
    await revision(0);
    await tab("PCB");
    await ready();

    // Convert the project to a two-layer board through the ordinary preview flow.
    await page.selectOption("#stackLayers", "2");
    await click("stackPreview");
    await ready();
    await message("Preview ready");
    assert.equal(await page.locator("#apply").isEnabled(), true);
    await shot("stackup-preview");
    await click("apply");
    await revision(1);
    await ready();

    // Select the divider's middle trace before exercising route tools.
    await selectMiddleTrace();
    await click("shoveTool");
    await page.fill("#shovePoints", "[[22,15],[27,15]]");
    await page.fill("#lockedTraces", "[]");
    await page.focus("#lockedTraces");
    await page.keyboard.press("Tab");
    assert.equal(await page.evaluate(() => document.activeElement.id), "shovePreview");
    await page.keyboard.press("Enter");
    await ready();
    await message("Preview ready");
    assert.equal(await page.locator("#apply").isEnabled(), true);
    assert.ok(
      (await page.locator("#art polyline").count()) >= 3,
      "shove preview draws candidate traces",
    );
    await shot("shove-preview");
    await click("cancel");
    await ready();

    await selectMiddleTrace();
    await click("layerTool");
    await clickBoard(24, 20);
    await message("Via at 24, 20");
    assert.deepEqual(JSON.parse(await page.inputValue("#layerPoints")), [
      [22, 15],
      [24, 20],
      [27, 15],
    ]);
    await page.fill("#viaIndex", "1");
    await page.fill("#fromLayer", "1");
    await page.fill("#toLayer", "2");
    await click("layerPreview");
    await ready();
    await message("Preview ready");
    assert.equal(await page.locator("#apply").isEnabled(), true);
    assert.equal(
      await page.locator("#art > circle").count(),
      1,
      "layer-change preview includes a via marker",
    );
    assert.ok(
      (await page.locator("#art polyline").count()) >= 4,
      "layer-change preview shows both split traces",
    );
    await shot("layerchange-preview");
    await click("cancel");
    await ready();

    // Invalid drill geometry must fail before creating a reviewable preview.
    await selectMiddleTrace();
    await click("layerTool");
    await page.fill("#layerPoints", "[[22,15],[24,20],[27,15]]");
    await page.fill("#viaDiameter", "0.6");
    await page.fill("#viaDrill", "0.6");
    await click("layerPreview");
    await ready();
    await page.locator("#message.bad").waitFor();
    assert.equal(await page.locator("#apply").isEnabled(), false);
    await shot("layerchange-invalid-drill");
    assert.equal(await page.innerText("#health"), "Review findings");
    await tab("PCB");
    await ready();

    await selectMiddleTrace();
    await click("autoTool");
    await page.selectOption("#autoFrom", "0");
    await page.selectOption("#autoTo", "1");
    await click("autoPreview");
    await ready();
    await message("Preview ready");
    assert.equal(await page.locator("#apply").isEnabled(), true);
    assert.ok(
      (await page.locator("#art polyline").count()) >= 3,
      "autoroute preview draws route geometry",
    );
    await shot("autoroute-preview");
    await click("cancel");
    await ready();

    // The same pad cannot be both autoroute endpoints.
    await selectMiddleTrace();
    await click("autoTool");
    await page.selectOption("#autoFrom", "0");
    await page.selectOption("#autoTo", "0");
    await click("autoPreview");
    await ready();
    await message("two different pads");
    await shot("autoroute-invalid-endpoints");
    assert.equal(await page.innerText("#health"), "Review findings");
    await tab("Mechanical");
    await ready();
    assert.equal(await page.locator("#detailed").isChecked(), true);
    await page.fill("#mounts", "[");
    await click("check");
    await ready();
    await page.locator("#message.bad").waitFor();
    await shot("mechanical-invalid-holes");
    await page.fill("#mounts", "[]");
    await click("check");
    await ready();
    await message("STEP readback complete");
    await shot("mechanical-detailed");

    await tab("Analysis");
    await ready();
    await page.selectOption("#analysis", "tran");
    await page.fill(
      "#timeCircuit",
      JSON.stringify(require("../examples/transient.json").components),
    );
    await click("solve");
    await ready();
    await message("Transient analysis complete");
    await page.selectOption("#signal", { label: "drain" });
    await page.locator("#cursor").press("End");
    assert.match(await page.innerText("#reading"), /drain =/);
    await shot("transient");
    await page.fill("#timeSteps", "-1");
    await click("solve");
    await ready();
    assert.equal(await page.locator("#graph").count(), 0);
    const cli = path.join(
      path.dirname(exe),
      process.platform === "win32" ? "openscad-agent.exe" : "openscad-agent",
    );
    const live = (action, expectedRevision) => {
      const result = spawnSync(
        cli,
        ["--root", workspace, "live", JSON.stringify({ action, expectedRevision })],
        { encoding: "utf8", windowsHide: true, timeout: 10000 },
      );
      assert.equal(result.status, 0, result.stderr);
      return JSON.parse(result.stdout);
    };
    assert.equal(live("read").design.board.layers, 2);
    await tab("PCB");
    await ready();
    await click("stackPreview");
    await ready();
    live("undo", 1);
    await message("New revision 2");
    assert.equal(await page.isEnabled("#apply"), false);
    await click("cancel");
    await revision(2);
    await ready();
    live("redo", 2);
    await revision(3);
    await ready();
    assert.deepEqual(errors, []);
    for (const tool of ["eda", "shove", "layerchange", "autoroute", "mechanical"])
      assert.ok(tools.includes(tool), "expected browser request to " + tool);
    console.log("PASS route and mechanical browser controls");
  } catch (error) {
    if (page) {
      console.error((await page.locator("body").innerText()).slice(-1000));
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

check().catch((error) => {
  console.error(error.message);
  process.exitCode = 1;
});
