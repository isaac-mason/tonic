"""python3 prune-race.py <tonic> <seconds>
Six links at once on a cache nobody used for 40 days. One prunes; another fails with "could not open ... .lib"."""
import random, re, os, shutil, subprocess, sys, tempfile, time
tonic, secs = os.path.abspath(sys.argv[1]), float(sys.argv[2])
work = tempfile.mkdtemp(); os.chdir(work)
seed, cache = os.path.join(work, "seed"), os.path.join(work, "c")
env = dict(os.environ, TONIC_GLOBAL_CACHE_DIR=seed, TONIC_CACHE_TRACE="1")
open("w.c", "w").write("int mainCRTStartup(void){return 0;}\n")
cc = [tonic, "cc", "-target", "x86_64-windows-gnu"]
subprocess.run(cc + ["-c", "w.c", "-o", "w.o"], env=env, check=True)
libs = "ws2_32 user32 kernel32 gdi32 advapi32 shell32 ole32 oleaut32 winmm crypt32 bcrypt dbghelp comctl32 comdlg32 imm32 iphlpapi psapi rpcrt4 setupapi shlwapi".split()
cmds = [["-nostdlib", "w.o"] + ["-l" + l for l in random.Random(k).sample(libs, 14)] for k in range(3)]
for c in cmds: subprocess.run(cc + c + ["-o", "seed.exe"], env=env, check=True, stderr=subprocess.DEVNULL)
old = time.time() - 40 * 86400; random.seed(5); links = failed = 0; end = time.time() + secs; shown = 0
while time.time() < end:
    shutil.rmtree(cache, ignore_errors=True); shutil.copytree(seed, cache)
    for r, d, f in os.walk(cache):
        for x in d + f: os.utime(os.path.join(r, x), (old, old))
    e = dict(env, TONIC_GLOBAL_CACHE_DIR=cache); ps = []
    for i in range(6):
        ps.append(subprocess.Popen(cc + random.choice(cmds) + ["-o", "r%d.exe" % i], env=e, stderr=subprocess.PIPE, text=True)); time.sleep(random.random() * .015)
    log = [p.communicate()[1] for p in ps]
    for p, err in zip(ps, log):
        links += 1
        if p.returncode:
            failed += 1
            if shown < 6:
                shown += 1; m = re.search(r"o[/\\]([0-9a-f]{32})[/\\]", next((l for l in err.splitlines() if "error" in l), "")); k = m[1] if m else "error"
                print("FAILED"); [print("  process", a, l.replace(cache, "")[:220]) for a, q in enumerate(log) for l in q.splitlines() if k in l]
print(links, "links,", failed, "failed", flush=True); shutil.rmtree(work, ignore_errors=True)
