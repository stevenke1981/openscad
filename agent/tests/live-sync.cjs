"use strict";

const assert = require("node:assert/strict");
const { spawn, spawnSync } = require("node:child_process");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const readline = require("node:readline");

const executable = path.resolve(process.argv[2] || "");
assert.ok(
  process.argv[2] && fs.statSync(executable).isFile(),
  "expected agent executable as argv[1]",
);
const root = fs.mkdtempSync(path.join(os.tmpdir(), "openscad-live-sync-"));
const uri = "openscad://live";
let server;
let closed = false;
const queue = [];
const wakeups = [];

function check(condition, message) {
  if (!condition) throw new Error(message);
}

function acceptMessage(line) {
  try {
    queue.push(JSON.parse(line));
    for (const wake of wakeups.splice(0)) wake();
  } catch (error) {
    console.error(`Invalid MCP output: ${line}`);
    throw error;
  }
}

async function waitFor(predicate, label, timeoutMs = 3000) {
  const deadline = Date.now() + timeoutMs;
  for (;;) {
    const index = queue.findIndex(predicate);
    if (index !== -1) return queue.splice(index, 1)[0];
    if (closed) throw new Error(`MCP exited before ${label}`);
    const remaining = deadline - Date.now();
    if (remaining <= 0) throw new Error(`Timed out waiting for ${label}`);
    await new Promise((resolve, reject) => {
      const timer = setTimeout(
        () => reject(new Error(`Timed out waiting for ${label}`)),
        remaining,
      );
      wakeups.push(() => {
        clearTimeout(timer);
        resolve();
      });
    });
  }
}

let nextId = 1;
async function request(method, params = {}) {
  const id = nextId++;
  server.stdin.write(`${JSON.stringify({ jsonrpc: "2.0", id, method, params })}\n`);
  const response = await waitFor((message) => message.id === id, `${method} response`);
  check(!response.error, `${method} returned MCP error: ${JSON.stringify(response.error)}`);
  return response.result;
}

function cli(args) {
  const result = spawnSync(executable, ["--root", root, "live", JSON.stringify(args)], {
    encoding: "utf8",
    timeout: 10000,
    windowsHide: true,
  });
  return {
    status: result.status,
    stdout: result.stdout || "",
    stderr: result.stderr || "",
    error: result.error,
  };
}

function cliAsync(args) {
  return new Promise((resolve, reject) => {
    const child = spawn(executable, ["--root", root, "live", JSON.stringify(args)], {
      windowsHide: true,
      stdio: ["ignore", "pipe", "pipe"],
    });
    let stdout = "";
    let stderr = "";
    const timer = setTimeout(() => {
      child.kill();
      reject(new Error("CLI live request timed out"));
    }, 10000);
    child.stdout.setEncoding("utf8").on("data", (chunk) => {
      stdout += chunk;
    });
    child.stderr.setEncoding("utf8").on("data", (chunk) => {
      stderr += chunk;
    });
    child.on("error", (error) => {
      clearTimeout(timer);
      reject(error);
    });
    child.on("close", (status) => {
      clearTimeout(timer);
      resolve({ status, stdout, stderr });
    });
  });
}

function projectText(result) {
  const contents = result.contents;
  check(
    Array.isArray(contents) && contents.length === 1 && contents[0].uri === uri,
    "resources/read did not return the live project",
  );
  return contents[0].text;
}

async function expectNoUpdate(durationMs, label) {
  const until = Date.now() + durationMs;
  for (;;) {
    const update = queue.findIndex(
      (message) =>
        message.method === "notifications/resources/updated" && message.params?.uri === uri,
    );
    check(update === -1, `${label} unexpectedly emitted a resource update`);
    const remaining = until - Date.now();
    if (remaining <= 0) return;
    await new Promise((resolve) => setTimeout(resolve, Math.min(remaining, 25)));
  }
}

