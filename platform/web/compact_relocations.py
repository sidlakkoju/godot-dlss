"""Shrinks the side module that holds the engine when dynamic linking is enabled.

A side module can be loaded at any address, so every pointer in its static data has to be fixed up when it loads. The
linker writes one piece of code per pointer, over 140,000 of them, in a function that runs once. That is more than 2 MB
of code to download and compile. This replaces the function with a short loop over a table of the places to fix up. The
values to add to are already in the static data.
"""

import struct
from collections import defaultdict

FUNCTION = "__wasm_apply_data_relocs"

SECTION_CUSTOM = 0
SECTION_IMPORT = 2
SECTION_EXPORT = 7
SECTION_CODE = 10
SECTION_DATA = 11
SECTION_DATA_COUNT = 12

LOCAL_GET = b"\x20"
LOCAL_SET = b"\x21"
LOCAL_TEE = b"\x22"
GLOBAL_GET = b"\x23"
I32_LOAD = b"\x28\x02"
I32_LOAD16_U = b"\x2f\x01"
I32_STORE = b"\x36\x02"
I32_CONST = b"\x41"
I32_EQZ = b"\x45"
I32_NE = b"\x47"
I32_ADD = b"\x6a"
I32_SUB = b"\x6b"
I32_SHL = b"\x74"
BLOCK = b"\x02\x40"
LOOP = b"\x03\x40"
BR_IF = b"\x0d"
END = b"\x0b"
MEMORY_INIT = b"\xfc\x08"
DATA_DROP = b"\xfc\x09"
MEMORY_FILL = b"\xfc\x0b"

NEXT, LAST, PLACE, COUNT, BASE = (bytes([i]) for i in range(5))


class UnexpectedModule(Exception):
    pass


def expect(condition, message):
    if not condition:
        raise UnexpectedModule(message)


def read_unsigned(data, pos):
    result = shift = 0
    while True:
        byte = data[pos]
        pos += 1
        result |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            return result, pos


def read_signed(data, pos):
    result = shift = 0
    while True:
        byte = data[pos]
        pos += 1
        result |= (byte & 0x7F) << shift
        shift += 7
        if not byte & 0x80:
            return result - (1 << shift) if byte & 0x40 else result, pos


