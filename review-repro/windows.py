"""python windows.py <folder with the unpacked package>: debug paths, UNC and long paths"""
import os, shutil, subprocess, sys, tempfile
package = os.path.abspath(sys.argv[1]); root = "D:\\rv"; os.makedirs(root, exist_ok=True)
env = dict(os.environ, TONIC_GLOBAL_CACHE_DIR=root + "\\cache")
def run(name, args, cwd=root, show=6, **kw):
    try: r = subprocess.run(args, cwd=cwd, env=dict(env, **kw), stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=900)
    except Exception as e: print("==", name, "\n   ", type(e).__name__, e, flush=True); return None
    out = r.stdout.decode("utf-8", "replace").splitlines(); print("==", name, "-> exit", r.returncode); [print("   ", l[:260]) for l in out[-show:]]; sys.stdout.flush(); return out
T = package + "\\tonic.exe"
def write(p, s): os.makedirs(os.path.dirname(p), exist_ok=True); open(p, "w", newline="").write(s)
def names(title, source, cwd):
    out = run(title, [T, "cc", "-target", "x86_64-linux-musl", "-g", "-S", "-emit-llvm", source, "-o", "-"], cwd, 0)
    [print("   ", l[:200]) for l in out or [] if "DIFile" in l]
write(root + "\\p\\build_tools\\x.c", "int g(void){return 1;}\n"); write(root + "\\p\\build\\y.c", "int g(void){return 1;}\n")
names("sibling folder that starts with the working directory's name", root + "\\p\\build_tools\\x.c", root + "\\p\\build")
names("drive root as working directory", root + "\\p\\build_tools\\x.c", "D:\\")
names("source named with another case", "d:\\RV\\p\\build\\y.c", root + "\\p\\build")
names("working directory with another case", root + "\\p\\build\\y.c", "d:\\RV\\P\\BUILD")
names("source named with forward slashes", "D:/rv/p/build/y.c", root + "\\p\\build")
write(root + "\\m.c", "int main(void){return 0;}\n")
cc = [T, "cc", "-target", "x86_64-windows-gnu"]
run("plain link", cc + ["m.c", "-o", "m.exe"]); run("plain program", [root + "\\m.exe"])
run("UNC working directory", cc + ["m.c", "-o", "unc.exe"], "\\\\localhost\\D$\\rv")
run("UNC cache", cc + ["m.c", "-o", "unc2.exe"], TONIC_GLOBAL_CACHE_DIR="\\\\localhost\\D$\\rv\\cache")
deep = root + "\\" + "\\".join(["d" * 50] * 6)
os.makedirs("\\\\?\\" + deep, exist_ok=True)
run("cache below a 300-character folder", cc + ["m.c", "-o", "deep.exe"], TONIC_GLOBAL_CACHE_DIR=deep)
shutil.copyfile(root + "\\m.c", "\\\\?\\" + deep + "\\m.c")
run("source and output below a 300-character folder", cc + [deep + "\\m.c", "-o", deep + "\\m.exe"])
run("missing temporary folder", cc + ["m.c", "-o", "tmp.exe"], TMP="D:\\none", TEMP="D:\\none")
