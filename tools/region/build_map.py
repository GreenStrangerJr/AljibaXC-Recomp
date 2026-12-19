# AljibaXC region analysis (docs/REGION_SUPPORT.md): the European -> other BOOT.BIN address map
# (map_<release>.json) and the host addresses it covers (host_addrs.txt: "<hex address> <files>").
# Usage: python3 -I build_map.py ANALYSIS_DIR us_disc
# Builds the EU->other BOOT.BIN address map as ranges (eu_lo, eu_hi, delta) and checks the host's addresses.
import sys,struct,bisect,difflib,collections
sys.path.insert(0,__import__('os').path.dirname(__import__('os').path.abspath(__file__)))
from region_map import load,fmap,masked_words
KB=0x08804000
an,other=sys.argv[1],sys.argv[2]
E=load(f'{an}/eu_disc/files/PSP_GAME/SYSDIR/BOOT.BIN'); U=load(f'{an}/{other}/files/PSP_GAME/SYSDIR/BOOT.BIN')
La,Lb,m=fmap(E,U); starts=[s for s,n,h in La]; ends={s:n for s,n,h in La}
t0,tsz=E['secs']['.text']; ut0,utsz=U['secs']['.text']
code=[]  # (lo,hi,delta,kind)
for s,n,h in La:
    if s in m: code.append((s,n,m[s]-s,'exact'))
# fuzzy: windows between matched functions
i=0
while i<len(La):
    if La[i][0] in m: i+=1; continue
    j=i
    while j<len(La) and La[j][0] not in m: j+=1
    eu_lo=La[i][0]; eu_hi=La[j][0] if j<len(La) else t0+tsz
    us_lo=(m[La[i-1][0]]+(La[i-1][1]-La[i-1][0])) if i>0 else ut0
    us_hi=m[La[j][0]] if j<len(La) else ut0+utsz
    a=masked_words(E,eu_lo,eu_hi); b=masked_words(U,us_lo,us_hi)
    sm=difflib.SequenceMatcher(None,a,b,autojunk=False)
    for bi,bj,sz in sm.get_matching_blocks():
        if sz>=2: code.append((eu_lo+4*bi,eu_lo+4*(bi+sz),(us_lo+4*bj)-(eu_lo+4*bi),'aligned'))
    i=j
# stubs section .sceStub.text: same size; map by NID order? compare section start delta
s0,ssz=E['secs']['.sceStub.text']; us0,ussz=U['secs']['.sceStub.text']
# data/bss anchors from HI/LO refs in exactly matched functions
def refs(X,s,n):
    # a LO16 pairs with the latest HI16 (lui) that loaded its base register
    out=[]; his={}
    for a in range(s,n,4):
        t=X['rel'].get(a); w=struct.unpack_from('<I',X['img'],a)[0]
        if t==5: his[(w>>16)&31]=(w&0xFFFF)<<16
        elif t==6:
            base=(w>>21)&31
            if base in his:
                lo=w&0xFFFF; lo-=0x10000 if lo&0x8000 else 0; out.append(((his[base]+lo)&0xFFFFFFFF,a-s))
    return out
anch=collections.defaultdict(collections.Counter)
for s,us in m.items():
    a=refs(E,s,ends[s]); b=refs(U,us,us+ends[s]-s)
    if len(a)!=len(b): continue
    for (x,ox),(y,oy) in zip(a,b):
        if ox==oy and x>=t0+tsz: anch[x][y-x]+=1
keys=sorted(anch)
dl=[(k,anch[k].most_common(1)[0][0]) for k in keys]
# collapse into ranges: an anchor range extends to the next anchor whose delta differs
data=[]; cur=None
for k,d in dl:
    if cur and cur[2]==d: cur[1]=k+4
    else:
        if cur: data.append(tuple(cur))
        cur=[k,k+4,d]
data.append(tuple(cur))
print('code ranges %d (exact %d), data delta runs %d'%(len(code),sum(1 for c in code if c[3]=='exact'),len(data)))
def find_code(a):
    for lo,hi,d,k in code:
        if lo<=a<hi: return d,k
    return None
def find_data(a):
    # the run containing a, or between two runs with the same delta
    i=bisect.bisect_right([r[0] for r in data],a)-1
    if i<0: return None
    lo,hi,d=data[i]
    if a<hi: return d,'anchored run'
    nxt=data[i+1] if i+1<len(data) else None
    if nxt and nxt[2]==d: return d,'between runs, same delta'
    return d,'after last anchor of its run (next run: %s at %X)'%(hex(nxt[2]) if nxt else '-', nxt[0] if nxt else 0)
rep=[]
for line in open(__import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)),'host_addrs.txt')):
    a=int(line.split()[0],16); src=line.split()[1]; o=a-KB
    if o<t0+tsz+0x6A0: r=find_code(o); kind='code'
    else: r=find_data(o); kind='data'
    if r is None: rep.append((a,src,kind,None,'NOT MAPPED'))
    else: rep.append((a,src,kind,KB+o+r[0],r[1]))
for a,src,kind,new,how in rep: print('%08X -> %s  %-5s %-28s %s'%(a,'%08X'%new if new else '--------',kind,how[:60],src))
import json; json.dump({'code':code,'data':data},open(__import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)),'map_%s.json')%other,'w'))
