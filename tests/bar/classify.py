"""Explain changed real/ objects by reproducing the original bytes with tonic."""

import argparse
import hashlib
import itertools
import subprocess
import tempfile
from collections import Counter
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from compile import drivers, source_files


def classify(before, current, reference, source, options, changes):
    with tempfile.TemporaryDirectory() as directory:
        obj = Path(directory) / "unit.o"

        def build(compiler, extra=()):
            obj.unlink(missing_ok=True)
            subprocess.run([*compiler, *extra, "-O2", "-c", *options, source, "-o", obj], check=True)
            return hashlib.sha256(obj.read_bytes()).hexdigest()

        # Always measure the three default invocations first. Diagnostic options
        # below are used only with the current tonic and never affect the score.
        expected = build(reference)
        old = build(before)
        new = build(current)
        if new != expected:
            return "still differs", old == expected
        if old == expected:
            return "unchanged", True
        for count in range(1, len(changes) + 1):
            for subset in itertools.combinations(changes, count):
                flags = [flag for name in subset for flag in changes[name]]
                if build(current, flags) == old:
                    return " + ".join(subset), False
        return "unexplained", False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("tonic", type=Path)
    parser.add_argument("clang", type=Path)
    parser.add_argument("source", type=Path)
    parser.add_argument("--only", help="one source path suffix")
    parser.add_argument("--jobs", type=int, default=1)
    args = parser.parse_args()
    old, current, clang, source = (p.absolute() for p in (args.before, args.tonic, args.clang, args.source))
    commands = drivers(current, clang, False)
    before = drivers(old, clang, False)["tonic"]
    changes = {
        "ident": ["-fno-ident"],
        "PIC": ["-fno-pic"],
        "file macros": ["-ffile-prefix-map=" + str(Path.cwd()) + "=.",
                        "-ffile-prefix-map=" + str(current.parent / "lib") + "=lib"],
    }
    files = [(path, flags) for path, flags in source_files(source)["real"]
             if not args.only or path.as_posix().endswith(args.only)]
    if not files or (args.only and len(files) != 1):
        parser.error(f"matched {len(files)} files")

    def run(item):
        path, flags = item
        return classify(before, commands["tonic"], commands["clang"], path, flags, changes)

    counts = Counter()
    original = 0
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for (path, _), (cause, matched) in zip(files, pool.map(run, files)):
            original += matched
            counts[cause] += 1
            print(f"{path.relative_to(source)}\t{cause}", flush=True)
    for cause, count in sorted(counts.items()):
        print(f"{cause}\t{count}")
    print(f"Original matches {original}/{len(files)}, current matches {len(files)-counts['still differs']}/{len(files)}")
    if counts["unexplained"] or counts["still differs"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
