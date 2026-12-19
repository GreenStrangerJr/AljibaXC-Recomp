# AljibaXC region analysis (docs/REGION_SUPPORT.md). Maps the host's BOOT.BIN code addresses to another release (exact function match, else instruction alignment).
# Usage: python3 -I map_fuzzy.py ANALYSIS_DIR us_disc   (needs ~/hooks.txt and ~/host_offs.txt)
import sys,os,bisect,difflib,collections,re
sys.path.insert(0,os.path.expanduser('~/scripts'))
from region_map import load,fmap,masked_words
an,other=sys.argv[1],sys.argv[2]
E=load(f'{an}/eu_disc/files/PSP_GAME/SYSDIR/BOOT.BIN'); U=load(f'{an}/{other}/files/PSP_GAME/SYSDIR/BOOT.BIN')
La,Lb,m=fmap(E,U); starts=[s for s,n,h in La]; ends={s:n for s,n,h in La}
ub={s:n for s,n,h in Lb}
hooks=[int(x,16)-0x08804000 for x in open(os.path.expanduser('~/hooks.txt')).read().split(',')]
extra=[int(x,16) for x in open(os.path.expanduser('~/host_offs.txt')).read().split()]
pts=sorted(set(h for h in hooks+extra if h<0x22E640))
def window(s):
    i=starts.index(s); j=i
    while j>0 and starts[j] not in m: j-=1
    k=i
    while k<len(starts)-1 and starts[k] not in m: k+=1
    eu_lo=ends[starts[j]] if starts[j] in m else 0
    us_lo=m[starts[j]]+(ends[starts[j]]-starts[j]) if starts[j] in m else 0
    eu_hi=starts[k]; us_hi=m[starts[k]] if starts[k] in m else 0x22D7EC
    return eu_lo,eu_hi,us_lo,us_hi
cache={}; out=[]; stat=collections.Counter()
for p in pts:
    s=starts[bisect.bisect_right(starts,p)-1]
    if s in m: out.append((p,'exact',m[s]+p-s,ends[s]-s)); stat['exact']+=1; continue
    w=window(s)
    if w not in cache:
        a=masked_words(E,w[0],w[1]); b=masked_words(U,w[2],w[3])
        sm=difflib.SequenceMatcher(None,a,b,autojunk=False)
        cache[w]=(sm.get_matching_blocks(),sm.ratio(),len(a),len(b))
    blocks,ratio,la,lb=cache[w]; i=(p-w[0])//4; new=None
    for bi,bj,sz in blocks:
        if bi<=i<bi+sz: new=w[2]+4*(bj+i-bi); break
    out.append((p,'fuzzy r=%.2f eu=%dw us=%dw'%(ratio,la,lb),new,0)); stat['fuzzy-mapped' if new is not None else 'unmapped']+=1
for p,k,new,sz in out: print('%06X -> %s  %s'%(p,'%06X'%new if new is not None else '------',k))
print(stat)
