import pathlib
import struct
import sys

ELF_TYPES = {1: "REL", 2: "EXEC", 3: "DYN"}
CPUS = {0x01000007: "x86_64", 0x0100000C: "aarch64"}


def elf(data):
    kind = struct.unpack_from("<H", data, 16)[0]
    table = struct.unpack_from("<Q", data, 32)[0]
    size, count = struct.unpack_from("<2H", data, 54)
    segments = [struct.unpack_from("<2I6Q", data, table + size * index) for index in range(count)]
    interpreter = "none"
    needed = []
    text_relocations = "no"
    for segment, _, offset, _, _, length, _, _ in segments:
        if segment == 3:
            interpreter = data[offset:offset + length].rstrip(b"\0").decode()
        if segment != 2:
            continue
        entries = []
        for index in range(length // 16):
            tag, value = struct.unpack_from("<2Q", data, offset + 16 * index)
            if tag == 0:
                break
            entries.append((tag, value))
        address = dict(entries).get(5, 0)
        strings = next((s[2] + address - s[3] for s in segments if s[0] == 1 and s[3] <= address < s[3] + s[5]), 0)
        for tag, value in entries:
            if tag == 1:
                needed.append(data[strings + value:data.index(b"\0", strings + value)].decode())
            if tag == 22 or (tag == 30 and value & 4):
                text_relocations = "yes"
    return [f"elf {ELF_TYPES.get(kind, kind)} interpreter={interpreter} needed={','.join(needed) or 'none'} textrel={text_relocations}"]


def macho(data):
    if data[:4] == b"\xca\xfe\xba\xbe":
        lines = []
        for index in range(struct.unpack_from(">I", data, 4)[0]):
            _, _, offset, size, _ = struct.unpack_from(">5I", data, 8 + 20 * index)
            lines += macho(data[offset:offset + size])
        return lines
    cpu = CPUS[struct.unpack_from("<I", data, 4)[0]]
    offset = 32
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        command, size = struct.unpack_from("<2I", data, offset)
        if command == 0x32:
            version = struct.unpack_from("<I", data, offset + 12)[0]
            return [f"macho {cpu} minos={version >> 16}.{version >> 8 & 255}.{version & 255}"]
        offset += size
    return [f"macho {cpu} minos=none"]


try:
    contents = pathlib.Path(sys.argv[1]).read_bytes()
except OSError as error:
    sys.exit(f"image: {error}")
if contents[:4] == b"\x7fELF":
    report = elf(contents)
elif contents[:4] in (b"\xca\xfe\xba\xbe", b"\xcf\xfa\xed\xfe"):
    report = macho(contents)
else:
    sys.exit(f"image: {sys.argv[1]} is neither ELF nor Mach-O")
print("\n".join(sorted(report)))
