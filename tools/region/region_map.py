# AljibaXC region analysis (docs/REGION_SUPPORT.md). Matches BOOT.BIN functions between releases (relocated fields and $gp offsets masked).
# Usage: python3 -I region_map.py ANALYSIS_DIR x   (ANALYSIS_DIR holds eu_disc/, us_disc/, kr_disc/ from iso_scan.py)
import struct,sys,re,os,hashlib,collections,json
def load(p):
    b=open(p,'rb').read()
    shoff,=struct.unpack_from('<I',b,0x20); shentsize,shnum,shstrndx=struct.unpack_from('<HHH',b,0x2e)
    S=[]
    for i in range(shnum):
        S.append(struct.unpack_from('<10I',b,shoff+i*shentsize))
    stro=S[shstrndx][4]
    def nm(s): o=stro+s[0]; return b[o:b.index(b'\0',o)].decode()
    secs={nm(s):s for s in S}
    phoff,=struct.unpack_from('<I',b,0x1c)
    ph=struct.unpack_from('<8I',b,phoff)
    img=bytearray(ph[5]); img[:ph[4]]=b[ph[1]:ph[1]+ph[4]]
    rel={}
    for n,s in secs.items():
        if s[1]==0x700000A0:
            for k in range(s[5]//8):
                off,info=struct.unpack_from('<II',b,s[4]+8*k)
                rel[off]=info&0xFF
    ent=struct.unpack_from('<I',b,0x18)[0]
    return dict(img=img,secs={n:(s[3],s[5]) for n,s in secs.items()},rel=rel,entry=ent)
def masked_words(E,start,end):
    img,rel=E['img'],E['rel']; out=[]
    for a in range(start,end,4):
        w=struct.unpack_from('<I',img,a)[0]; t=rel.get(a)
        if t==4: w&=0xFC000000
        elif t in(5,6): w&=0xFFFF0000
        elif t==2: w=0
        else:
            op=w>>26; rs=(w>>21)&31
            if rs==28 and op in (0x09,0x20,0x21,0x23,0x24,0x25,0x28,0x29,0x2b,0x31,0x35,0x39,0x3d,0x32,0x36,0x3a,0x3e): w&=0xFFFF0000
        out.append(w)
    return out
def funcs(E):
    t0,tsz=E['secs']['.text']; img,rel=E['img'],E['rel']
    st={E['entry']}
    for a,t in rel.items():
        if t==4 and t0<=a<t0+tsz:
            w=struct.unpack_from('<I',img,a)[0]; st.add((w&0x3FFFFFF)<<2)
        if t==2 and t0<=a<t0+tsz+0x2000000: pass
    # data pointers into text (R_MIPS_32 in data) = function pointers/jump tables; include only aligned
    d0,dsz=E['secs']['.data']
    for a,t in rel.items():
        if t==2 and d0<=a<d0+dsz:
            v=struct.unpack_from('<I',img,a)[0]
            if t0<=v<t0+tsz: st.add(v)
    st=sorted(x for x in st if t0<=x<t0+tsz)
    return st,t0+tsz
def fmap(A,B):
    sa,ea=funcs(A); sb,eb=funcs(B)
    def table(E,st,e):
        H={}; L=[]
        for i,s in enumerate(st):
            n=(st[i+1] if i+1<len(st) else e)
            h=hashlib.sha1(struct.pack('<%dI'%((n-s)//4),*masked_words(E,s,n))).hexdigest()
            L.append((s,n,h)); H.setdefault(h,[]).append(s)
        return L,H
    La,Ha=table(A,sa,ea); Lb,Hb=table(B,sb,eb)
    m={}
    for s,n,h in La:
        if len(Ha[h])==1 and len(Hb.get(h,[]))==1: m[s]=Hb[h][0]
    return La,Lb,m
if __name__=='__main__':
    base=sys.argv[1]; src=sys.argv[2]
    E=load(f'{base}/eu_disc/files/PSP_GAME/SYSDIR/BOOT.BIN')
    for other in ('us_disc','kr_disc'):
        O=load(f'{base}/{other}/files/PSP_GAME/SYSDIR/BOOT.BIN')
        La,Lb,m=fmap(E,O)
        bytes_m=sum(n-s for s,n,h in La if s in m); tot=sum(n-s for s,n,h in La)
        print(f'EU->{other}: EU funcs {len(La)}, {other} funcs {len(Lb)}, unique exact matches {len(m)} ({100*len(m)/len(La):.1f}%), code bytes matched {100*bytes_m/tot:.1f}%')
        # deltas histogram
        d=collections.Counter(v-k for k,v in m.items())
        print('  most common shifts:', [(hex(k),c) for k,c in d.most_common(6)])
        json.dump({hex(k):hex(v) for k,v in m.items()}, open(f'{base}/map_eu_to_{other}.json','w'))
    U=load(f'{base}/us_disc/files/PSP_GAME/SYSDIR/BOOT.BIN'); K=load(f'{base}/kr_disc/files/PSP_GAME/SYSDIR/BOOT.BIN')
    diff=[a for a in range(0,len(U['img']),4) if U['img'][a:a+4]!=K['img'][a:a+4]]
    print('US vs KR BOOT.BIN loaded image: differing words', len(diff), 'first', [hex(x) for x in diff[:12]])
