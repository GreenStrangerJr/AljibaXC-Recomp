import struct,sys
def entries(d):
    n=struct.unpack_from('<I',d,4)[0]
    out=[]
    for i in range(n):
        o=0x10+i*0x20
        nm=d[o:o+8][::-1].strip(b'\0').decode('latin1')
        ty=d[o+8:o+12][::-1].strip(b'\0').decode('latin1')
        a,b,c,e,f=struct.unpack_from('<IIIII',d,o+12)
        out.append((nm,ty,a,b,c,e,f))
    return out
if __name__=='__main__':
    d=open(sys.argv[1],'rb').read()
    for e in entries(d): print(e[0],e[1],hex(e[2]),hex(e[3]),hex(e[4]),hex(e[5]),hex(e[6]))