async function run() {
  const initialized = cli({ action: "init" });
  check(initialized.status === 0, `live init failed: ${initialized.stderr}`);

  server = spawn(executable, ["--root", root, "mcp"], {
    windowsHide: true,
    stdio: ["pipe", "pipe", "pipe"],
  });
  server.stderr.setEncoding("utf8").on("data", (chunk) => {
    process.stderr.write(chunk);
  });
  readline.createInterface({ input: server.stdout }).on("line", acceptMessage);
  server.on("close", () => {
    closed = true;
    for (const wake of wakeups.splice(0)) wake();
  });

  const init = await request("initialize", {
    protocolVersion: "2025-11-25",
    capabilities: { resources: { subscribe: true } },
    clientInfo: { name: "live-sync-test", version: "1.0" },
  });
  check(
    init.capabilities?.resources?.subscribe === true,
    "MCP did not advertise resource subscriptions",
  );
  server.stdin.write(
    `${JSON.stringify({ jsonrpc: "2.0", method: "notifications/initialized" })}\n`,
  );
  await request("resources/subscribe", { uri });

  let fileProject = JSON.parse(fs.readFileSync(path.join(root, ".openscad-live.json"), "utf8"));
  const baseRevision = fileProject.revision;
  const baseWidth = fileProject.origin.board.width;
  const edit = (width) => [{ collection: "board", id: "outline", after: { width } }];

  const preview = cli({
    action: "preview",
    expectedRevision: baseRevision,
    changes: edit(baseWidth + 1),
  });
  check(preview.status === 0, `live preview failed: ${preview.stderr}`);
  check(
    fs.readFileSync(path.join(root, ".openscad-live.json"), "utf8") ===
      JSON.stringify(fileProject) + "\n",
    "preview changed the persisted live snapshot",
  );
  await expectNoUpdate(250, "preview");

  const raceRevision = baseRevision;
  const race = await Promise.all([
    cliAsync({ action: "apply", expectedRevision: raceRevision, changes: edit(baseWidth + 2) }),
    cliAsync({ action: "apply", expectedRevision: raceRevision, changes: edit(baseWidth + 3) }),
  ]);
  check(
    race.filter((item) => item.status === 0).length === 1 &&
      race.filter((item) => item.status !== 0).length === 1,
    `concurrent live apply did not produce one winner: ${race.map((item) => item.stderr).join(" | ")}`,
  );
  const update = await waitFor(
    (message) =>
      message.method === "notifications/resources/updated" && message.params?.uri === uri,
    "live resource update after external apply",
  );
  check(update.jsonrpc === "2.0", "resource update was not JSON-RPC");

  const stale = cli({
    action: "apply",
    expectedRevision: raceRevision,
    changes: edit(baseWidth + 4),
  });
  check(
    stale.status !== 0 && /stale|latest project/i.test(stale.stderr),
    `stale apply was not rejected clearly: ${stale.stderr}`,
  );
  const resource = await request("resources/read", { uri });
  const rawProject = projectText(resource);
  const persisted = fs.readFileSync(path.join(root, ".openscad-live.json"), "utf8").trim();
  check(rawProject === persisted, "MCP live resource did not expose the persisted raw project");
  fileProject = JSON.parse(rawProject);
  check(
    fileProject.revision === baseRevision + 1,
    "winning concurrent apply did not advance one revision",
  );

  await request("resources/unsubscribe", { uri });
  const afterUnsubscribe = cli({
    action: "apply",
    expectedRevision: fileProject.revision,
    changes: edit(baseWidth + 5),
  });
  check(afterUnsubscribe.status === 0, `post-unsubscribe apply failed: ${afterUnsubscribe.stderr}`);
  await expectNoUpdate(250, "unsubscribed apply");
  console.log(
    "live sync checks passed: idle subscription, CLI update, raw snapshot, preview silence, race/stale rejection, unsubscribe",
  );
}

run()
  .catch((error) => {
    console.error(error.stack || String(error));
    process.exitCode = 1;
  })
  .finally(() => {
    if (server && server.exitCode === null) server.kill();
    fs.rmSync(root, { recursive: true, force: true });
  });
