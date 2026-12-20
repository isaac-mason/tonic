const fs = require("node:fs");
const { WASI } = require("node:wasi");
const wasi = new WASI({ version: "preview1" });
const moduleWasi = new WebAssembly.Module(fs.readFileSync(process.argv[2]));
process.exitCode = wasi.start(new WebAssembly.Instance(moduleWasi, wasi.getImportObject()));
