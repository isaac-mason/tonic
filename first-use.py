import gzip, json, os, resource, shutil, subprocess, sys, tempfile, time
from pathlib import Path
tools=dict(zip(('tonic','zig'),map(lambda x:str(Path(x).resolve()),sys.argv[1:])))
linux=sys.platform.startswith('linux')
cpus=os.sched_getaffinity(0) if linux else range(os.cpu_count())
print('cpus',list(cpus))
out=Path('results').resolve()
targets=['x86_64-linux-musl','x86_64-linux-gnu','x86_64-windows-gnu','aarch64-macos']
src={'cc':'#include <stdio.h>\nint main(void){puts("hello");}\n','c++':'#include <iostream>\nint main(){std::cout << "hello\\n";}\n'}
failed=[]
def test(tool,target,lang,n,rep):
    tag=f'{tool}-{target}-{lang}-{n}-{rep}'
    with tempfile.TemporaryDirectory() as tmp:
        p=Path(tmp)
        source='hello.c' if lang=='cc' else 'hello.cpp'
        (p/source).write_text(src[lang])
        env=dict(os.environ,TONIC_GLOBAL_CACHE_DIR=tmp+'/tc',TONIC_CACHE_TRACE='1',ZIG_GLOBAL_CACHE_DIR=tmp+'/zg',ZIG_LOCAL_CACHE_DIR=tmp+'/zl')
        cmd=[tools[tool],lang,'-target',target,'-O2',source,'-o','hello.exe']
        if linux:
            os.sched_setaffinity(0,cpus if n=='all' else {min(cpus)})
        if rep==0:
            if tool=='zig':env['ZIG_VERBOSE_CC']='1'
            if linux:cmd=['strace','-f','-ttt','-T','-s','4096','-e','trace=execve,flock,fcntl,wait4','-o',tmp+'/calls']+cmd
        for state in ['cold','warm']:
            exe=p/'hello.exe'
            if exe.exists():exe.unlink()
            before=resource.getrusage(resource.RUSAGE_CHILDREN)
            start=time.monotonic()
            r=subprocess.run(cmd,cwd=tmp,env=env,stdout=subprocess.PIPE,stderr=subprocess.STDOUT)
            wall=time.monotonic()-start
            after=resource.getrusage(resource.RUSAGE_CHILDREN)
            text=r.stdout.decode(errors='replace')
            trace=[]
            for line in text.splitlines():
                parts=line.split()
                if len(parts)==4 and parts[1] in ('hit','build'):
                    trace.append([parts[1],float(parts[3]),[str(f.relative_to(parts[2])) for f in Path(parts[2]).rglob('*') if f.is_file()]])
            row=dict(tool=tool,target=target,lang=lang,cpus=n,rep=rep,state=state,wall=wall,user=after.ru_utime-before.ru_utime,sys=after.ru_stime-before.ru_stime,status=r.returncode,trace=trace)
            with (out/'data.jsonl').open('a') as f:print(json.dumps(row),file=f)
            print(tag,state,round(wall,3),round(row['user']+row['sys'],3),r.returncode)
            if rep==0 or r.returncode or rep==1:
                with gzip.open(out/(tag+'-'+state+'.txt.gz'),'wb') as f:f.write(r.stdout)
            if rep==0 and linux:
                with gzip.open(out/(tag+'-'+state+'.calls.gz'),'wb',compresslevel=1) as f:
                    with (p/'calls').open('rb') as g:shutil.copyfileobj(g,f)
            if r.returncode or not exe.exists():
                print(text[-1600:])
                failed.append(tag)
                return
for rep in range(6):
    for n in (['all','one'] if linux else ['all']):
        for target in targets:
            for lang in src:
                for tool in list(tools)[::1 if rep%2==0 else -1]:
                    test(tool,target,lang,n,rep)
if failed:sys.exit(str(failed))
