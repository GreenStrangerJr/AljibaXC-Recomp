import struct, sys, os
from PIL import Image
from res import entries
def unswizzle(data, w_bytes, h):
    out=bytearray(len(data)); bw=w_bytes//16; i=0
    rows=(h+7)//8
    for by in range(rows):
        for bx in range(bw):
            for y in range(8):
                yy=by*8+y
                if yy>=h: i+=16; continue
                dst=yy*w_bytes+bx*16
                out[dst:dst+16]=data[i:i+16]; i+=16
    return bytes(out)
def parse(d):
    assert d[:4]==b'MIG.', d[:12]
    pos=0x10; img=None; pal=None
    def walk(start,end):
        nonlocal img,pal
        p=start
        while p<end:
            bid,_,size,nxt=struct.unpack_from('<HHII',d,p)
            if bid in (2,3): walk(p+0x10,p+size)
            elif bid==4: img=p
            elif bid==5: pal=p
            p+=size if size else end
    walk(0x10,len(d))
    return img,pal
def decode_block(d,p):
    hdr=p+0x10
    hs,_,fmt,order,w,h,bpp=struct.unpack_from('<HHHHHHH',d,hdr)
    pixoff=struct.unpack_from('<I',d,hdr+0x1C)[0]
    start=hdr+pixoff
    return fmt,order,w,h,start
def to_png(d,out):
    ip,pp=parse(d)
    fmt,order,w,h,start=decode_block(d,ip)
    bppmap={0:16,1:16,2:16,3:32,4:4,5:8}
    bpp=bppmap[fmt]
    wb=((w*bpp//8)+15)//16*16
    hh=(h+7)//8*8 if order else h
    raw=d[start:start+wb*hh]
    if order: raw=unswizzle(raw,wb,hh)
    pal=None
    if pp:
        pf,po,pw,ph,ps=decode_block(d,pp)
        assert pf==3, pf
        pal=[struct.unpack_from('<I',d,ps+4*i)[0] for i in range(pw*ph)]
    im=Image.new('RGBA',(w,h))
    px=im.load()
    for y in range(h):
        row=raw[y*wb:(y+1)*wb]
        for x in range(w):
            if bpp==4: v=(row[x//2]>>(4*(x&1)))&15; c=pal[v]
            elif bpp==8: c=pal[row[x]]
            elif bpp==32: c=struct.unpack_from('<I',row,4*x)[0]
            else:
                v=struct.unpack_from('<H',row,2*x)[0]
                if fmt==2: c=((v&15)*17)|(((v>>4)&15)*17<<8)|(((v>>8)&15)*17<<16)|(((v>>12)&15)*17<<24)
                elif fmt==1: c=((v&31)*255//31)|(((v>>5)&31)*255//31<<8)|(((v>>10)&31)*255//31<<16)|((255 if v>>15 else 0)<<24)
                else: c=((v&31)*255//31)|(((v>>5)&63)*255//63<<8)|(((v>>11)&31)*255//31<<16)|(255<<24)
            px[x,y]=(c&255,(c>>8)&255,(c>>16)&255,(c>>24)&255)
    im.save(out); return w,h,fmt
if __name__=='__main__':
    fn=sys.argv[1]; od=sys.argv[2]; os.makedirs(od,exist_ok=True)
    d=open(fn,'rb').read()
    for e in entries(d):
        if e[1]!='gim': continue
        size,off=e[2],e[3]
        try: print(e[0],to_png(d[off:off+size],f'{od}/{e[0]}.png'))
        except Exception as ex: print(e[0],'fail',ex)
