const fs = require("node:fs");
const path = require("node:path");
const assert = require("node:assert/strict");

const [directory, target] = process.argv.slice(2);
const wide = target.startsWith("wasm64");
function instantiate(program, env) {
    const file = path.join(directory, program + "-" + target + ".wasm");
    const module = new WebAssembly.Module(fs.readFileSync(file));
    return new WebAssembly.Instance(module, { env }).exports;
}
let text;
const hello = instantiate("hello", {
    print(offset, length) {
        text = Buffer.from(hello.memory.buffer, Number(offset), length).toString();
    }
});
assert.equal(hello.run(), 0);
assert.equal(text, "hello");
const memory = new WebAssembly.Memory(wide
    ? { address: "i64", initial: 3n, maximum: 16n, shared: true }
    : { initial: 3, maximum: 16, shared: true });
const threads = instantiate("threads", { memory });
threads.work(wide ? 0n : 0, 123);
assert.equal(Atomics.load(new Int32Array(memory.buffer), 0), 123);
