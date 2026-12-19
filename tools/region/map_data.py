# AljibaXC region analysis (docs/REGION_SUPPORT.md). Maps the host's BOOT.BIN data/bss addresses through HI16/LO16 references in matched code.
# Usage: python3 -I map_data.py ANALYSIS_DIR us_disc   (needs ~/host_offs.txt and ~/data_offs.txt)
import sys,os,bisect,struct,collections
sys.path.insert(0,os.path.expanduser('~/scripts'))
from region_map import load,fmap
an,other=sys.argv[1],sys.argv[2]
E=load(f'{an}/eu_disc/files/PSP_GAME/SYSDIR/BOOT.BIN'); U=load(f'{an}/{other}/files/PSP_GAME/SYSDIR/BOOT.BIN')
La,Lb,m=fmap(E,U); ends={s:n for s,n,h in La}
def refs(X,s,n):
    out=[]; hi=None
    for a in range(s,n,4):
        t=X['rel'].get(a); w=struct.unpack_from('<I',X['img'],a)[0]
        if t==5: hi=(w&0xFFFF)<<16
        elif t==6 and hi is not None:
            lo=w&0xFFFF; lo-= 0x10000 if lo&0x8000 else 0; out.append(((hi+lo)&0xFFFFFFFF,a-s))
    return out
pairs=collections.defaultdict(collections.Counter)
for s,us in m.items():
    a=refs(E,s,ends[s]); b=refs(U,us,us+ends[s]-s)
    if len(a)!=len(b): continue
    for (x,ox),(y,oy) in zip(a,b):
        if ox==oy: pairs[x][y]+=1
keys=sorted(pairs)
print('EU data/bss addresses referenced by matched code:',len(keys))
conf=sum(1 for k in keys if len(pairs[k])>1); print('conflicting:',conf)
offs=[int(x,16) for x in open(os.path.expanduser('~/host_offs.txt')).read().split()]
import re
for x in open(os.path.expanduser('~/data_offs.txt')).read().split(): offs.append(int(x,16))
for o in sorted(set(x for x in offs if x>=0x22F000)):
    i=bisect.bisect_right(keys,o)-1; k=keys[i]; y=pairs[k].most_common(1)[0][0]
    exact = (k==o)
    print('%06X -> %06X  %s (nearest ref %06X, +0x%X; shift %s)'%(o,y+(o-k),'exact ref' if exact else 'estimated',k,o-k,hex(y-k)))
