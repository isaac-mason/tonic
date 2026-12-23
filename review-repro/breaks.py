"""python3 breaks.py <cache-test>: tries to break the prune rule. Prints one line per question; never fails."""
import os, shutil, subprocess, sys, tempfile, time

TEST = os.path.abspath(sys.argv[1])
DAY = 86400
os.umask(0)


def run(root, *args, user=None):
    command = [TEST, "get", "--root", root, *args]
    if user:
        command = ["sudo", "-n", "-u", user, *command]
    done = subprocess.run(command, capture_output=True, text=True, timeout=60)
    path = next((line[5:] for line in done.stdout.splitlines() if line.startswith("path ")), None)
    return done.returncode, path, done.stderr.strip()


def old(root, days=40, stamp=8):
    for folder in ("h", "o"):
        for name in os.listdir(os.path.join(root, folder)):
            moment = time.time() - days * DAY
            subprocess.run(["sudo", "-n", "touch", "-d", "@%d" % moment, os.path.join(root, folder, name)], check=True)
    moment = time.time() - stamp * DAY
    subprocess.run(["sudo", "-n", "touch", "-d", "@%d" % moment, os.path.join(root, "prune.timestamp")], check=True)


def piece(name, *more):
    return ("--bytes", name, "--write", "out=" + name, "--output", "out", *more)


def fresh():
    work = tempfile.mkdtemp(dir="/tmp")
    os.chmod(work, 0o777)
    return os.path.join(work, "cache")


def count(root, folder):
    return len([name for name in os.listdir(os.path.join(root, folder)) if name != "timestamp"])


def say(question, answer):
    print("%-95s %s" % (question, answer), flush=True)


root = fresh()
run(root, *piece("a"))
old(root)
code, path, _ = run(root, *piece("a"))
old_stamp = time.time() - 8 * DAY
os.utime(os.path.join(root, "prune.timestamp"), (old_stamp, old_stamp))
run(root, *piece("b"))
say("control: a piece used a moment ago by the same user survives a prune", os.path.exists(path))

root = fresh()
run(root, *piece("a"))
old(root)
for folder in ("h", "o"):
    subprocess.run(["chmod", "-R", "a+rwX", os.path.join(root, folder)], check=True)
code, path, err = run(root, *piece("a"), user="nobody")
say("shared cache, everything writable: another user's hit works", (code, err))
age = min((time.time() - os.stat(os.path.join(root, folder, name)).st_mtime) / DAY
          for folder in ("h", "o") for name in os.listdir(os.path.join(root, folder)) if len(name) == 32)
say("  days since the last use that the cache has recorded", round(age, 1))
os.utime(os.path.join(root, "prune.timestamp"), (old_stamp, old_stamp))
run(root, *piece("b"))
say("  the output survives the owner's prune right after that hit", os.path.exists(path))

root = fresh()
run(root, *piece("a"))
old(root)
subprocess.run(["chmod", "-R", "go-w", root], check=True)
code, path, err = run(root, *piece("a"), user="nobody")
say("cache another user may only read: the hit works", (code, err))
os.utime(os.path.join(root, "prune.timestamp"), (old_stamp, old_stamp))
run(root, *piece("b"))
say("  the output survives the owner's prune right after that hit", os.path.exists(path))

root = fresh()
source = os.path.join(os.path.dirname(root), "source.c")
for text in ("one", "two", "three"):
    open(source, "w").write(text)
    run(root, "--file", source, "--write", "out=x", "--output", "out")
os.chmod(source, 0o666)
code, path, err = run(root, *piece("root"), user="root")
subprocess.run(["sudo", "-n", "chmod", "600"] + [os.path.join(root, "h", n) for n in os.listdir(os.path.join(root, "h"))
               if os.stat(os.path.join(root, "h", n)).st_uid == 0], check=True)
before = count(root, "o")
for week in range(3):
    old(root, 400)
    run(root, *piece("b"))
say("one manifest of root's, mode 600: outputs before, after three weekly prunes of 400-day-old entries", (before, count(root, "o")))
subprocess.run(["sudo", "-n", "rm", "-rf"] + [os.path.join(root, "h", n) for n in os.listdir(os.path.join(root, "h"))
               if os.stat(os.path.join(root, "h", n)).st_uid == 0], check=True)
old(root, 400)
run(root, *piece("b"))
say("  after removing that manifest and one more prune", count(root, "o"))

root = fresh()
for text in ("one", "two", "three"):
    open(source, "w").write(text)
    run(root, "--file", source, "--write", "out=x", "--output", "out")
run(root, *piece("held"))
old(root, 400)
holder = subprocess.Popen([TEST, "get", "--root", root, *piece("held", "--hold-ms", "3000")], stdout=subprocess.PIPE)
time.sleep(1)
before = count(root, "o")
os.utime(os.path.join(root, "prune.timestamp"), (old_stamp, old_stamp))
run(root, *piece("b"))
holder.wait()
say("one manifest held during the prune: outputs before and after (b is new)", (before, count(root, "o")))
say("  days until the next prune may run", round(7 - (time.time() - os.stat(os.path.join(root, "prune.timestamp")).st_mtime) / DAY, 1))

root = fresh()
run(root, *piece("a"))
old(root)
future = time.time() + 3650 * DAY
os.utime(os.path.join(root, "prune.timestamp"), (future, future))
run(root, *piece("b"))
say("pruning time ten years ahead: the 40-day-old entry is pruned", count(root, "o") == 1)

root = fresh()
stop = time.time() + 40
rounds = lost = failed = 0
while time.time() < stop:
    shutil.rmtree(root, ignore_errors=True)
    for name in "abcdef":
        run(root, *piece(name))
    old(root)
    links = [subprocess.Popen([TEST, "get", "--root", root, *piece(name)], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
             for name in "abcdefabcdef"]
    for link in links:
        out, err = link.communicate()
        path = next((line[5:] for line in out.splitlines() if line.startswith("path ")), "")
        failed += link.returncode != 0
        lost += link.returncode == 0 and not os.path.exists(path)
    rounds += 1
say("twelve users at once on a cache nobody used for 40 days: rounds, failed, outputs lost", (rounds, failed, lost))
