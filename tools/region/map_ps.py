# AljibaXC region analysis (docs/REGION_SUPPORT.md). Tries to find the PS.ELF functions sotn_options.cpp calls in the US PS.ELF.
# Usage: python3 -I map_ps.py ANALYSIS_DIR
import sys,os,bisect,struct,difflib
sys.path.insert(0,os.path.expanduser('~/scripts'))
from map_exec import load,funcs,table,mask
an=sys.argv[1]
A=load(f'{an}/eu_disc/files/PSP_GAME/USRDIR/res/ps/PS.ELF'); B=load(f'{an}/us_disc/files/PSP_GAME/USRDIR/res/ps/PS.ELF')
ta,tb=0x039d08,0x033a40
sa=funcs(*A,ta); sb=funcs(*B,tb)
La,Ha=table(A[0],A[1],sa,A[0]+ta); Lb,Hb=table(B[0],B[1],sb,B[0]+tb)
m={s:Hb[h][0] for s,n,h in La if len(Ha[h])==1 and len(Hb.get(h,[]))==1}
ends={s:n for s,n,h in La}
for p in (0x08932768,0x08919E6C,0x0891D68C,0x0891B2CC):
    s=sa[bisect.bisect_right(sa,p)-1]
    if s in m: print(hex(p),'exact ->',hex(m[s]+p-s)); continue
    # fuzzy: compare against all US funcs, best ratio
    wa=[mask(struct.unpack_from('<I',A[1],a-A[0])[0]) for a in range(s,ends[s],4)]
    best=None
    for t,n,h in Lb:
        if abs((n-t)-(ends[s]-s))>0x200: continue
        wb=[mask(struct.unpack_from('<I',B[1],a-B[0])[0]) for a in range(t,n,4)]
        r=difflib.SequenceMatcher(None,wa,wb,autojunk=False).ratio()
        if best is None or r>best[0]: best=(r,t)
    print(hex(p),'in EU func',hex(s),'size',hex(ends[s]-s),'best US candidate',hex(best[1]),'ratio %.2f'%best[0])
