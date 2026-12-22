import re
import struct
import sys
from pathlib import Path


def elf_sections(data):
    offset, = struct.unpack_from("<Q", data, 40)
    size, count, names = struct.unpack_from("<HHH", data, 58)
    headers = [struct.unpack_from("<IIQQQQ", data, offset + index * size) for index in range(count)]
    start = headers[names][4]
    for name, kind, _, _, where, length in headers:
        if kind != 8:
            yield text(data, start + name)[0], data[where:where + length]


def pe_sections(data):
    header, = struct.unpack_from("<I", data, 60)
    count, _, symbols, symbol_count, optional = struct.unpack_from("<HIIIH", data, header + 6)
    strings = symbols + symbol_count * 18
    for index in range(count):
        entry = header + 24 + optional + index * 40
        name = data[entry:entry + 8].rstrip(b"\0").decode()
        if name.startswith("/"):
            name = text(data, strings + int(name[1:]))[0]
        size, _, raw, where = struct.unpack_from("<IIII", data, entry + 8)
        yield name, data[where:where + min(size, raw)]


def text(data, offset):
    end = data.index(b"\0", offset)
    return data[offset:end].decode("utf-8", "replace"), end + 1


def leb(data, offset):
    value = shift = 0
    while True:
        byte = data[offset]
        value |= (byte & 127) << shift
        offset, shift = offset + 1, shift + 7
        if byte < 128:
            return value, offset


def entries(data, offset, strings):
    count, offset = data[offset], offset + 1
    layout = []
    for _ in range(count):
        content, offset = leb(data, offset)
        form, offset = leb(data, offset)
        layout.append((content, form))
    count, offset = leb(data, offset)
    found = []
    for _ in range(count):
        entry = {}
        for content, form in layout:
            if form == 0x08:
                value, offset = text(data, offset)
            elif form in (0x0E, 0x1F):
                section = strings[".debug_str" if form == 0x0E else ".debug_line_str"]
                value, offset = text(section, struct.unpack_from("<I", data, offset)[0])[0], offset + 4
            elif form == 0x1E:
                value, offset = None, offset + 16
            elif form == 0x0B:
                value, offset = data[offset], offset + 1
            elif form == 0x05:
                value, offset = struct.unpack_from("<H", data, offset)[0], offset + 2
            elif form == 0x0F:
                value, offset = leb(data, offset)
            else:
                raise ValueError(f"unknown form {form:#x} in a line table")
            entry[content] = value
        found.append((entry[1], entry.get(2, 0)))
    return found, offset


def tables(sections):
    data = sections[".debug_line"]
    offset = 0
    while offset < len(data):
        length, version = struct.unpack_from("<IH", data, offset)
        if length == 0:
            offset += 4
            continue
        place = offset + (8 if version >= 5 else 6) + 4
        place += 5 if version >= 4 else 4
        place += data[place]
        if version >= 5:
            folders, place = entries(data, place, sections)
            files, _ = entries(data, place, sections)
            yield [name for name, _ in folders], files
        else:
            folders, files = [""], []
            while data[place]:
                name, place = text(data, place)
                folders.append(name)
            place += 1
            while data[place]:
                name, place = text(data, place)
                folder, place = leb(data, place)
                for _ in range(2):
                    _, place = leb(data, place)
                files.append((name, folder))
            yield folders, files
        offset += 4 + length


def main():
    program, folder = sys.argv[1:3]
    data = Path(program).read_bytes()
    sections = dict(elf_sections(data) if data[:4] == b"\x7fELF" else pe_sections(data))
    label = Path(program).name
    source = f"llvm-project/compiler-rt/lib/{folder}/"
    if ".debug_line" not in sections or ".debug_str" not in sections:
        print(f"{label} has no line table for compiler-rt/lib/{folder}")
        return 1
    names = set()
    for folders, files in tables(sections):
        names.update(folders)
        names.update(f"{folders[index]}/{name}" if folders[index] else name for name, index in files)
    described = {name for name in sections[".debug_str"].decode("utf-8", "replace").split("\0") if "compiler-rt" in name}
    wrong = sorted(name for name in names | described if re.search(r"\\|(?:^|[ (])(?:/|[A-Za-z]:|\.\./)", name))
    for name in wrong[:10]:
        print(f"{label} names {name} in its debug information")
    if not any(name.startswith(source) for name in names):
        print(f"{label} has no line table for compiler-rt/lib/{folder}")
        return 1
    return 1 if wrong else 0


sys.exit(main())
