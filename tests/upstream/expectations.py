import fnmatch
import json
from pathlib import Path

import lit.formats
import lit.Test

KINDS = ("skip", "fails", "differs")
WILD = "*?["


class Entry:
    def __init__(self, path, number, text):
        rule, separator, self.reason = text.partition(" : ")
        fields = rule.split()
        self.place = f"{path.name}:{number}"
        if not separator or not self.reason or len(fields) != 4 or fields[0] not in KINDS:
            raise ValueError(f"{self.place}: expected 'skip|fails|differs suite target tests : reason'")
        self.kind, self.suite, self.target, tests = fields
        self.tests = tests.split(",")

    def covers(self, suite, target):
        return fnmatch.fnmatchcase(suite, self.suite) and fnmatch.fnmatchcase(target, self.target)

    def matches(self, name):
        return any(fnmatch.fnmatchcase(name, tests) for tests in self.tests)


def read_entries(path, suite, target, source):
    path = Path(path)
    entries = [Entry(path, number, line) for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1)
               if line and not line.startswith("#")]
    entries = [entry for entry in entries if entry.covers(suite, target)]
    for entry in entries:
        for tests in entry.tests:
            exact = ".gen." not in tests and not any(letter in tests for letter in WILD)
            if exact and not (Path(source) / tests).is_file():
                raise ValueError(f"{entry.place}: there is no test {tests}")
    return entries


class Expecting(lit.formats.FileBasedTest):
    def __init__(self, format, entries, only=None):
        self.format = format
        self.entries = entries
        self.only = set(json.loads(Path(only).read_text(encoding="utf-8"))) if only else None

    def getTestsForPath(self, *arguments):
        for test in self.format.getTestsForPath(*arguments):
            if self.only is None or test.getFullName() in self.only:
                yield test

    def execute(self, test, lit_config):
        name = "/".join(test.path_in_suite)
        entry = next((entry for entry in self.entries if entry.matches(name)), None)
        if entry and entry.kind == "skip":
            return lit.Test.Result(lit.Test.UNSUPPORTED, f"{entry.place}: {entry.reason}")
        result = self.format.execute(test, lit_config)
        if isinstance(result, tuple):
            result = lit.Test.Result(*result)
        if not entry or result.code is lit.Test.UNSUPPORTED:
            return result
        expected = lit.Test.FAIL if test.isExpectedToFail() else lit.Test.PASS
        if result.code is expected:
            return lit.Test.Result(lit.Test.UNRESOLVED, f"now passes; {entry.place} says: {entry.reason}")
        return lit.Test.Result(lit.Test.XFAIL, f"{entry.place}: {entry.kind}: {entry.reason}\n{result.output}")
