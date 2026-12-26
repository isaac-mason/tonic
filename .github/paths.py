import collections, pathlib, re, sys

CALL = re.compile(r"^\d+ +(?:<\.\.\. )?(\w+)\((.*)$")
AT = re.compile(r'(?:AT_FDCWD|\d+)<([^>]*)>, "((?:[^"\\]|\\.)*)"')
places, ports, calls = collections.defaultdict(set), collections.defaultdict(set), collections.Counter()
for log in sorted(pathlib.Path(sys.argv[1]).glob("*.trace")):
    name, own, pending = log.stem, f"/tmp/own/{log.stem}/", {}
    for line in log.open(errors="replace"):
        pid = line.split(" ", 1)[0]
        if "<unfinished ...>" in line:
            pending[pid] = line.replace("<unfinished ...>", "").rstrip()
            continue
        if "resumed>" in line and pid in pending:
            line = pending.pop(pid) + line.split("resumed>", 1)[1]
        match = CALL.match(line)
        if not match or re.search(r"= -1 E\w+ ", line):
            continue
        call, rest = match.groups()
        calls[name] += 1
        if call == "bind":
            if "AF_NETLINK" not in rest: ports[name].add(rest.strip()[:150])
            continue
        if call == "openat" and not re.search(r"O_WRONLY|O_RDWR|O_CREAT|O_TRUNC", rest):
            continue
        for base, path in AT.findall(rest):
            full = str(pathlib.PurePosixPath(base) / path)
            parts = []
            for part in full.split("/"):
                if part == "..": parts = parts[:-1]
                elif part not in ("", "."): parts.append(part)
            full = "/" + "/".join(parts)
            if (full + "/").startswith(own) or full.startswith(("/dev/", "/proc/")): continue
            places[full].add(name)
print(len(calls), "scripts traced")
empty = [name for name, count in calls.items() if count < 20]
print("scripts with almost no calls:", empty)
cache = {path for path in places if path.startswith("/tmp/shared-cache")}
print(len(cache), "paths in the shared cache, written by", sorted(set().union(*(places[p] for p in cache)) if cache else []))
print("## other paths outside a script's own folder")
for path in sorted(set(places) - cache): print(path, sorted(places[path]))
print("## sockets bound")
for name in ports: print(name, sorted(ports[name]))
