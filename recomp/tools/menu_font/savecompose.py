import numpy as np, pickle
from PIL import Image
import savetext
G,GAPS=pickle.load(open('/tmp/save_glyphs.pkl','rb'))
def pick(gl,ch):
    v=gl[ch]; ws=sorted(x[2] for x in v); m=ws[len(ws)//2]
    return next(g for g in v if g[2]==m)
def render(lang,text):
    gl=G[lang]; gap,space=GAPS[lang]
    parts=[]; W=2
    for ch in text:
        if ch==' ': W+=space; parts.append(None); continue
        g=pick(gl,ch); parts.append(g); W+=g[2]+gap
    out=np.zeros((15,W+4,4),np.uint8); x=2
    for p in parts:
        if p is None: x+=space; continue
        img,off,w=p; x0=x-off
        for yy in range(img.shape[0]):
            for xx in range(img.shape[1]):
                X=x0+xx
                if 0<=X<out.shape[1] and img[yy,xx,3]>out[yy,X,3]: out[yy,X]=img[yy,xx]
        x+=w+gap
    # trim
    cols=np.nonzero(out[:,:,3].max(0)>0)[0]
    return out[:,cols[0]:cols[-1]+1] if len(cols) else out
def region(lang, lines, top, height):
    src=np.array(Image.open(f'L/{lang}/save00.png'))
    orig={t:y for y,t in savetext.LINES[lang]}
    out=np.zeros((height,480,4),np.uint8)
    y=top+(height-14*len(lines))//2 - top
    for t in lines:
        if t.startswith('='):
            y0=int(t[1:]); band=src[y0:y0+15]
        else:
            r=render(lang,t); band=np.zeros((15,480,4),np.uint8)
            x0=(480-r.shape[1])//2; band[:,x0:x0+r.shape[1]]=r[:15]
        h=min(15,height-y); 
        if h>0:
            seg=out[y:y+h]; m=band[:h,:,3]>seg[:,:,3]; seg[m]=band[:h][m]
        y+=14
    return out
