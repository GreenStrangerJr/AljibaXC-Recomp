# AljibaXC region analysis (docs/REGION_SUPPORT.md). Rough function matching for the fixed-address ELFs (PCE.ELF, PEKE.ELF, PS.ELF).
# Usage: python3 -I map_exec.py ANALYSIS_DIR
import sys,struct,hashlib,collections
def load(p):
    b=open(p,'rb').read()
    phoff,=struct.unpack_from('<I',b,0x1c); phn,=struct.unpack_from('<H',b,0x2c)
    segs=[]
    for i in range(phn):
        t,off,va,pa,fs,ms,fl,al=struct.unpack_from('<8I',b,phoff+32*i)
        if t==1: segs.append((va,b[off:off+fs]))
    va,data=segs[0]; ent,=struct.unpack_from('<I',b,0x18)
    return va,data,ent
def mask(w):
    op=w>>26
    if op in(2,3): return w&0xFC000000
    if op in(1,4,5,6,7,0x14,0x15,0x16,0x17,0x12): return w   # branches keep offsets
    if op>=8 and op!=0x10 and op!=0x11 and op!=0x12 and op!=0x13 and op!=0x1c and op!=0x34 and op!=0x18: return w&0xFFFF0000
    return w
def funcs(va,data,ent,textsz):
    st={ent}
    for a in range(0,textsz,4):
        w,=struct.unpack_from('<I',data,a)
        if w>>26==3:
            t=((va+a)&0xF0000000)|((w&0x3FFFFFF)<<2)
            if va<=t<va+textsz: st.add(t)
    return sorted(st)
def table(va,data,st,end):
    L=[];H=collections.defaultdict(list)
    for i,s in enumerate(st):
        n=st[i+1] if i+1<len(st) else end
        ws=[mask(struct.unpack_from('<I',data,a-va)[0]) for a in range(s,n,4)]
        h=hashlib.sha1(struct.pack('<%dI'%len(ws),*ws)).hexdigest(); L.append((s,n,h)); H[h].append(s)
    return L,H
def main():
  an=sys.argv[1]
  for f,tsz in (('pce/PCE.ELF',(0x187484,0x185fec)),('peke/PEKE.ELF',(0x022114,0x022064)),('ps/PS.ELF',(0x039d08,0x033a40))):
      A=load(f'{an}/eu_disc/files/PSP_GAME/USRDIR/res/{f}'); B=load(f'{an}/us_disc/files/PSP_GAME/USRDIR/res/{f}'); K=load(f'{an}/kr_disc/files/PSP_GAME/USRDIR/res/{f}')
      sa=funcs(*A,tsz[0]); sb=funcs(*B,tsz[1])
      La,Ha=table(A[0],A[1],sa,A[0]+tsz[0]); Lb,Hb=table(B[0],B[1],sb,B[0]+tsz[1])
      m={s:Hb[h][0] for s,n,h in La if len(Ha[h])==1 and len(Hb.get(h,[]))==1}
      by=sum(n-s for s,n,h in La if s in m); tot=sum(n-s for s,n,h in La)
      kd=sum(1 for a in range(0,min(len(B[1]),len(K[1])),4) if B[1][a:a+4]!=K[1][a:a+4])
      print(f'{f}: EU funcs {len(La)} US funcs {len(Lb)} exact unique matches {len(m)} ({100*len(m)/len(La):.0f}%), bytes {100*by/tot:.0f}%; US vs KR differing words {kd}')
if __name__=='__main__': main()
