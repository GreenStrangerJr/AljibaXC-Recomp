# Cuts the save-message lines into letters, choosing per line the cut that best
# agrees with every other line (letters keep their width across lines).
import numpy as np, collections, pickle
from PIL import Image
import savetext
def spans(a,y0,y1,th):
    c=(a[y0:y1]>th).any(0); out=[];x=0
    while x<len(c):
        if c[x]:
            s=x
            while x<len(c) and c[x]: x+=1
            out.append((s,x))
        x+=1
    return out
def cuts(a,y0,n):
    seen=[]
    for th in range(16,255,4):
        sp=spans(a,y0,y0+15,th)
        if len(sp)==n and sp not in seen: seen.append(sp)
    return seen
def build(lang):
    im=np.array(Image.open(f'L/{lang}/save00.png')); a=im[:,:,3]
    import itertools
    def variants(t):
        out=set([t])
        for a,b in [('™','TM'),('TM','™'),("'",''),(',',''),('.','')]:
            for v in list(out): out.add(v.replace(a,b))
        return sorted(out)
    lines=[]
    for y0,t in savetext.LINES[lang]:
        best=None
        for v in variants(t):
            c=v.replace(' ','')
            if cuts(a,y0,len(c)): best=v if best is None else best
            if cuts(a,y0,len(c)) and v==t: best=v
        lines.append((y0,(best or t).replace(' ',''),best or t))
    # several transcriptions may fit; keep the one the width check likes best (below)
    alts={y0:[v for v in variants(t) if cuts(a,y0,len(v.replace(' ','')))] for y0,t in savetext.LINES[lang]}
    options={y0:cuts(a,y0,len(c)) for y0,c,t in lines}
    choice={y0:(opts[0] if opts else None) for y0,opts in options.items()}
    for it in range(4):
        widths=collections.defaultdict(list)
        for y0,c,t in lines:
            sp=choice[y0]
            if sp: [widths[ch].append(e-s) for ch,(s,e) in zip(c,sp)]
        med={ch:float(np.median(v)) for ch,v in widths.items()}
        for y0,c,t in lines:
            if options[y0]: choice[y0]=min(options[y0],key=lambda sp: sum(abs((e-s)-med[ch]) for ch,(s,e) in zip(c,sp)))
    # per line, the transcription whose best cut deviates least from the widths
    for k,(y0,c,t) in enumerate(lines):
        bestv=None;bestd=9
        for v in alts[y0]:
            cv=v.replace(' ','')
            for sp in cuts(a,y0,len(cv)):
                known=[(ch,(s,e)) for ch,(s,e) in zip(cv,sp) if ch in med]
                if not known: continue
                d=sum(abs((e-s)-med[ch])>1.5 for ch,(s,e) in known)/len(known)
                if d<bestd: bestd=d;bestv=(v,sp)
        if bestv: lines[k]=(y0,bestv[0].replace(' ',''),bestv[0]); choice[y0]=bestv[1]
    gl=collections.defaultdict(list); bad=[]
    gp=[]; spc=[]
    for y0,c,t in lines:
        sp=choice[y0]
        if not sp: bad.append(y0); continue
        dev=sum(abs((e-s)-med.get(ch,e-s))>1.5 for ch,(s,e) in zip(c,sp))/len(c)
        if dev>0.12: bad.append((y0,round(dev,2))); continue
        isgap=[]
        for ch in t:
            if ch==' ':
                if isgap: isgap[-1]=True
                continue
            isgap.append(False)
        for j in range(len(sp)-1): (spc if isgap[j] else gp).append(sp[j+1][0]-sp[j][1])
        for j,(ch,(s,e)) in enumerate(zip(c,sp)):
            L=s if j==0 else (sp[j-1][1]+s)//2
            R=e if j==len(sp)-1 else (e+sp[j+1][0])//2
            if abs((e-s)-med.get(ch,e-s))<=1.5: gl[ch].append((im[y0:y0+15,L:R],s-L,e-s,L,y0))
    return gl,(int(np.median(gp)),int(np.median(spc))),bad
if __name__=='__main__':
    G={};GAPS={}
    for l in savetext.LINES:
        gl,g,bad=build(l); G[l]={k:[x[:3] for x in v] for k,v in gl.items()}; GAPS[l]=g
        need=set(''.join(savetext.NEW[l][0]+savetext.NEW[l][1]).replace(' ',''))
        print(l,'gaps',g,'rejected lines',bad,'missing',''.join(sorted(need-set(gl))))
    pickle.dump((G,GAPS),open('/tmp/save_glyphs.pkl','wb'))