def unsigned(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if not value:
            out.append(byte)
            return bytes(out)
        out.append(byte | 0x80)


def signed(value):
    out = bytearray()
    while True:
        byte = value & 0x7F
        value >>= 7
        if (value == 0 and not byte & 0x40) or (value == -1 and byte & 0x40):
            out.append(byte)
            return bytes(out)
        out.append(byte | 0x80)


def read_name(data, pos):
    size, pos = read_unsigned(data, pos)
    return data[pos : pos + size].decode(), pos + size


def read_sections(data):
    expect(data[:8] == b"\0asm\1\0\0\0", "not a WebAssembly module")
    sections = []
    pos = 8
    while pos < len(data):
        kind = data[pos]
        size, start = read_unsigned(data, pos + 1)
        sections.append((kind, start, start + size))
        pos = start + size
    return sections


def skip_limits(data, pos):
    flags, pos = read_unsigned(data, pos)
    _, pos = read_unsigned(data, pos)
    if flags & 1:
        _, pos = read_unsigned(data, pos)
    return pos


def read_imports(data, pos):
    functions = 0
    global_names = []
    count, pos = read_unsigned(data, pos)
    for _ in range(count):
        _, pos = read_name(data, pos)
        name, pos = read_name(data, pos)
        kind = data[pos]
        pos += 1
        if kind == 0:
            functions += 1
            _, pos = read_unsigned(data, pos)
        elif kind == 1:
            pos = skip_limits(data, pos + 1)
        elif kind == 2:
            pos = skip_limits(data, pos)
        elif kind == 3:
            global_names.append(name)
            pos += 2
        else:
            _, pos = read_unsigned(data, pos + 1)
    return functions, global_names


def read_exported_function(data, pos, wanted):
    count, pos = read_unsigned(data, pos)
    for _ in range(count):
        name, pos = read_name(data, pos)
        kind = data[pos]
        index, pos = read_unsigned(data, pos + 1)
        if kind == 0 and name == wanted:
            return index
    raise UnexpectedModule(f"{wanted} isn't exported")


def read_static_sizes(data, pos, end):
    name, pos = read_name(data, pos)
    while name == "dylink.0" and pos < end:
        kind = data[pos]
        size, pos = read_unsigned(data, pos + 1)
        if kind == 1:
            return read_unsigned(data, pos)[0]
        pos += size
    return None


def read_relocations(data, pos, end, memory_base):
    """Runs the function without memory, and returns the (address, global, addend) of everything it stores."""
    groups, pos = read_unsigned(data, pos)
    for _ in range(groups):
        _, pos = read_unsigned(data, pos)
        pos += 1
    stack = []
    values = {}
    relocations = []
    while True:
        opcode = data[pos : pos + 1]
        pos += 1
        if opcode == GLOBAL_GET:
            index, pos = read_unsigned(data, pos)
            stack.append((index, 0))
        elif opcode == I32_CONST:
            value, pos = read_signed(data, pos)
            stack.append((None, value))
        elif opcode in (I32_ADD, I32_SUB):
            right = stack.pop()
            left = stack.pop()
            if left[0] is None and opcode == I32_ADD:
                left, right = right, left
            expect(right[0] is None, "an address that isn't one base and an offset")
            stack.append((left[0], left[1] + (right[1] if opcode == I32_ADD else -right[1])))
        elif opcode == LOCAL_GET:
            index, pos = read_unsigned(data, pos)
            stack.append(values[index])
        elif opcode == LOCAL_SET:
            index, pos = read_unsigned(data, pos)
            values[index] = stack.pop()
        elif opcode == LOCAL_TEE:
            index, pos = read_unsigned(data, pos)
            values[index] = stack[-1]
        elif opcode == I32_STORE[:1]:
            _, pos = read_unsigned(data, pos)
            offset, pos = read_unsigned(data, pos)
            value = stack.pop()
            address = stack.pop()
            expect(address[0] == memory_base and value[0] is not None, "a store that isn't a relocation")
            relocations.append((address[1] + offset, value[0], value[1]))
        elif opcode == END:
            break
        else:
            raise UnexpectedModule(f"instruction 0x{opcode.hex()}")
    expect(pos == end and not stack, "code after the relocations")
    return relocations


def encode_places(places):
    """Packs sorted word indices into pairs of 16-bit numbers: words to skip, then words to fix up."""
    table = bytearray()
    position = 0
    index = 0
    while index < len(places):
        first = index
        while index + 1 < len(places) and places[index + 1] == places[index] + 1 and index + 1 - first < 0xFFFF:
            index += 1
        skip = places[first] - position
        while skip > 0xFFFF:
            table += struct.pack("<HH", 0xFFFF, 0)
            skip -= 0xFFFF
        table += struct.pack("<HH", skip, index + 1 - first)
        position = places[index] + 1
        index += 1
    return bytes(table)


def decode_places(table):
    places = []
    position = 0
    for skip, count in struct.iter_unpack("<HH", table):
        position += skip
        places += range(position, position + count)
        position += count
    return places


def build_function(memory_base, scratch, table_size, groups):
    table_address = GLOBAL_GET + memory_base + I32_CONST + signed(scratch) + I32_ADD
    size = I32_CONST + signed(table_size)
    code = unsigned(1) + unsigned(5) + b"\x7f"
    code += table_address + LOCAL_TEE + NEXT + I32_CONST + signed(0) + size + MEMORY_INIT + unsigned(1) + unsigned(0)
    code += DATA_DROP + unsigned(1)
    for base, group_size in groups:
        code += GLOBAL_GET + memory_base + LOCAL_SET + PLACE
        code += GLOBAL_GET + unsigned(base) + LOCAL_SET + BASE
        code += LOCAL_GET + NEXT + I32_CONST + signed(group_size) + I32_ADD + LOCAL_SET + LAST
        code += LOOP
        code += LOCAL_GET + NEXT + I32_LOAD16_U + unsigned(0) + I32_CONST + signed(2) + I32_SHL
        code += LOCAL_GET + PLACE + I32_ADD + LOCAL_SET + PLACE
        code += LOCAL_GET + NEXT + I32_LOAD16_U + unsigned(2) + LOCAL_SET + COUNT
        code += LOCAL_GET + NEXT + I32_CONST + signed(4) + I32_ADD + LOCAL_SET + NEXT
        code += BLOCK + LOCAL_GET + COUNT + I32_EQZ + BR_IF + unsigned(0)
        code += LOOP
        code += LOCAL_GET + PLACE + LOCAL_GET + PLACE + I32_LOAD + unsigned(0)
        code += LOCAL_GET + BASE + I32_ADD + I32_STORE + unsigned(0)
        code += LOCAL_GET + PLACE + I32_CONST + signed(4) + I32_ADD + LOCAL_SET + PLACE
        code += LOCAL_GET + COUNT + I32_CONST + signed(1) + I32_SUB + LOCAL_TEE + COUNT + BR_IF + unsigned(0)
        code += END + END
        code += LOCAL_GET + NEXT + LOCAL_GET + LAST + I32_NE + BR_IF + unsigned(0)
        code += END
    code += table_address + I32_CONST + signed(0) + size + MEMORY_FILL + unsigned(0)
    return code + END


def compact_relocations(module):
    """Returns the module with a small relocation function, or raises UnexpectedModule if it isn't laid out as expected."""
    sections = read_sections(module)
    first = {}
    static_size = None
    for kind, start, end in sections:
        first.setdefault(kind, (start, end))
        if kind == SECTION_CUSTOM:
            name, _ = read_name(module, start)
            expect(not name.startswith(".debug") and name != "sourceMappingURL", "debug information")
            static_size = static_size or read_static_sizes(module, start, end)
    for kind in (SECTION_IMPORT, SECTION_EXPORT, SECTION_CODE, SECTION_DATA, SECTION_DATA_COUNT):
        expect(kind in first, f"no section {kind}")
    expect(static_size, "no size for the static data")

    imported_functions, global_names = read_imports(module, first[SECTION_IMPORT][0])
    expect("__memory_base" in global_names, "no memory base")
    memory_base = global_names.index("__memory_base")
    function = read_exported_function(module, first[SECTION_EXPORT][0], FUNCTION) - imported_functions

    functions, body = read_unsigned(module, first[SECTION_CODE][0])
    expect(0 <= function < functions, "the relocation function is imported")
    for _ in range(function):
        size, body = read_unsigned(module, body)
        body += size
    size, body_start = read_unsigned(module, body)
    body_end = body_start + size
    relocations = read_relocations(module, body_start, body_end, memory_base)

    segments, pos = read_unsigned(module, first[SECTION_DATA][0])
    prefix = b"\0" + GLOBAL_GET + unsigned(memory_base) + END
    expect(segments == 1 and module[pos : pos + len(prefix)] == prefix, "more than one block of static data")
    size, pos = read_unsigned(module, pos + len(prefix))
    static_data = bytearray(module[pos : pos + size])

    places = defaultdict(list)
    for address, base, addend in relocations:
        expect(address % 4 == 0 and address + 4 <= len(static_data), "a pointer outside the static data")
        struct.pack_into("<I", static_data, address, addend & 0xFFFFFFFF)
        places[base].append(address // 4)
    expect(len({address for address, _, _ in relocations}) == len(relocations), "a pointer that is stored twice")

    table = b""
    groups = []
    for base in sorted(places):
        places[base].sort()
        encoded = encode_places(places[base])
        expect(decode_places(encoded) == places[base], "a table that doesn't match")
        groups.append((base, len(encoded)))
        table += encoded

    scratch = (len(static_data) + 15) & ~15
    expect(scratch + len(table) <= static_size, "no room for the table")

    code = build_function(unsigned(memory_base), scratch, len(table), groups)
    replaced = {
        SECTION_CODE: module[first[SECTION_CODE][0] : body]
        + unsigned(len(code))
        + code
        + module[body_end : first[SECTION_CODE][1]],
        SECTION_DATA: unsigned(2)
        + prefix
        + unsigned(len(static_data))
        + static_data
        + b"\1"
        + unsigned(len(table))
        + table,
        SECTION_DATA_COUNT: unsigned(2),
    }
    out = bytearray(module[:8])
    for kind, start, end in sections:
        content = replaced.get(kind, module[start:end])
        out += bytes([kind]) + unsigned(len(content)) + content
    return bytes(out), len(relocations)


def compact_side_module(target, source, env):
    from methods import print_info, print_warning

    path = target[0].get_abspath()
    with open(path, "rb") as f:
        module = f.read()
    try:
        compacted, count = compact_relocations(module)
    except UnexpectedModule as error:
        print_warning(f"Keeping the linker's relocation function in {path}, found {error}.")
        return
    with open(path, "wb") as f:
        f.write(compacted)
    print_info(f"Replaced the code of {count} relocations with a table, saving {len(module) - len(compacted)} bytes.")
