"""Diff the pass sequence of the two eye renders inside one traced frame.

usage: trace_eye_diff.py RUN_DIR [SRC,DST]
SRC,DST is a per-eye copy that occurs once per eye render and marks its end
(resource IDs are local to the trace event; 48,49 in xr-stop-trace4).
Passes are matched by shader identity, colour outputs and viewport only.
"""
import re,difflib,os,sys
if len(sys.argv)<2: sys.exit(__doc__)
MARK=tuple(int(x) for x in (sys.argv[2] if len(sys.argv)>2 else '48,49').split(','))
L=open(os.path.join(sys.argv[1],'RaptureVR.log'),errors='replace').read().splitlines()
i0=next(i for i,l in enumerate(L) if 'trace: BEGIN event=2' in l)
P={}; res={}; nobegin=set()
def G(n):
    if n not in P: P[n]=dict(sh='?',vp='?',out=[],inp=[],draws=0,copies=[]); nobegin.add(n)
    return P[n]
for l in L[i0:]:
    m=re.match(r'trace: begin pass=(\d+) shader=(\w+) vp=(\S+)',l)
    if m: P[int(m[1])]=dict(sh=m[2][-6:],vp=m[3],out=[],inp=[],draws=0,copies=[]);continue
    m=re.match(r'trace: resource r(\d+) tex=(\w+) (\d+x\d+) fmt=(\d+)',l)
    if m: res[int(m[1])]=(m[3],m[4]);continue
    m=re.match(r'trace: output pass=(\d+) slot=(\d+) r(-?\d+)',l)
    if m: G(int(m[1]))['out'].append(int(m[3]));continue
    m=re.match(r'trace: input pass=(\d+) slot=(\d+) r(-?\d+)',l)
    if m:
        if int(m[3])>=0: G(int(m[1]))['inp'].append(int(m[3]))
        continue
    m=re.match(r'trace: end pass=(\d+) draws=(\d+)',l)
    if m: G(int(m[1]))['draws']=int(m[2]);continue
    m=re.match(r'trace: copy(?:-region)? pass=(\d+) r(-?\d+) -> r(-?\d+)',l)
    if m: G(int(m[1]))['copies'].append((int(m[2]),int(m[3])))
print('passes',len(P),'resources',len(res),'passes without begin record',sorted(nobegin))
split=[p for p in sorted(P) if MARK in P[p]['copies']]
print('eye-end copy',MARK,'at passes',split)
if len(split)!=2: sys.exit('expected exactly two eye-end copies; choose another SRC,DST')
a=[p for p in sorted(P) if p<=split[0]]; b=[p for p in sorted(P) if split[0]<p<=split[1]]
key=lambda p:(P[p]['sh'],tuple(P[p]['out']),P[p]['vp'])
print('eye1 passes',len(a),'draws',sum(P[p]['draws'] for p in a),'| eye2 passes',len(b),'draws',sum(P[p]['draws'] for p in b))
sm=difflib.SequenceMatcher(None,[key(p) for p in a],[key(p) for p in b],autojunk=False)
for tag,i1,i2,j1,j2 in sm.get_opcodes():
    if tag=='equal':
        d1=sum(P[p]['draws'] for p in a[i1:i2]); d2=sum(P[p]['draws'] for p in b[j1:j2])
        print(f'equal  e1 {a[i1]}-{a[i2-1]} ({d1} draws)  e2 {b[j1]}-{b[j2-1]} ({d2} draws)')
    else:
        print(tag)
        for p in a[i1:i2][:10]: print('   e1',p,P[p]['sh'],'out',P[p]['out'],'in',P[p]['inp'][:6],'draws',P[p]['draws'],P[p]['vp'],P[p]['copies'][:2])
        if i2-i1>10: print('   e1 ... +',i2-i1-10,'passes',sum(P[p]['draws'] for p in a[i1:i2]),'draws total')
        for p in b[j1:j2][:10]: print('   e2',p,P[p]['sh'],'out',P[p]['out'],'in',P[p]['inp'][:6],'draws',P[p]['draws'],P[p]['vp'],P[p]['copies'][:2])
        if j2-j1>10: print('   e2 ... +',j2-j1-10,'passes',sum(P[p]['draws'] for p in b[j1:j2]),'draws total')
