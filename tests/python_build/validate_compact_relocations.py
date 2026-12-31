#!/usr/bin/env python3
"""Checks that a side module's relocation table fixes up its static data exactly as the linker's own function does."""

import os
import random
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "../../platform/web"))

import compact_relocations as compact

MEMORY_BASE = 0
TABLE_BASE = 1
STATIC_SIZE = 3 << 19
DATA_SIZE = 900000

COMPARE = """
const fs = require('fs');
const [linker, table] = process.argv.slice(1).map((path) => new WebAssembly.Module(fs.readFileSync(path)));
const run = (module, memoryBase, tableBase) => {
	const memory = new WebAssembly.Memory({ initial: 32 });
	const bytes = new Uint8Array(memory.buffer);
	bytes.fill(0xa5, 0, memoryBase);
	bytes.fill(0xa5, memoryBase + Number(process.env.STATIC_SIZE));
	const constant = (value) => new WebAssembly.Global({ value: 'i32', mutable: false }, value);
	const env = { memory, __memory_base: constant(memoryBase), __table_base: constant(tableBase) };
	new WebAssembly.Instance(module, { env }).exports.__wasm_apply_data_relocs();
	return Buffer.from(memory.buffer);
};
for (const [memoryBase, tableBase] of [[0, 0], [1024, 1], [65552, 40000]]) {
	if (!run(linker, memoryBase, tableBase).equals(run(table, memoryBase, tableBase))) {
		throw new Error(`the memory differs at base ${memoryBase}`);
	}
}
"""


def section(kind, content):
    return bytes([kind]) + compact.unsigned(len(content)) + content


def name(text):
    return compact.unsigned(len(text)) + text.encode()


def linker_function(relocations):
    code = bytearray(compact.unsigned(1) + compact.unsigned(1) + b"\x7f")
    for i, (address, base, addend) in enumerate(relocations):
        offset = min(address, 4 * (i % 3))
        code += compact.GLOBAL_GET + compact.unsigned(MEMORY_BASE)
        code += compact.I32_CONST + compact.signed(address - offset) + compact.I32_ADD
        if i % 2:
            code += compact.LOCAL_TEE + compact.unsigned(0)
        code += compact.GLOBAL_GET + compact.unsigned(base)
        if i % 5:
            code += compact.I32_CONST + compact.signed(addend) + compact.I32_ADD
        else:
            code += compact.I32_CONST + compact.signed(-addend) + compact.I32_SUB
        code += compact.I32_STORE + compact.unsigned(offset)
    return bytes(code + compact.END)


def side_module(function, data, segments=1):
    sizes = compact.unsigned(STATIC_SIZE) + compact.unsigned(4) + compact.unsigned(0) + compact.unsigned(0)
    imports = [
        name("env") + name("memory") + b"\x02\x00" + compact.unsigned(1),
        name("env") + name("__memory_base") + b"\x03\x7f\x00",
        name("env") + name("__table_base") + b"\x03\x7f\x00",
    ]
    bodies = [compact.unsigned(0) + compact.END, function, compact.unsigned(0) + compact.END]
    segment = b"\0" + compact.GLOBAL_GET + compact.unsigned(MEMORY_BASE) + compact.END
    segment += compact.unsigned(len(data)) + data
    return (
        b"\0asm\1\0\0\0"
        + section(compact.SECTION_CUSTOM, name("dylink.0") + section(1, sizes))
        + section(1, compact.unsigned(1) + b"\x60\0\0")
        + section(compact.SECTION_IMPORT, compact.unsigned(len(imports)) + b"".join(imports))
        + section(3, compact.unsigned(len(bodies)) + b"\0" * len(bodies))
        + section(compact.SECTION_EXPORT, compact.unsigned(1) + name(compact.FUNCTION) + b"\0" + compact.unsigned(1))
        + section(compact.SECTION_DATA_COUNT, compact.unsigned(segments))
        + section(
            compact.SECTION_CODE,
            compact.unsigned(len(bodies)) + b"".join(compact.unsigned(len(body)) + body for body in bodies),
        )
        + section(compact.SECTION_DATA, compact.unsigned(segments) + segment * segments)
    )


def is_refused(module):
    try:
        compact.compact_relocations(module)
    except compact.UnexpectedModule:
        return True
    return False


def main():
    chance = random.Random(1)
    words = [*range(3), *range(70, 140000, 7), *range(150000, 150000 + 0x10000 + 9), DATA_SIZE // 4 - 1]
    bases = (MEMORY_BASE, TABLE_BASE)
    relocations = [(4 * word, chance.choice(bases), chance.randrange(-99, 1 << 24)) for word in words]
    relocations += [(4 * (145000 + i), TABLE_BASE, i) for i in range(500)]
    chance.shuffle(relocations)
    data = chance.randbytes(DATA_SIZE)
    module = side_module(linker_function(relocations), data)
    compacted, count = compact.compact_relocations(module)
    assert count == len(relocations)
    assert len(compacted) < len(module) - 8 * count, "the table saves less than expected"

    with tempfile.TemporaryDirectory() as folder:
        paths = [Path(folder, "linker.wasm"), Path(folder, "table.wasm")]
        paths[0].write_bytes(module)
        paths[1].write_bytes(compacted)
        subprocess.run(
            [os.environ.get("EMSDK_NODE", "node"), "-e", COMPARE, *map(str, paths)],
            check=True,
            env={**os.environ, "STATIC_SIZE": str(STATIC_SIZE)},
        )

    far = [0, 1, 0xFFFF, 0x1FFFE, 0x50000, *range(0x60000, 0x60000 + 0x1FFFF)]
    assert compact.decode_places(compact.encode_places(far)) == far

    first = relocations[:1]
    assert not is_refused(side_module(linker_function(first), data))
    assert is_refused(compacted), "the function was replaced twice"
    assert is_refused(side_module(linker_function(first * 2), data)), "a pointer that is stored twice"
    assert is_refused(side_module(linker_function([(2, *first[0][1:])]), data)), "a pointer that isn't aligned"
    assert is_refused(side_module(linker_function([(DATA_SIZE, *first[0][1:])]), data)), "a pointer outside the data"
    assert is_refused(side_module(linker_function(first)[:-1] + b"\x01" + compact.END, data)), "an unknown instruction"
    assert is_refused(side_module(linker_function(first), data, 2)), "two blocks of static data"
    assert is_refused(side_module(linker_function(first), bytes(STATIC_SIZE))), "no room for the table"
    print(f"Relocation table: {count} pointers match the linker's function")


if __name__ == "__main__":
    main()
