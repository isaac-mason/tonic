import fnmatch
import os
import re
import sys

import lit.formats
import lit.Test
import lit.TestRunner as runner

KINDS = ("skip", "differs", "fault")
TARGETS = re.compile(
    r"(?:x86_64|amd64|aarch64|arm64)(?:-\w+)?-"
    r"(?:linux(?:-gnu[\d.]*|-musl|-none)?|(?:macos|macosx|darwin)[\d.]*|mingw32|windows-gnu)"
    r"|wasm(?:32|64)(?:-(?:unknown|none))*")
NAMED_TARGET = re.compile(r"""(?<![\w-])(?:--?target[= ]+|-darwin-target-variant[= ]+)["']?([^\s"']+)""")
NAMED_CPU = re.compile(r"""(?<![\w-])(?:-arch +|-Xarch_)["']?([^\s"']+)""")
REFUSED = re.compile(
    r"(?<![\w-])(?:-mx?32(?![\w=-])(?!.* -m64\b)"
    r"|-m(?:iphoneos|ios|iphonesimulator|ios-simulator|tvos|appletvos|tvos-simulator|appletvsimulator|watchos|watchos-simulator|watchsimulator)-version-min="
    r"|-mtargetos=(?:ios|tvos|watchos|xros|visionos))")
CPUS = ("x86_64", "arm64", "host")
OUTPUT = re.compile(r"%t[\w./-]*")
CREATES = re.compile(r"(?:touch|mkdir)\s")
STATE = re.compile(r"(?:cd|export)\s")


class Entry:
    def __init__(self, number, text):
        rule, separator, self.reason = text.partition(" : ")
        self.kind, files, self.pattern = (rule.split(None, 2) + ["*"])[:3]
        self.kind, _, self.host = self.kind.partition("@")
        if not separator or self.kind not in KINDS or self.host not in ("", "linux", "darwin", "win32"):
            raise ValueError(f"excluded.txt:{number}: expected 'skip|differs|fault[@linux|@darwin|@win32] files pattern : reason'")
        self.number = number
        self.files = files.split(",")
        parts = [re.escape(part) for part in " ".join(self.pattern.split()).split("*")]
        self.expression = re.compile(".*".join(parts))


def read_entries(path):
    with open(path, encoding="utf-8") as file:
        lines = enumerate(file.read().splitlines(), 1)
    entries = [Entry(number, line) for number, line in lines if line and not line.startswith("#")]
    return [entry for entry in entries if entry.host in ("", sys.platform)]


def refuses_target(command):
    return (any(not TARGETS.fullmatch(name) for name in NAMED_TARGET.findall(command))
            or any(name not in CPUS for name in NAMED_CPU.findall(command))
            or REFUSED.search(command) is not None)


class DriverTest(lit.formats.ShTest):
    def __init__(self, entries):
        super().__init__()
        self.entries = entries

    def entry(self, name, text):
        for entry in self.entries:
            if any(fnmatch.fnmatchcase(name, files) for files in entry.files) and entry.expression.search(text):
                return entry
        return None

    def execute(self, test, lit_config):
        script = runner.parseIntegratedTestScript(test)
        if isinstance(script, lit.Test.Result):
            return script
        directory, base = runner.getTempPaths(test)
        os.makedirs(directory, exist_ok=True)
        lines = [line for line in script if isinstance(line, runner.CommandDirective)]
        conditions = {feature: True for feature in test.config.available_features}
        try:
            commands = runner.applySubstitutions(script, runner.getDefaultSubstitutions(test, directory, base), conditions,
                                                 test.config.recursiveExpansionLimit)
        except ValueError as error:
            return lit.Test.Result(lit.Test.UNRESOLVED, str(error))

        name = "/".join(test.path_in_suite)
        used = set()
        absent = {}
        report = []
        state = []
        ran = failed = 0
        for line, command in zip(lines, commands):
            command = re.sub(r"^%dbg\([^)]*\)\s*", "", command)
            text = " ".join(re.sub(r"^%dbg\([^)]*\)\s*", "", line.command).split())
            compiles = "%clang" in text or "%{" in text
            outputs = OUTPUT.findall(text)
            entry = self.entry(name, text)
            if entry:
                used.add(entry)
            skipped = (entry and entry.kind == "skip") or refuses_target(command)
            creates = not compiles and CREATES.match(text) is not None
            if not compiles and not creates and not skipped:
                skipped = any(absent.get(output) for output in outputs)
            if compiles or creates or skipped:
                absent.update((output, skipped or entry is not None) for output in outputs)
            if skipped:
                continue
            ran += 1
            try:
                out, err, code, _, _ = runner.executeScriptInternal(test, lit_config, base, state + [command], directory)
            except runner.ScriptFatal as error:
                out, err, code = str(error), "", 1
            state += [part for part in re.split(r"\s*&&\s*", command) if STATE.match(part)]
            if entry and not code:
                failed += 1
                report.append(f"line {line.start_line_number} now passes; excluded.txt:{entry.number} says: {entry.reason}\n{text}")
            elif code and not entry:
                failed += 1
                report.append(f"line {line.start_line_number} failed: {text}\n{out}{err}")
        for entry in self.entries:
            if name in entry.files and entry not in used:
                failed += 1
                report.append(f"excluded.txt:{entry.number} matches no line of {name}")
        if failed:
            return lit.Test.Result(lit.Test.FAIL, "\n".join(report))
        return lit.Test.Result(lit.Test.PASS if ran else lit.Test.UNSUPPORTED, "")
