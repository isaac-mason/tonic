import os, signal, subprocess, sys

seconds = int(sys.argv[1])
options = {} if os.name == "nt" else {"start_new_session": True}
process = subprocess.Popen(sys.argv[2:], **options)
try:
    sys.exit(process.wait(timeout=seconds) & 0xFF)
except subprocess.TimeoutExpired:
    print(f"limit: stopped after {seconds} seconds", flush=True)
    if os.name == "nt":
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(process.pid)], stdout=subprocess.DEVNULL)
    else:
        os.killpg(process.pid, signal.SIGKILL)
    process.wait()
    sys.exit(124)
