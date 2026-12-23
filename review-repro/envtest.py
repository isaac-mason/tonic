import subprocess,os,sys,hashlib
T,W=sys.argv[1:3]
open(W+"/evil/stdio.h","w").write("#error host stdio.h used\n")
open(W+"/evil/extra.h","w").write("#define X 1\n")
base=dict(os.environ); src=W+"/s/e.c"; open(src,"w").write("#include <stdio.h>\nint main(void){puts(\"hi\");return 0;}\n")
def run(env,target):
    e=dict(base,**env); out=W+"/s/e.out"
    if os.path.exists(out): os.unlink(out)
    r=subprocess.run([T,"cc","-target",target,"-g",src,"-o",out],env=e,capture_output=True,text=True,cwd=W+"/s")
    return r.returncode,hashlib.sha256(open(out,"rb").read()).hexdigest()[:12] if os.path.exists(out) else None,(r.stderr.strip().splitlines() or [""])[0][:150]
V=W+"/evil"
cases=[{k:v} for k,v in dict(ZERO_AR_DATE="0",RC_DEBUG_OPTIONS="1",RC_DEBUG_PREFIX_MAP=W+"/s=zzz",LIB=V,INCLUDE=V,CPATH=V,C_INCLUDE_PATH=V,LIBRARY_PATH=V,GCC_EXEC_PREFIX=V,COMPILER_PATH=V,SDKROOT=V,CCC_OVERRIDE_OPTIONS="+-DZ",CLANG_CONFIG_PATH=V,LLVM_DEFAULT_TARGET_TRIPLE="arm-none-eabi",LLVM_TARGET_TRIPLE_ENV="arm",LD_DYLIB_CPU_SUBTYPES_MUST_MATCH="1",LLVM_OVERRIDE_PRODUCER="x",LDFLAGS="-lnope",CFLAGS="-DX",CL="/DX",_CL_="/DX",LLD_VERSION="x",LINK="/debug",TERM="dumb",HOME="/nonexistent",LANG="tr_TR.UTF-8",LC_ALL="tr_TR.UTF-8",TZ="Asia/Tokyo",COLUMNS="10",OBJECT_MODE="64",SOURCE_DATE_EPOCH="5",MACOSX_DEPLOYMENT_TARGET="11.0",PATH="").items()]
for t in sys.argv[3:]:
    ref=run({},t); print(t,ref)
    for c in cases:
        r=run(c,t)
        if r!=ref: print("  differs",c,r)
