"""python windows2.py <folder with the unpacked package>: tonic below odd folder names, and long cache paths"""
import os, shutil, subprocess, sys
package = os.path.abspath(sys.argv[1]); root = "D:\\rw"; os.makedirs(root, exist_ok=True)
env = dict(os.environ, TONIC_GLOBAL_CACHE_DIR=root + "\\cache")
def run(name, args, cwd=root, show=6, **kw):
    r = subprocess.run(args, cwd=cwd, env=dict(env, **kw), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=900)
    out = r.stdout.decode("utf-8", "replace").splitlines(); print("==", name, "-> exit", r.returncode)
    if r.returncode: [print("   ", l[:700]) for l in out[-show:]]
    sys.stdout.flush(); return r.returncode
def write(p, s): os.makedirs(os.path.dirname(p), exist_ok=True); open(p, "w", newline="").write(s)
write(root + "\\m.c", "int main(void){return 0;}\n"); T = package + "\\tonic.exe"; cc = [T, "cc", "-target", "x86_64-windows-gnu", "m.c", "-o"]
run("plain link", cc + ["m.exe"])
for n in (100, 140, 160, 180, 200, 220, 240, 300):
    c = root + "\\" + "\\".join(["d" * 48] * 8); c = c[:n - 1].rstrip("\\") + "e"
    for turn in (1, 2): run("cache path of %d characters, link %d" % (len(c), turn), cc + ["n.exe"], TONIC_GLOBAL_CACHE_DIR=c)
write(root + "\\p\\CMakeLists.txt", 'cmake_minimum_required(VERSION 3.20)\nproject(p C)\nadd_library(a STATIC a.c)\nenable_language(RC)\nadd_executable(m m.c r.rc)\ntarget_link_libraries(m a)\n')
write(root + "\\p\\a.c", "int a(void){return 0;}\n"); write(root + "\\p\\m.c", "int a(void); int main(void){return a();}\n"); write(root + "\\p\\r.rc", 'STRINGTABLE\nBEGIN\n1 "x"\nEND\n')
for i, folder in enumerate(("plain", "a&b", "100%", "a%b%c", "%PATH%", "it's (x)", "a^b!c")):
    place = root + "\\i\\" + folder; shutil.copytree(package, place); build = root + "\\b%d" % i
    if run("configure, tonic below " + folder, ["cmake", "-G", "Ninja", "-S", root + "\\p", "-B", build, "-DCMAKE_TOOLCHAIN_FILE=" + place.replace("\\", "/") + "/cmake/tonic.cmake"], show=25) == 0:
        run("build", ["cmake", "--build", build], show=12)
    run("tonic itself below " + folder, [place + "\\tonic.exe", "cc", "-target", "x86_64-windows-gnu", "m.c", "-o", "o.exe"])
    shutil.rmtree(place, ignore_errors=True)
