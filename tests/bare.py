import hashlib, json, os, statistics, subprocess, sys, time
from pathlib import Path

tools=[Path("pair",name+".exe").resolve() for name in ("before","after")]
target=os.environ["HOST"]+"-gnu"
pair=[[tool,"cc","-target",target] for tool in tools]
def run(command):
    start=time.perf_counter_ns()
    r=subprocess.run(command,capture_output=True)
    if r.returncode:
        print(r.stderr.decode(errors="replace")[:1200])
        raise SystemExit(r.returncode)
    return r.stdout, (time.perf_counter_ns()-start)/1e6

def compare(name,pair,flags,output=False,repeat=31):
    times=[[],[]]
    results=set()
    for i in range(repeat+1):
        for j in ([0,1] if i%2 else [1,0]):
            obj=Path("check.o")
            obj.unlink(missing_ok=True)
            stdout,elapsed=run(pair[j]+flags+(['-o',obj] if output else []))
            data=obj.read_bytes() if output else stdout
            digest=hashlib.sha256(data).hexdigest()
            results.add(digest)
            if i: times[j].append(elapsed)
            elif not output: print(stdout.decode())
    print(name,[round(statistics.median(x),3) for x in times],results,flush=True)
    Path("results/"+name+".json").write_text(json.dumps(dict(ms=times,sha256=sorted(results))))
    assert len(results)==1,name

compare("version",[[tool] for tool in tools],['--version'])
compare("zstd",pair,['-O2','-c','zstd-1.5.2/lib/common/entropy_common.c'],True)
compare("hello",pair,['-O2','tests/programs/hello.c'],True,3)
compare("debug",pair,['-O2','-g','-c','tests/programs/hello.c'],True,3)
