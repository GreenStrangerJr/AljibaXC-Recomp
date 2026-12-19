# AljibaXC region analysis: checks every host address of host_addrs.txt through the map
# (code around it, data words, stub entries). Usage: python3 -I verify_map.py ANALYSIS_DIR us_disc
import sys,json,struct,bisect
sys.path.insert(0,__import__('os').path.dirname(__import__('os').path.abspath(__file__)))
from region_map import load,fmap,masked_words
KB=0x08804000
an,other=sys.argv[1],sys.argv[2]
E=load(f'{an}/eu_disc/files/PSP_GAME/SYSDIR/BOOT.BIN'); U=load(f'{an}/{other}/files/PSP_GAME/SYSDIR/BOOT.BIN')
M=json.load(open(__import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)),'map_%s.json')%other)); code=M['code']; data=M['data']
La,Lb,m=fmap(E,U); ends={s:n for s,n,h in La}
t0,tsz=E['secs']['.text']
# stub mapping from jal pairs in matched functions
stub={}
s0,ssz=E['secs']['.sceStub.text']
for s,us in m.items():
    for o in range(0,ends[s]-s,4):
        w=struct.unpack_from('<I',E['img'],s+o)[0]; w2=struct.unpack_from('<I',U['img'],us+o)[0]
        if w>>26==3 and E['rel'].get(s+o)==4:
            a=(w&0x3FFFFFF)<<2; b=(w2&0x3FFFFFF)<<2
            if s0<=a<s0+ssz: stub.setdefault(a,set()).add(b)
print('stub entries mapped',len(stub),'conflicts',sum(1 for v in stub.values() if len(v)>1))
deltas={b-a for a,v in stub.items() for b in v}; print('stub deltas',[hex(x) for x in deltas])
def tr(o):
    for lo,hi,d,k in code:
        if lo<=o<hi: return o+d
    if s0<=o<s0+ssz and o in stub: return next(iter(stub[o]))
    i=bisect.bisect_right([r[0] for r in data],o)-1
    if i>=0: return o+data[i][2]
    return None
def mw(X,a,n): return masked_words(X,a,a+4*n)
bad=0
for line in open(__import__('os').path.join(__import__('os').path.dirname(__import__('os').path.abspath(__file__)),'host_addrs.txt')):
    a=int(line.split()[0],16); o=a-KB; n=tr(o); src=line.split()[1]
    if n is None: print('%08X unmapped'%a); bad+=1; continue
    if o<t0+tsz:
        ok=mw(E,o-24,13)==mw(U,n-24,13); note='code ±6 words equal' if ok else 'CODE CONTEXT DIFFERS'
    elif o<s0+ssz: ok=True; note='stub (jal pairs)'
    else:
        d0,dsz=E['secs']['.data']
        if o<d0+dsz:
            res=[]
            for k in range(0,16,4):
                w=struct.unpack_from('<I',E['img'],o+k)[0]; w2=struct.unpack_from('<I',U['img'],n+k)[0]
                res.append((tr(w)==w2) if E['rel'].get(o+k)==2 else (w==w2))
            ok=sum(res)>=3; note='data words match %d/4 %r'%(sum(res),bytes(E['img'][o:o+8]))
        else: ok=True; note='bss (code refs)'
    if not ok: bad+=1
    print('%08X -> %08X  %-40s %s'%(a,KB+n,note,src))
print('problems:',bad)
# ranges used with offsets: check anchors inside have a single delta
for name,lo,hi in [('anim',0x3B2AA4,0x3ED5AC),('lists',0x2EF640,0x36F840),('camera',0x2EF180,0x2EF180+0x4A0),('save bytes',0x370100,0x370160),('wp index window',0x370130-20,0x370130+20)]:
    ks=[r for r in data if r[1]>lo and r[0]<hi]
    print(name, 'delta runs touching:',[(hex(r[0]),hex(r[1]),hex(r[2])) for r in ks])
