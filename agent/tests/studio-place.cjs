// End-to-end checks of the Studio place dialog: side, angle, overhang, SPICE model, slots and custom
// copper, from the request of the page to the board view. Pass the built openscad-eda-studio and
// optionally a folder for the scratch project.
//
//   node agent/tests/studio-place.cjs build/agent/openscad-eda-studio.exe build/agent/studio-place
const assert = require("node:assert/strict");
const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawn } = require("node:child_process");
const { once } = require("node:events");
const { createInterface } = require("node:readline");

// The page inlines parts.js. Its request builder is what the dialog sends.
const kit = require("node:vm").runInThisContext(
  `(() => {${fs.readFileSync(path.join(__dirname, "../studio/parts.js"), "utf8")}
  return { findingLines, padArt, placeRequest, unplatedArt };
})()`,
);

const symbol = (name) => `(kicad_symbol_lib (version 20231120) (generator "t")
  (symbol "${name}" (property "Reference" "J" (at 0 5 0)) (property "Value" "${name}" (at 0 -5 0))
    (symbol "${name}_1_1"
      (pin passive line (at -5.08 2.54 0) (length 2.54) (name "A") (number "1"))
      (pin passive line (at -5.08 -2.54 0) (length 2.54) (name "B") (number "2"))
      (pin passive line (at 5.08 0 180) (length 2.54) (name "C") (number "3")))))
`;
const footprint = (name, pads) =>
  `(footprint "${name}" (version 20240108) (generator "t") (layer "F.Cu") (attr smd)
  (fp_rect (start -3.2 -2) (end 3.2 2) (stroke (width 0.05) (type default)) (fill no) (layer "F.CrtYd"))
  ${pads})
`;
const plain = `(pad "1" smd rect (at -2 -0.9) (size 1.6 1) (layers "F.Cu" "F.Mask"))
  (pad "2" smd rect (at -2 0.9) (size 1.6 1) (layers "F.Cu" "F.Mask"))
  (pad "3" thru_hole circle (at 1.9 0) (size 1.8 1.8) (drill 1) (layers "*.Cu" "*.Mask"))`;
const shaped = `(pad "1" thru_hole oval (at -1.8 0) (size 1.6 2.6) (drill oval 0.8 1.8) (layers "*.Cu" "*.Mask"))
  (pad "2" smd custom (at 0.6 -0.8) (size 0.8 0.8) (layers "F.Cu" "F.Mask")
    (options (clearance outline) (anchor circle))
    (primitives (gr_poly (pts (xy -0.4 -0.4) (xy 1.6 -0.4) (xy 1.6 0.4) (xy -0.4 0.4))
      (width 0.1) (fill yes))))
  (pad "3" smd rect (at 1.2 1) (size 1.4 0.8) (layers "F.Cu" "F.Mask"))
  (pad "" np_thru_hole oval (at 3.1 0) (size 0.6 1.4) (drill oval 0.6 1.4) (layers "*.Cu" "*.Mask"))`;

