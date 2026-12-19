# AljibaXC region analysis (docs/REGION_SUPPORT.md). Lists the host's BOOT.BIN addresses and whether their function matches in the US release.
# Usage: python3 -I map_host.py ANALYSIS_DIR REPO_DIR   (needs ~/host_offs.txt; see docs/REGION_SUPPORT.md)
import sys,re,os,struct,bisect,collections
sys.path.insert(0,os.path.expanduser('~/scripts'))
from region_map import load,fmap,funcs
an,repo=sys.argv[1],sys.argv[2]
KB=0x08804000
E=load(f'{an}/eu_disc/files/PSP_GAME/SYSDIR/BOOT.BIN'); U=load(f'{an}/us_disc/files/PSP_GAME/SYSDIR/BOOT.BIN')
La,Lb,m=fmap(E,U)
starts=[s for s,n,h in La]
# data alignment: compare masked data words EU a vs US a+d
def dw(X,a):
    if X['rel'].get(a)==2: return None
    return X['img'][a:a+4]
d0,dsz=E['secs']['.data']; u0,usz=U['secs']['.data']
shift=u0-d0; segs=[]; a=d0; cur=shift; run=0; bad=0
# walk, recording where alignment with cur shift breaks; try to resync with nearby shifts
res=[]
while a<d0+dsz:
    x=dw(E,a); y=dw(U,a+cur) if a+cur<u0+usz else b'?'
    if x is None or y is None or x==y: a+=4; continue
    # mismatch: look ahead 64 words; if most match keep shift
    ok=sum(1 for k in range(1,64) if dw(E,a+4*k)==dw(U,a+4*k+cur)); 
    if ok>40: a+=4; continue
    best=None
    for dd in range(-0x400,0x404,4):
        s=sum(1 for k in range(0,64) if dw(E,a+4*k)==dw(U,a+4*k+cur+dd))
        if best is None or s>best[0]: best=(s,dd)
    res.append((a,cur,best)); 
    if best[0]>40: cur+=best[1]
    a+=4*64
print('data: start shift',hex(shift),'resyncs',len(res)); 
for r in res[:30]: print('  at EU %06X shift %s -> best %s'%(r[0],hex(r[1]),(r[2][0],hex(r[2][1]))))
# collect host addresses
offs=collections.defaultdict(set)
for root,_,fs in os.walk(f'{repo}/recomp'):
    if 'third_party' in root: continue
    for f in fs:
        if not f.endswith(('.cpp','.hpp','.inc','.sh','.ps1')): continue
        t=open(os.path.join(root,f),errors='replace').read()
        for mm in re.finditer(r'(?:kBase \+ |A\()0x([0-9A-Fa-f]+)',t): offs[int(mm.group(1),16)].add(f)
        for mm in re.finditer(r'0x(08[89ABC][0-9A-Fa-f]{5})',t):
            v=int(mm.group(1),16)-KB
            if 0<=v<0x4D9F00: offs[v].add(f)
t0,tsz=E['secs']['.text']
cnt=collections.Counter(); rows=[]
for o in sorted(offs):
    if o<t0+tsz+0x6A0:
        i=bisect.bisect_right(starts,o)-1; s=starts[i]
        if s in m: k='code: function matched'; new=m[s]+(o-s)
        else: k='code: function changed/ambiguous'; new=None
    elif o<d0+dsz: k='data'; new=None
    else: k='bss/other'; new=None
    cnt[k]+=1; rows.append((o,k,new,sorted(offs[o])))
print(cnt)
for o,k,new,f in rows:
    if 'changed' in k or 'data' in k or 'bss' in k: print('  %06X %-34s %s'%(o,k,','.join(f)))
