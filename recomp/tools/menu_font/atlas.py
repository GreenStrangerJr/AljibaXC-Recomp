from glyphs import *
import collections
TEXT={
'en':{'key_c00':[('OPTIONS',0,190),('KEYCONFIG',0,190),('DISPLAYSIZE',0,190),('WALLPAPER',0,190),('EXIT',0,190),('JUMP',0,170),('ATTACK',0,170),('SUBWEAPON',0,165),('ITEMCRASH',0,165),('DEFAULT',0,170),('TYPE',0,170),('VOICELANGUAGE',0,256),('LANGUAGE',0,180),('JAPANESE',0,256),('ENGLISH',0,256),('CONTROLMETHOD',0,256),('ANALOGSTICKBUTTONCONFIG',0,256),('DIRECTIONALBUTTONS',0,256)],
      'menu01':[(t,100,256) for t in ['SOUNDTEST','BGMSELECT','CONTINUE','MAINMENU','ENTERNAME','CHANGENAME','DELETEFILE','COPYFILE','GAMEMENU','STARTGAME','PLAYERSELECT','STAGESELECT','BOSSDEMO','SOUNDASSIGN','BOSSRUSHMODE','ASSIGN','DEFAULT','SCENESELECT']]},
}
def split(a,y0,y1,x0,x1,n):
    for th in range(24,255,8):
        c=(a[y0:y1,x0:x1]>th).any(0); out=[];x=0
        while x<len(c):
            if c[x]:
                s=x
                while x<len(c) and c[x]: x+=1
                out.append((x0+s,x0+x))
            x+=1
        if len(out)==n: return out
    return None
def build(lang,base='L'):
    gl=collections.defaultdict(list); fails=[]
    for tex,rows in TEXT[lang].items():
        im=np.array(Image.open(f'{base}/{lang}/{tex}.png'))
        a=im[:,:,3]; rs=[(14*i,14*i+14) for i in range(18)]
        for (y0,y1),(txt,x0,x1) in zip(rs,rows):
            sp=split(a,y0,y1,x0,x1,len(txt))
            if not sp: fails.append((tex,txt)); continue
            for i,(ch,(s,e)) in enumerate(zip(txt,sp)):
                l=s if i==0 else (sp[i-1][1]+s)//2
                r=e if i==len(sp)-1 else (e+sp[i+1][0])//2
                gl[ch].append((im[y0:y0+14,l:r],s-l,e-s))
    return gl,fails

def split_dp(a,y0,y1,x0,x1,text):
    """Letters that touch: the words at the widest gaps, then within each word the
    cuts at the columns with the least ink (each letter at least 3 wide)."""
    col=a[y0:y1,x0:x1].astype(float).sum(0)
    ink=np.nonzero(col>0)[0]
    if not len(ink): return None
    words=text.split(' ')
    runs=[];x=int(ink[0])
    while x<=ink[-1]:
        if col[x]==0:
            s=x
            while col[x]==0: x+=1
            runs.append((x-s,s,x))
        x+=1
    gaps=sorted(sorted(runs,reverse=True)[:len(words)-1],key=lambda r:r[1])
    if len(gaps)<len(words)-1: return None
    bounds=[int(ink[0])]+[v for g in gaps for v in (g[1],g[2])]+[int(ink[-1])+1]
    out=[]
    for wi,w in enumerate(words):
        s,e=bounds[2*wi],bounds[2*wi+1]; k=len(w)
        INF=float('inf'); best={(s,0):0.0}; back={}
        for j in range(k):
            for (x,jj),v in list(best.items()):
                if jj!=j: continue
                for c in range(x+3,e+1):
                    if j==k-1 and c!=e: continue
                    if j<k-1 and c>=e: break
                    cost=v+(col[c] if j<k-1 else 0)
                    if cost<best.get((c,j+1),INF): best[(c,j+1)]=cost; back[(c,j+1)]=x
        if (e,k) not in best: return None
        seg=[];x=e
        for j in range(k,0,-1):
            px=back[(x,j)]; seg.append((px,x)); x=px
        for (ps,pe) in reversed(seg):
            cc=np.nonzero(col[ps:pe]>0)[0]
            out.append((x0+ps+int(cc[0]),x0+ps+int(cc[-1])+1) if len(cc) else (x0+ps,x0+pe))
    return out
