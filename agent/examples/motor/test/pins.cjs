// Write the pin table of the firmware from the board design, or check it with --check.
const fs = require("node:fs"), path = require("node:path");
const {gpio} = require("../../motor-design.cjs");
const file = path.join(__dirname, "../firmware/main/pins.hpp");
const text = "// Written by test/pins.cjs from motor-design.cjs.\n#pragma once\nnamespace motor::pin {\n" +
  Object.entries(gpio).map(([io, net]) => `constexpr int ${net} = ${io};\n`).join("") + "}  // namespace motor::pin\n";
if (process.argv[2] !== "--check") fs.writeFileSync(file, text);
else if (fs.readFileSync(file, "utf8").replaceAll("\r\n", "\n") !== text) throw new Error("pins.hpp does not match the board");
