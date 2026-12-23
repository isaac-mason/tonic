import os, signal, subprocess, sys, time
from pathlib import Path
name, seconds, *cmd = sys.argv[1:]
start = time.monotonic()
print(f"BEGIN {name} limit={seconds}s", flush=True)
p = subprocess.Popen(cmd, start_new_session=True)
try:
    code = p.wait(timeout=int(seconds))
except subprocess.TimeoutExpired:
    print(f"TIMEOUT {name} pid={p.pid}", flush=True)
    Path(os.environ["RUNNER_TEMP"], "timed-out").touch()
    subprocess.run(["pstree", "-ap", str(p.pid)])
    subprocess.run(["ps", "-s",str(p.pid), "-o","pid,ppid,pgid,stat,etime,wchan:28,args","--forest"])
    pids = subprocess.check_output(["ps","-s",str(p.pid),"-o","pid="],text=True).split()
    def stack(pid):
        subprocess.run(["timeout","-k","1","10","sudo","-n","gdb","-nx","-batch","-ex","set debuginfod enabled off","-ex","thread apply all bt","-p",pid])
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(8) as pool:
        list(pool.map(stack, pids))
    try:
        os.killpg(p.pid,signal.SIGKILL)
    except ProcessLookupError:
        pass
    p.wait()
    code = 124
print(f"END {name} exit={code} elapsed={int(time.monotonic()-start)}s",flush=True)
sys.exit(code)
