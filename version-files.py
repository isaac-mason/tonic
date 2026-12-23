import os, platform, statistics as st, subprocess, sys, time
sides = dict(a.split("=", 1) for a in sys.argv[2:]); base = next(iter(sides)); label = sys.argv[1]
null = os.open(os.devnull, os.O_RDWR)
def run(c):
    s = time.perf_counter_ns(); p = os.posix_spawn(c[0], c, os.environ, file_actions=[(os.POSIX_SPAWN_DUP2, null, 1), (os.POSIX_SPAWN_DUP2, null, 2)])
    assert os.wait4(p, 0)[1] == 0; return (time.perf_counter_ns() - s) / 1e6
cases = {(a, s): [os.path.abspath(p), *args] for a, args in (("--version", ["--version"]), ("ar", ["ar", "--version"]), ("cc", ["cc", "-dumpmachine"])) for s, p in sides.items()}
keys, got = list(cases), {k: [] for k in cases}
for c in cases.values(): run(c)
for i in range(1600):
    j = i % len(keys)
    for k in keys[j:] + keys[:j]: got[k].append(run(cases[k]))
for a, s in keys:
    m, b = st.median(got[a, s]), st.median(got[a, base])
    print(f"TIME {platform.machine()} {label}: {a:10}{s:8}{m:.3f} ms {100*(m/b-1):+.1f}%")
