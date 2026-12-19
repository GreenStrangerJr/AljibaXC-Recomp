from atlas import *
def pick(gl,ch):
    v=gl[ch]; ws=sorted(x[2] for x in v); m=ws[len(ws)//2]
    for g in v:
        if g[2]==m: return g
def render(gl,text,gap=2,space=6):
    parts=[];W=0
    for ch in text:
        if ch==' ': W+=space; parts.append(None); continue
        img,off,w=pick(gl,ch); parts.append((img,off,w)); W+=w+gap
    out=np.zeros((14,W+4,4),np.uint8); x=1
    for p in parts:
        if p is None: x+=space; continue
        img,off,w=p
        # alpha-max blend core region with its margins
        sub=img; x0=x-off
        for yy in range(sub.shape[0]):
            for xx in range(sub.shape[1]):
                X=x0+xx
                if 0<=X<out.shape[1] and sub[yy,xx,3]>out[yy,X,3]: out[yy,X]=sub[yy,xx]
        x+=w+gap
    return Image.fromarray(out)
