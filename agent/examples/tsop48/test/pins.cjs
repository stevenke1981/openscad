// Write the pin tables of the firmware and the simulator from the board design, or check them with --check.
const fs = require("node:fs"), path = require("node:path");
const {gpio, parts} = require("../../tsop48-design.cjs");
const list = names => names.map(name => JSON.stringify(name)).join(", ");
const outputs = ref => [15, 1, 2, 3, 4, 5, 6, 7].map(pin => parts.find(p => p.ref === ref).nets[pin]);
const held = net => parts.filter(p => p.lib === "R" && p.value >= 10000)
  .flatMap(p => p.nets[1] === net ? [p.nets[2]] : p.nets[2] === net ? [p.nets[1]] : []);
const files = {
  "../firmware/main/pins.hpp": "// Written by test/pins.cjs from tsop48-design.cjs. Pn is pin n of the socket.\n#pragma once\nnamespace tsop::pin {\n" +
    Object.entries(gpio).sort((a, b) => a[1].localeCompare(b[1], "en", {numeric: true})).map(([io, net]) => `constexpr int ${net} = ${io};\n`).join("") +
    "}  // namespace tsop::pin\n",
  // GPIO to net, outputs of the shift registers in shift order, and pull resistors.
  "nets.hpp": "// Written by pins.cjs from tsop48-design.cjs.\n#pragma once\n" + Object.entries({
    GPIO: Object.entries(gpio).map(([io, net]) => `{${io}, "${net}"}`).join(", "),
    SHIFT: list([...outputs("U3"), ...outputs("U4")]), UP: list(held("VF")), DOWN: list(held("0")),
  }).map(([name, text]) => `#define NETS_${name} ${text}\n`).join(""),
};
for (const [name, text] of Object.entries(files)) {
  const file = path.join(__dirname, name);
  if (process.argv[2] !== "--check") fs.writeFileSync(file, text);
  else if (fs.readFileSync(file, "utf8").replaceAll("\r\n", "\n") !== text) throw new Error(name + " does not match the board");
}
