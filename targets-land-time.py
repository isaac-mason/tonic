import os, statistics, subprocess, sys, tempfile, time
new, old = sys.argv[1:]
work = tempfile.mkdtemp()
source = os.path.join(work, "small.c")
open(source, "w").write('#include <stdio.h>\nint main(void) { return puts("small") < 0; }\n')
commands = {"--version": ["--version"], "cc -c": ["cc", "-c", source, "-o", os.path.join(work, "s.o")],
            "cc link": ["cc", source, "-o", os.path.join(work, "s")]}
for name, arguments in commands.items():
    for tool in (new, old):
        subprocess.run([tool, *arguments], check=True, stdout=subprocess.DEVNULL)
    ratios, times = [], {new: [], old: []}
    for index in range(400):
        pair = {}
        for tool in ((new, old) if index % 2 else (old, new)):
            start = time.perf_counter()
            subprocess.run([tool, *arguments], check=True, stdout=subprocess.DEVNULL)
            pair[tool] = time.perf_counter() - start
            times[tool].append(pair[tool])
        ratios.append(pair[new] / pair[old])
    print(f"TIME {name}: old {1000 * statistics.median(times[old]):.2f} ms, new {1000 * statistics.median(times[new]):.2f} ms, "
          f"change {100 * (statistics.median(ratios) - 1):+.1f}%")
