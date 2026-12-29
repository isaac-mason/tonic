import struct
from collections import namedtuple

Symbol = namedtuple("Symbol", "name defined weak version hidden")
Note = namedtuple("Note", "name type desc")

PT_INTERP = 3
SHT_DYNAMIC = 6
SHT_NOTE = 7
SHT_DYNSYM = 11
SHT_VERDEF = 0x6FFFFFFD
SHT_VERNEED = 0x6FFFFFFE
SHT_VERSYM = 0x6FFFFFFF
DT_NEEDED = 1
DT_SONAME = 14
DT_RUNPATH = 29


class Elf:
    def __init__(self, data):
        if data[:4] != b"\x7fELF" or data[4] not in (1, 2) or data[5] not in (1, 2):
            raise ValueError("not an ELF file")
        self.data = data
        self.bits = 32 if data[4] == 1 else 64
        self.order = "little" if data[5] == 1 else "big"
        self.end = "<" if data[5] == 1 else ">"
        self.osabi = data[7]
        wide = self.bits == 64
        header = "HHIQQQIHHHHHH" if wide else "HHIIIIIHHHHHH"
        (self.type, self.machine, _, self.entry, phoff, shoff, self.flags, _, phentsize, phnum, shentsize, shnum, names) = self.unpack(header, 16)
        self.interpreter = None
        for index in range(phnum):
            at = phoff + index * phentsize
            if wide:
                kind, _, offset, _, _, size = self.unpack("IIQQQQ", at)
            else:
                kind, offset, _, _, size = self.unpack("IIIII", at)
            if kind == PT_INTERP:
                self.interpreter = data[offset:offset + size].rstrip(b"\0").decode()
        self.sections = []
        for index in range(shnum):
            at = shoff + index * shentsize
            fields = self.unpack("IIQQQQIIQQ" if wide else "IIIIIIIIII", at)
            self.sections.append({"type": fields[1], "offset": fields[4], "size": fields[5], "link": fields[6], "info": fields[7],
                                  "entry": fields[9], "name": fields[0], "address": fields[3]})
        self.names = names

    def unpack(self, form, at):
        return struct.unpack_from(self.end + form, self.data, at)

    def body(self, section):
        return self.data[section["offset"]:section["offset"] + section["size"]]

    def string(self, table, at):
        text = self.body(self.sections[table])
        return text[at:text.index(b"\0", at)].decode()

    def of_type(self, kind):
        return [section for section in self.sections if section["type"] == kind]

    def dynamic_strings(self, tag):
        found = []
        for section in self.of_type(SHT_DYNAMIC):
            size = 16 if self.bits == 64 else 8
            for at in range(section["offset"], section["offset"] + section["size"], size):
                key, value = self.unpack("qQ" if self.bits == 64 else "iI", at)
                if key == 0:
                    break
                if key == tag:
                    found.append(self.string(section["link"], value))
        return found

    @property
    def needed(self):
        return self.dynamic_strings(DT_NEEDED)

    @property
    def runpath(self):
        return self.dynamic_strings(DT_RUNPATH)

    @property
    def soname(self):
        names = self.dynamic_strings(DT_SONAME)
        return names[0] if names else None

    def version_names(self):
        names = {}
        for section in self.of_type(SHT_VERDEF):
            at = section["offset"]
            for _ in range(section["info"]):
                _, _, index, _, _, aux, following = self.unpack("HHHHIII", at)
                names[index] = self.string(section["link"], self.unpack("II", at + aux)[0])
                at += following
        for section in self.of_type(SHT_VERNEED):
            at = section["offset"]
            for _ in range(section["info"]):
                _, count, _, aux, following = self.unpack("HHIII", at)
                inner = at + aux
                for _ in range(count):
                    _, _, index, name, step = self.unpack("IHHII", inner)
                    names[index] = self.string(section["link"], name)
                    inner += step
                at += following
        return names

    def symbols(self):
        return [symbol for symbol, _ in self.symbol_info()]

    def symbol_info(self):
        names = self.version_names()
        indices = []
        for section in self.of_type(SHT_VERSYM):
            indices = [self.unpack("H", section["offset"] + at)[0] for at in range(0, section["size"], 2)]
        found = []
        for section in self.of_type(SHT_DYNSYM):
            size = 24 if self.bits == 64 else 16
            for number in range(1, section["size"] // size):
                at = section["offset"] + number * size
                if self.bits == 64:
                    name, info, _, where, _, _ = self.unpack("IBBHQQ", at)
                else:
                    name, _, _, info, _, where = self.unpack("IIIBBH", at)
                if not name or info >> 4 == 0:
                    continue
                index = indices[number] if number < len(indices) else 1
                symbol = Symbol(self.string(section["link"], name), where != 0, info >> 4 == 2,
                                names.get(index & 0x7FFF) if index & 0x7FFF > 1 else None, bool(index & 0x8000))
                found.append((symbol, info))
        return found

    def unwind_of_entry(self):
        """The return address register and the first unwind instructions of the function that the program starts at."""
        for section in self.sections:
            if self.string(self.names, section["name"]) != ".eh_frame":
                continue
            at, end = section["offset"], section["offset"] + section["size"]
            while at + 4 <= end:
                size = self.unpack("I", at)[0]
                at += 4
                if size == 0:
                    break
                back = self.unpack("I", at)[0]
                common = at - back
                # A version, "zR", one byte for each alignment factor and the register, and 4-byte relative addresses.
                if back and self.data[common + 8:common + 12] == b"\1zR\0" and self.data[common + 15:common + 17] == b"\1\x1b":
                    start = section["address"] + at + 4 - section["offset"] + self.unpack("i", at + 4)[0]
                    if start <= self.entry < start + self.unpack("I", at + 8)[0]:
                        return self.data[common + 14], self.data[at + 13:at + size]
                at += size
        return None

    def notes(self):
        found = []
        for section in self.of_type(SHT_NOTE):
            at, end = section["offset"], section["offset"] + section["size"]
            while at + 12 <= end:
                name_size, desc_size, kind = self.unpack("III", at)
                at += 12
                name = self.data[at:at + name_size].rstrip(b"\0").decode("latin-1")
                at += name_size + (-name_size % 4)
                found.append(Note(name, kind, self.data[at:at + desc_size]))
                at += desc_size + (-desc_size % 4)
        return found


def read(path):
    with open(path, "rb") as file:
        return Elf(file.read())
