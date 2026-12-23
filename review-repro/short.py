import ctypes, os, pathlib, subprocess, sys, tempfile
tonic = os.path.abspath(sys.argv[1])
root = pathlib.Path(tempfile.mkdtemp(dir="C:\\"))
long = root / "a long folder name"
long.mkdir()
(root / "a long folder name too").mkdir()
buffer = ctypes.create_unicode_buffer(600)
ctypes.windll.kernel32.GetShortPathNameW(str(long), buffer, 600)
short = buffer.value
print("short name", short)
assert "~" in short
(long / "tool.c").write_text("int tool;\n")
(long / "data.s").write_text(".long 0\n")
bad = 0
for cwd in (str(long), short):
    for source in (long, pathlib.Path(short)):
        for name in ("tool.c", "data.s"):
            out = root / "out.o"
            subprocess.run([tonic, "cc", "-target", "x86_64-linux-musl", "-g", "-c", str(source / name), "-o", str(out)], cwd=cwd, check=True)
            data = out.read_bytes().lower().replace(b"\\", b"/")
            named = any(str(folder).replace("\\", "/").lower().encode() in data for folder in (long, short))
            print("cwd", cwd, "source", source / name, "names the folder" if named else "ok")
            bad += named
sys.exit(bad != 0)
