import desccut, numpy as np, sys
from PIL import Image
from scipy import ndimage
def compose(lang, base):
    gl,gap,space,ink,lines=desccut.cut(lang,base)
    im=np.array(Image.open(f'{base}/{lang}/key_c02.png').convert('RGBA'))
    a=im[:,:,3].astype(int)
    li,text=desccut.EDIT[lang]; L=lines[li]
    clean=next(y for y in range(0,64) if not (a[y]>ink).any())
    band=im[:64].copy()
    # the old line: its strokes (those reaching rows down to its baseline) and
    # the pixel round them become the panel again
    m=a[:64]>ink; lab,n=ndimage.label(m,structure=np.ones((3,3))); er=np.zeros_like(m)
    for i in range(1,n+1):
        ys,xs=np.nonzero(lab==i)
        if L['top']<=ys.min()<=L['base']: er|=lab==i
    er=ndimage.binary_dilation(er,structure=np.ones((3,3)))
    er[:max(0,L['top']-1)]=False; er[L['bottom']:]=False
    ys,xs=np.nonzero(er); band[ys,xs]=im[clean][xs]
    # render
    glyphs=[None if c==' ' else desccut.med(gl[c]) for c in text]
    W=sum(space if g is None else g['core']+gap for g in glyphs)
    out=np.zeros((40,W+40,4),np.uint8); x=20; B=20
    for g in glyphs:
        if g is None: x+=space; continue
        cell=im[g['y']:g['y']+g['h'],g['x']:g['x']+g['w']]
        m=cell[:,:,3].astype(int)>ink
        lab,n=ndimage.label(m,structure=np.ones((3,3)))
        keep=np.zeros_like(m)
        for i in range(1,n+1):
            ys,xs=np.nonzero(lab==i)
            if ((xs>=g['off'])&(xs<g['off']+g['core'])).any(): keep|=lab==i
        for yy in range(g['h']):
            for xx in range(g['w']):
                if keep[yy,xx]:
                    X=x-g['off']+xx; Y=B+g['dy']+yy
                    if cell[yy,xx,3]>out[Y,X,3]: out[Y,X]=cell[yy,xx]
        x+=g['core']+gap
    cols=np.nonzero(out[:,:,3].max(0))[0]; lo,hi=cols[0],cols[-1]
    x0=(256-(hi-lo+1))//2-lo; top=L['base']-B
    for yy in range(40):
        for xx in range(lo,hi+1):
            if 0<=top+yy<64 and out[yy,xx,3]>band[top+yy,x0+xx,3]: band[top+yy,x0+xx]=out[yy,xx]
    return band, hi-lo+1
if __name__=='__main__':
    base=sys.argv[1]; rows=[]
    for l in desccut.LINES:
        b,w=compose(l,base); print(l,'width',w); rows.append(b)
    o=np.concatenate(rows,0); im=Image.fromarray(o)
    bg=Image.new('RGBA',im.size,(20,20,40,255)); bg.alpha_composite(im)
    bg.resize((im.size[0]*2,im.size[1]*2),Image.NEAREST).save(sys.argv[2])
