# AljibaXC region analysis: PS.ELF (fixed-address ELF) loading and rough function matching.
# Function and data matching for the fixed-address PS.ELF (no relocations): masks jal/j targets,
# lui immediates and the low halves that use a lui-loaded register.
import struct,hashlib,collections,difflib
def load(p):
    b=open(p,'rb').read()
    phoff,=struct.unpack_from('<I',b,0x1c); phn,=struct.unpack_from('<H',b,0x2c)
    segs=[]
    for i in range(phn):
        t,off,va,pa,fs,ms,fl,al=struct.unpack_from('<8I',b,phoff+32*i)
        if t==1: segs.append((va,b[off:off+fs],ms))
    shoff,=struct.unpack_from('<I',b,0x20); shentsize,shnum,shstrndx=struct.unpack_from('<HHH',b,0x2e)
    S=[struct.unpack_from('<10I',b,shoff+i*shentsize) for i in range(shnum)]
    stro=S[shstrndx][4]
    secs={b[stro+s[0]:b.index(b'\0',stro+s[0])].decode():(s[3],s[5]) for s in S}
    va,data,ms=segs[0]; ent,=struct.unpack_from('<I',b,0x18)
    return dict(va=va,data=data,entry=ent,secs=secs)
def words(X,lo,hi): return [struct.unpack_from('<I',X['data'],a-X['va'])[0] for a in range(lo,hi,4)]
LS={0x20,0x21,0x23,0x24,0x25,0x28,0x29,0x2b,0x31,0x35,0x39,0x3d,0x09,0x0d,0x32,0x36,0x3a,0x3e}
def mask_seq(ws):
    out=[]; lui=set()
    for w in ws:
        op=w>>26; rs=(w>>21)&31; rt=(w>>16)&31
        if op in (2,3): out.append(w&0xFC000000); continue
        if op==0x0f: out.append(w&0xFFFF0000); lui.add(rt); continue
        if op in LS and (rs in lui or rs==28): out.append(w&0xFFFF0000)
        else: out.append(w)
        # a write to rt (not a store) ends its lui value
        if op in (0x09,0x0d,0x0c,0x0e,0x0a,0x0b,0x20,0x21,0x23,0x24,0x25) and op not in (0x28,0x29,0x2b): 
            if not (op==0x09 and rs==rt): lui.discard(rt) if not (op in (0x09,0x0d) and rs in lui and rs==rt) else None
        if op==0 and (w&0x3f) in (0x21,0x23,0x25,0x24,0x26,0x27,0x2a,0x2b,0x00,0x02,0x03): lui.discard((w>>11)&31)
    return out
def funcs(X):
    t0,tsz=X['secs']['.text']; st={X['entry'],t0}
    for a in range(t0,t0+tsz,4):
        w=struct.unpack_from('<I',X['data'],a-X['va'])[0]
        if w>>26==3:
            t=((a)&0xF0000000)|((w&0x3FFFFFF)<<2)
            if t0<=t<t0+tsz: st.add(t)
    st=sorted(st); return [(s, st[i+1] if i+1<len(st) else t0+tsz) for i,s in enumerate(st)]
def table(X,F):
    L=[];H=collections.defaultdict(list)
    for s,n in F:
        h=hashlib.sha1(struct.pack('<%dI'%((n-s)//4),*mask_seq(words(X,s,n)))).hexdigest(); L.append((s,n,h)); H[h].append(s)
    return L,H
