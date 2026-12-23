import os, platform, statistics as st, subprocess, sys, time
new, old = sys.argv[1:3]
trees = {"new": new, "old": old, "new-copy": "cp/new/tonic", "old-copy": "cp/old/tonic"}
argsets = {"--version": ["--version"], "usage": [], "ar": ["ar", "--version"], "target": ["cc", "-target", "aarch64-linux-gnu.2.31", "-dumpmachine"]}
null = os.open(os.devnull, os.O_RDWR)
def run(c):
    s = time.perf_counter_ns()
    p = os.posix_spawn(c[0], c, os.environ, file_actions=[(os.POSIX_SPAWN_DUP2, null, 1), (os.POSIX_SPAWN_DUP2, null, 2)])
    _, _, u = os.wait4(p, 0)
    return (time.perf_counter_ns() - s) / 1e6, u.ru_minflt, u.ru_majflt
cases = {(a, t): [os.path.abspath(trees[t]), *argsets[a]] for a in argsets for t in trees}
for c in cases.values(): run(c)
keys, got = list(cases), {k: [] for k in cases}
for i in range(1600):
    j = i % len(keys)
    for k in keys[j:] + keys[:j]: got[k].append(run(cases[k]))
for a in argsets:
    base = st.median(x[0] for x in got[a, "old"])
    for t in trees:
        m = st.median(x[0] for x in got[a, t])
        print("TIME", platform.machine(), f"{a:10} {t:9} {m:.3f} ms {100*(m/base-1):+.1f}%  faults {st.median(x[1] for x in got[a, t]):.0f}")