async function main(exe, out) {
  fs.mkdirSync(out, { recursive: true });
  const workspace = fs.mkdtempSync(path.join(out, "studio-place-"));
  const child = spawn(exe, ["--root", workspace], {
    windowsHide: true,
    stdio: ["ignore", "pipe", "inherit"],
  });
  const exited = once(child, "exit");
  try {
    const [url] = await once(createInterface({ input: child.stdout }), "line");
    const origin = new URL(url).origin,
      token = new URL(url).hash.slice(1);
    const call = async (tool, args) => {
      const response = await fetch(origin + "/api", {
        method: "POST",
        headers: { "Content-Type": "application/json", Origin: origin, "X-Studio-Token": token },
        body: JSON.stringify({ tool, arguments: args }),
      });
      const body = await response.json();
      assert.equal(response.status, 200, `${tool} ${args.action}: ${body.error}`);
      return body;
    };
    let state = await call("live", { action: "read" });
    const apply = async (changes) => {
      state = await call("live", { action: "apply", expectedRevision: state.revision, changes });
    };
    const undo = async () => {
      state = await call("live", { action: "undo", expectedRevision: state.revision });
    };
    await apply([{ collection: "board", id: "outline", after: { layers: 2 } }]);
    const board = state.design.board;
    const load = async (name, pads) =>
      (
        await call("component", {
          action: "import",
          symbolLibrary: symbol(name),
          footprint: footprint(name, pads),
        })
      ).component;
    const component = await load("Probe", plain);
    const form = (extra, placement = {}) => ({
      revision: state.revision,
      component,
      name: "J9",
      value: "Probe",
      library: "Probe",
      sheet: "main",
      height: "",
      nets: [
        ["1", "mid"],
        ["2", "0"],
        ["3", "0"],
      ],
      exclude: true,
      model: null,
      board: {
        x: String(board.width - 10),
        y: String(board.height - 6),
        rotation: "0",
        side: "top",
        overhang: false,
        route: true,
        width: "0.4",
        ...placement,
      },
      ...extra,
    });
    const propose = (values) => call("live", kit.placeRequest(values));
    const place = async (values) => {
      const result = await propose(values);
      assert.equal(result.valid, true, kit.findingLines(result.report));
      await apply(result.changes);
    };
    const view = async () =>
      (await call("routing", { action: "view", project: state.project })).board;
    const pad = (drawn, name) => drawn.pads.find((p) => p.name === name);

    // Bottom side at 30 degrees: mirrored first, then turned.
    await place(form({}, { side: "bottom", rotation: "30" }));
    let drawn = await view();
    const placement = drawn.placements.find((p) => p.name === "J9");
    assert.equal(placement.side, "bottom");
    assert.equal(placement.rotation, 30);
    const at = (x, y) => {
      const a = Math.PI / 6;
      return [
        board.width - 10 + x * Math.cos(a) - y * Math.sin(a),
        board.height - 6 + x * Math.sin(a) + y * Math.cos(a),
      ];
    };
    for (const [number, local] of [
      ["1", [2, 0.9]],
      ["2", [2, -0.9]],
      ["3", [-1.9, 0]],
    ]) {
      const found = pad(drawn, "J9." + number);
      const [x, y] = at(...local);
      // Turned positions are rounded to the 0.0001 mm grid of the drill file.
      assert.ok(Math.abs(found.x - x) < 5.1e-5 && Math.abs(found.y - y) < 5.1e-5, "pad " + number);
    }
    assert.equal(pad(drawn, "J9.1").layer, 2);
    assert.equal(pad(drawn, "J9.3").layer, undefined);
    assert.match(kit.padArt(drawn.pads, drawn.height), /class="bottom"/);
    await undo();

    // The body may pass the edge only with overhang. Copper stays inside.
    const edge = { x: "3", y: String(board.height - 6) };
    const refused = await propose(form({}, edge));
    assert.equal(refused.valid, false);
    assert.match(kit.findingLines(refused.report), /body out of bounds/);
    await place(form({}, { ...edge, overhang: true }));
    await undo();

    // A SPICE model makes the part take part in the analysis: 1 kOhm beside the lower resistor.
    const solve = async () =>
      (await call("eda", { action: "solve", project: state.project })).samples[0].voltages.mid;
    const without = await solve();
    await place(
      form({
        exclude: true,
        model: {
          text: ".SUBCKT LOAD p n s\nR1 p n 1000\nRS s n 1e9\n.ENDS\n",
          name: "LOAD",
          pins: [
            ["1", "p"],
            ["2", "n"],
            ["3", "s"],
          ],
        },
      }),
    );
    assert.equal(state.design.library[0].model.name, "LOAD");
    const loaded = await solve();
    assert.ok(Math.abs(without - 2.5) < 1e-6 && Math.abs(loaded - 5 / 3) < 1e-3, `${loaded} V`);
    await undo();

    // Slot, custom copper and unplated slot reach the board view and are drawn.
    const odd = await load("Shaped", shaped);
    await place(
      form(
        {
          component: odd,
          library: "Shaped",
          nets: [
            ["1", "mid"],
            ["2", "0"],
            ["3", "0"],
          ],
        },
        { y: String(board.height - 4) },
      ),
    );
    drawn = await view();
    assert.ok(pad(drawn, "J9.1").oblong, "slot");
    assert.ok(pad(drawn, "J9.2").outline.shapes, "custom copper");
    assert.ok(
      drawn.drills.some((d) => d.oblong),
      "unplated slot",
    );
    assert.match(kit.padArt(drawn.pads, drawn.height), /<polygon|<line/);
    assert.match(kit.unplatedArt(drawn.drills, drawn.height), /<line/);
    console.log("PASS Studio place fields end to end");
  } finally {
    child.kill();
    await exited;
    fs.rmSync(workspace, { recursive: true, force: true });
  }
}

main(process.argv[2], process.argv[3] || os.tmpdir()).catch((error) => {
  console.error(error.message);
  process.exitCode = 1;
});
