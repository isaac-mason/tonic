import resource,signal,subprocess,sys,os
T=sys.argv[1]
def pre():
    signal.signal(signal.SIGXFSZ,signal.SIG_IGN); resource.setrlimit(resource.RLIMIT_FSIZE,(0,0))
def go(args,out):
    if os.path.exists(out): os.unlink(out)
    r=subprocess.run([T]+args,preexec_fn=pre,capture_output=True,text=True)
    print(" ".join(args),"-> exit",r.returncode,"size",os.path.getsize(out) if os.path.exists(out) else None,r.stderr.strip()[:200])
go(["rc","/fo","s.res","s.rc"],"s.res")
go(["rc","/:output-format","coff","/fo","s.obj","s.rc"],"s.obj")
go(["rc","/p","/fo","s.i","s.rc"],"s.i")
go(["rc","/:depfile","s.d","/:depfile-fmt","json","/fo","s2.res","s.rc"],"s.d")
go(["cc","-target","x86_64-linux-musl","-c","x.c","-o","x.o"],"x.o")
open("m.def","w").write("LIBRARY a.dll\nEXPORTS\nf\n")
go(["dlltool","-m","i386:x86-64","-d","m.def","-l","m.lib"],"m.lib")
