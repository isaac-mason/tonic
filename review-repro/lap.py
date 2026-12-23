import subprocess,sys,time,os
tonic,target=sys.argv[1:3]
for i in range(4):
    env=dict(os.environ,TONIC_CACHE_TRACE="1"); t=time.time()
    r=subprocess.run([tonic,"cc","-target",target,"m.%s.o"%target,"-o","lap.out"],env=env,capture_output=True,text=True)
    hits=[l.split() for l in r.stderr.splitlines() if " hit " in l]; other=[l for l in r.stderr.splitlines() if " hit " not in l]
    print(target,r.returncode,"%.3fs total"%(time.time()-t),len(hits),"hits %.3fs in cache"%sum(float(h[-1]) for h in hits),other[:2])
