#!/usr/bin/env python3
import unittest

from commands import Accepted, HERE, Row, explain, read_table

RECOVER = "-fsanitize-recover=alignment,null"

REGRESSIONS = [
    ("ubsan-recover", "cc1.flags", RECOVER, "none"),
    ("link-pie", "link.mode", "pie", "dynamic"),
    ("link-pie", "link.entry", "Scrt1.o", "crt1.o"),
    ("link-pie-musl", "link.mode", "pie", "static"),
    ("link-pie-musl", "link.entry", "Scrt1.o", "crt1.o"),
    ("link-cxx-gnu", "link.defaults", "unwinder", "none"),
    ("link-cxx-musl", "link.defaults", "unwinder", "none"),
    ("link-cxx-windows", "link.defaults", "unwinder", "none"),
    ("shared-cxx", "link.defaults", "unwinder", "none"),
    ("link-order", "link.inputs", "-lx", "none"),
    ("link-gnu", "link.defaults", "none", "builtins"),
    ("link-windows", "link.defaults", "none", "builtins"),
    ("no-start-files", "link.mode", "pie", "static"),
    ("no-start-files", "link.loader", "/lib64/ld-linux-x86-64.so.2", "none"),
    ("tsan-gnu", "link.mode", "pie", "dynamic"),
    ("unused-argument", "diagnostics", "warning:_-lm:_'linker'_input_unused", "none"),
    ("unwind-library", "link.defaults", "unwinder", "none"),
    ("gui-windows", "link.defaults", "gdi32", "none"),
    ("gui-windows", "link.defaults", "comdlg32", "none"),
]

ACCEPTED = [
    ("ubsan-compile", "cc1.flags", RECOVER, "none"),
    ("link-gnu", "link.mode", "pie", "dynamic"),
    ("link-gnu", "link.entry", "Scrt1.o", "crt1.o"),
    ("link-musl", "link.mode", "pie", "static"),
    ("link-gnu", "link.defaults", "unwinder", "none"),
    ("link-windows", "link.defaults", "unwinder", "none"),
    ("link-order", "link.placement", "entry,inputs,defaults", "entry,inputs,defaults,inputs,defaults"),
    ("link-macos", "link.defaults", "none", "builtins"),
]


class AcceptedDifferences(unittest.TestCase):
    def setUp(self):
        self.rows = {row.name: row for row in read_table(HERE / "commands.txt", Row)}
        self.accepted = read_table(HERE / "accepted.txt", Accepted)

    def explained(self, name, *difference):
        return [entry.line for entry in explain(self.accepted, name, self.rows[name].target, difference)]

    def test_regressions_are_not_accepted(self):
        for regression in REGRESSIONS:
            with self.subTest(regression):
                self.assertEqual(self.explained(*regression), [])

    def test_known_differences_are_accepted(self):
        for difference in ACCEPTED:
            with self.subTest(difference):
                self.assertNotEqual(self.explained(*difference), [])

    def test_every_named_row_must_differ(self):
        entry = Accepted("link-gnu,link-musl,gone * link.mode pie dynamic : a reason", 1)
        explain([entry], "link-gnu", "x86_64-linux-gnu", ("link.mode", "pie", "dynamic"))
        self.assertEqual(list(entry.unused(self.rows.values())), ["link-musl", "gone"])


if __name__ == "__main__":
    unittest.main()
