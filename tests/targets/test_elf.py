#!/usr/bin/env python3
import struct
import sys
import unittest
from pathlib import Path

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parent))
import elf_file


def build(bits, order):
    end = "<" if order == "little" else ">"
    wide = bits == 64

    def pack(form, *values):
        return struct.pack(end + form, *values)

    def symbol(name, info, section):
        if wide:
            return pack("IBBHQQ", name, info, 0, section, 0, 0)
        return pack("IIIBBH", name, 0, 0, info, 0, section)

    strings = b"\0libc.so.6\0puts\0GLIBC_2.0\0here\0libx.so\0"
    at = strings.index
    interpreter = b"/lib/ld.so.1\0"
    dynamic = pack("qQ" if wide else "iI", 1, at(b"libc.so.6")) + pack("qQ" if wide else "iI", 14, at(b"libx.so"))
    dynamic += pack("qQ" if wide else "iI", 0, 0)
    symbols = symbol(0, 0, 0) + symbol(at(b"puts"), 0x12, 0) + symbol(at(b"here"), 0x22, 5)
    versym = pack("HHH", 0, 2, 0x8003)
    verneed = pack("HHIII", 1, 1, at(b"libc.so.6"), 16, 0) + pack("IHHII", 0, 0, 2, at(b"GLIBC_2.0"), 0)
    verdef = pack("HHHHIII", 1, 0, 3, 1, 0, 20, 0) + pack("II", at(b"here"), 0)
    note = pack("III", 8, 4, 1) + b"NetBSD\0\0" + pack("I", 1001000000)
    bodies = [(0, b"", 0, 0), (3, strings, 0, 0), (6, dynamic, 1, 0), (11, symbols, 1, 0), (0x6FFFFFFF, versym, 3, 0),
              (0x6FFFFFFE, verneed, 1, 1), (0x6FFFFFFD, verdef, 1, 1), (7, note, 0, 0)]
    header_size = 64 if wide else 52
    program_size = 56 if wide else 32
    section_size = 64 if wide else 40
    offset = header_size + program_size
    interpreter_at = offset
    content = interpreter
    offset += len(interpreter)
    table = []
    for kind, body, link, info in bodies:
        content += body
        if wide:
            table.append(pack("IIQQQQIIQQ", 0, kind, 0, 0, offset, len(body), link, info, 1, 0))
        else:
            table.append(pack("IIIIIIIIII", 0, kind, 0, 0, offset, len(body), link, info, 1, 0))
        offset += len(body)
    ident = b"\x7fELF" + bytes([2 if wide else 1, 1 if order == "little" else 2, 1, 9]) + bytes(8)
    header = ident + pack("HHIQQQIHHHHHH" if wide else "HHIIIIIHHHHHH", 3, 8, 1, 0, header_size, offset, 0x70001007, header_size,
                          program_size, 1, section_size, len(bodies), 1)
    if wide:
        program = pack("IIQQQQQQ", 3, 4, interpreter_at, 0, 0, len(interpreter), len(interpreter), 1)
    else:
        program = pack("IIIIIIII", 3, interpreter_at, 0, 0, len(interpreter), len(interpreter), 4, 1)
    return header + program + content + b"".join(table)


class Reader(unittest.TestCase):
    def test_every_class_and_order(self):
        for bits in (32, 64):
            for order in ("little", "big"):
                with self.subTest(bits=bits, order=order):
                    read = elf_file.Elf(build(bits, order))
                    self.assertEqual((read.bits, read.order, read.machine, read.flags, read.osabi), (bits, order, 8, 0x70001007, 9))
                    self.assertEqual(read.interpreter, "/lib/ld.so.1")
                    self.assertEqual(read.needed, ["libc.so.6"])
                    self.assertEqual(read.soname, "libx.so")
                    self.assertEqual(read.symbols(), [elf_file.Symbol("puts", False, False, "GLIBC_2.0", False),
                                                      elf_file.Symbol("here", True, True, "here", True)])
                    note = read.notes()[0]
                    self.assertEqual((note.name, note.type), ("NetBSD", 1))
                    self.assertEqual(int.from_bytes(note.desc, order), 1001000000)

    def test_other_files(self):
        with self.assertRaises(ValueError):
            elf_file.Elf(b"!<arch>\n" + bytes(64))


if __name__ == "__main__":
    unittest.main()
